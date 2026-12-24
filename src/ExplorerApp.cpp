#include "ExplorerApp.h"
#include "FileLockInspector.h"
#include "DragRules.h"
#include "ShareRules.h"
#include "CommandIds.h"
#include "PathUtils.h"
#include "FtpClient.h"
#include "NetShares.h"
#include "RepoBrowser.h"
#include "OsCompat.h"
#include "Version.h"
#include "DetailsColumns.h"
#include "UpdateCheck.h"
#include "WinEOverride.h"
#include "Utf16LeText.h"
#include "NavTreeRules.h"
#include "MemoryWatch.h"
#include <windowsx.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <winnetwk.h>
#ifdef _WIN32
#include <dbt.h>
#endif
#include <fstream>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <unordered_set>
#include <memory>
#include <thread>
#include <system_error>
#include <algorithm>
#include <cmath>
#ifndef _WIN32
#include <cerrno>
#include <ctime>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "user32.lib")

namespace Explorer2 {

constexpr int ID_EDIT_ADDRESS = 1001;
constexpr int ID_EDIT_SEARCH  = 1002;
constexpr int ID_EDIT_RENAME  = 1003;
constexpr UINT_PTR ID_TIMER_MEDIA     = 2001;
constexpr UINT_PTR ID_TIMER_WORK_ANIM = 2002;
constexpr UINT_PTR ID_TIMER_MONITOR   = 2003;   // slow refresh of the Monitoring history view
constexpr UINT_PTR ID_TIMER_GIT       = 2004;   // periodic git status refresh while a repository is shown
constexpr UINT_PTR ID_TIMER_SLIDESHOW = 2005;   // FullViewer slideshow timer (3.5s interval)
constexpr UINT_PTR ID_TIMER_DRIVES    = 2006;   // drives changed: one refresh shortly after the last notification (Linux: the periodic look)
constexpr UINT_PTR ID_TIMER_UPDATE    = 2007;   // one shot after start-up: look for a newer release
constexpr UINT_PTR ID_TIMER_MEMWATCH  = 2008;   // every 2 s: the virtual memory indicator of the status bar (MemoryWatch.h)

static WNDPROC g_origEditProc = nullptr;
static std::wstring UiSettingsPath();

// Result of a background rename (heap-allocated by the worker, owned by the WM_APP_RENAME_DONE handler)
struct RenameJobResult {
    std::wstring oldPath, newPath, oldName, newName;
    DWORD error = 0;
    bool ok = false;         // the OS call succeeded
    bool verified = false;   // the new name really exists afterwards (and the old one is gone)
};

// A program chosen in the memory menu of the status bar was asked to close (heap-allocated by the worker of
// StartMemoryProgramClose, owned by the WM_APP_MEMORY_CLOSED handler)
struct MemoryCloseResult {
    std::wstring name;
    bool forced = false;               // ended by force (TerminateProcess / SIGKILL), not asked
    bool accessDenied = false;
    std::vector<uint32_t> stillPids;   // what still runs afterwards
    std::vector<uint64_t> stillTicks;
};

// Result of unpacking an archive in the background (heap-allocated by the worker, owned by the
// WM_APP_EXTRACT_DONE handler)
struct ExtractJobResult {
    std::wstring archivePath, targetFolder;
    bool toSubfolder = false;
    bool ok = false;
    size_t keptExisting = 0;     // files that were already there and were not replaced
    size_t refused = 0;          // entries that pointed outside the destination
};

static std::wstring SystemErrorText(DWORD err) {
    wchar_t buf[256] = {};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, buf, 255, nullptr);
    std::wstring s = buf;
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ')) s.pop_back();
    return s + L" (" + std::to_wstring(err) + L")";
}

// Empty string = valid Windows file name, otherwise the reason
static std::wstring ValidateFileName(const std::wstring& n, bool pl) {
    if (n.empty()) return pl ? L"Nazwa nie może być pusta." : L"The name cannot be empty.";
    if (n.size() > 255) return pl ? L"Nazwa jest za długa (maks. 255 znaków)." : L"The name is too long (255 characters max).";
    for (wchar_t c : n) {
        if (c < 32 || wcschr(L"<>:\"/\\|?*", c)) {
            return pl ? L"Nazwa nie może zawierać znaków:  \\ / : * ? \" < > |" : L"A name cannot contain any of these characters:  \\ / : * ? \" < > |";
        }
    }
    if (n.back() == L'.' || n.back() == L' ') return pl ? L"Nazwa nie może kończyć się kropką ani spacją." : L"The name cannot end with a dot or a space.";
    std::wstring stem = n.substr(0, n.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.pop_back();
    static const wchar_t* kReserved[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
                                          L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9" };
    for (const wchar_t* r : kReserved) {
        if (_wcsicmp(stem.c_str(), r) == 0) return pl ? L"To zastrzeżona nazwa systemu Windows." : L"This is a reserved Windows device name.";
    }
    return L"";
}

static std::wstring DescribePaths(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return L"";
    std::wstring s = L"\"" + PathUtils::GetFileName(paths[0]) + L"\"";
    if (paths.size() > 1) s += L" (+" + std::to_wstring(paths.size() - 1) + L" more)";
    return s + L"  in  " + PathUtils::GetParentPath(paths[0]);
}

static bool IsLockOrPermissionWin32Error(DWORD err, bool includeAccessAndDir = true) {
    if (err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION   ||
        err == ERROR_USER_MAPPED_FILE  || err == ERROR_CURRENT_DIRECTORY ||
        err == ERROR_BUSY              || err == ERROR_OPEN_FILES        ||
        err == ERROR_CANT_ACCESS_FILE)
    {
        return true;
    }
    if (includeAccessAndDir &&
        (err == ERROR_ACCESS_DENIED || err == ERROR_DIR_NOT_EMPTY ||
         err == ERROR_WRITE_PROTECT || err == ERROR_CANNOT_MAKE))
    {
        return true;
    }
    return false;
}

// Properties of a file or folder. Windows opens its own Properties sheet; Linux has none to open, so the item's
// facts from stat() are listed in a message box: type, size, permissions, owner and times.
static void ShowItemProperties(HWND hwnd, const std::wstring& path, Lang lang) {
#ifdef _WIN32
    (void)lang;
    FileEngine::OpenFileOrProperties(hwnd, path, true);
#else
    const bool pl = (lang == Lang::PL);
    const wchar_t* title = pl ? L"Właściwości" : L"Properties";
    const std::string native = Explorer2::Compat::NativePath(path.c_str());
    struct stat lst = {};
    if (::lstat(native.c_str(), &lst) != 0) {
        const DWORD err = Explorer2::Compat::Win32ErrorFromErrno(errno);
        MessageBoxW(hwnd, (path + L"\n\n" + SystemErrorText(err)).c_str(), title, MB_OK | MB_ICONWARNING);
        return;
    }
    struct stat st = lst;
    std::wstring linkTarget;
    if (S_ISLNK(lst.st_mode)) {
        char buf[4096] = {};
        const ssize_t n = ::readlink(native.c_str(), buf, sizeof(buf) - 1);
        if (n > 0) linkTarget = PathUtils::Utf8ToWide(std::string(buf, static_cast<size_t>(n)));
        if (::stat(native.c_str(), &st) != 0) st = lst;      // a link whose target is gone: the link's own facts
    }
    std::wstring type;
    if (S_ISDIR(st.st_mode)) type = pl ? L"Folder" : L"Folder";
    else if (S_ISREG(st.st_mode)) type = pl ? L"Plik" : L"File";
    else if (S_ISFIFO(st.st_mode)) type = pl ? L"Potok nazwany (FIFO)" : L"Named pipe (FIFO)";
    else if (S_ISSOCK(st.st_mode)) type = pl ? L"Gniazdo" : L"Socket";
    else if (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode)) type = pl ? L"Urządzenie" : L"Device";
    else type = pl ? L"Inny" : L"Other";
    if (!linkTarget.empty()) type += pl ? (L" (dowiązanie do: " + linkTarget + L")") : (L" (link to: " + linkTarget + L")");

    // rwxr-xr-x and the octal mode, as ls and chmod show them
    wchar_t perms[11] = L"----------";
    const mode_t m = st.st_mode;
    perms[0] = S_ISDIR(m) ? L'd' : (S_ISLNK(lst.st_mode) ? L'l' : L'-');
    const mode_t bits[9] = { S_IRUSR, S_IWUSR, S_IXUSR, S_IRGRP, S_IWGRP, S_IXGRP, S_IROTH, S_IWOTH, S_IXOTH };
    const wchar_t chars[9] = { L'r', L'w', L'x', L'r', L'w', L'x', L'r', L'w', L'x' };
    for (int i = 0; i < 9; ++i) if (m & bits[i]) perms[1 + i] = chars[i];
    wchar_t octal[8] = {};
    swprintf_s(octal, L"%04o", static_cast<unsigned>(m & 07777));

    std::wstring owner = std::to_wstring(st.st_uid), group = std::to_wstring(st.st_gid);
    {
        struct passwd pw = {}, *pwr = nullptr;
        struct group gr = {}, *grr = nullptr;
        char buf[4096] = {};
        if (::getpwuid_r(st.st_uid, &pw, buf, sizeof(buf), &pwr) == 0 && pwr && pwr->pw_name) owner = PathUtils::Utf8ToWide(pwr->pw_name);
        if (::getgrgid_r(st.st_gid, &gr, buf, sizeof(buf), &grr) == 0 && grr && grr->gr_name) group = PathUtils::Utf8ToWide(grr->gr_name);
    }
    auto formatTime = [](time_t t) {
        struct tm lt = {};
        localtime_r(&t, &lt);
        wchar_t b[32] = {};
        swprintf_s(b, L"%02d.%02d.%04d %02d:%02d:%02d", lt.tm_mday, lt.tm_mon + 1, lt.tm_year + 1900, lt.tm_hour, lt.tm_min, lt.tm_sec);
        return std::wstring(b);
    };

    std::wstring text;
    text += (pl ? L"Nazwa:  " : L"Name:  ") + PathUtils::GetFileName(path) + L"\n";
    text += (pl ? L"Położenie:  " : L"Location:  ") + PathUtils::GetParentPath(path) + L"\n";
    text += (pl ? L"Typ:  " : L"Type:  ") + type + L"\n";
    if (!S_ISDIR(st.st_mode)) {
        text += (pl ? L"Rozmiar:  " : L"Size:  ") + PathUtils::FormatByteSize(static_cast<uint64_t>(st.st_size)) +
                L" (" + std::to_wstring(static_cast<long long>(st.st_size)) + (pl ? L" B)\n" : L" bytes)\n");
    }
    text += (pl ? L"Uprawnienia:  " : L"Permissions:  ") + std::wstring(perms) + L"  (" + octal + L")\n";
    text += (pl ? L"Właściciel:  " : L"Owner:  ") + owner + L" : " + group + L"\n";
    text += (pl ? L"Zmodyfikowano:  " : L"Modified:  ") + formatTime(st.st_mtime) + L"\n";
    text += (pl ? L"Ostatni dostęp:  " : L"Accessed:  ") + formatTime(st.st_atime) + L"\n";
    text += (pl ? L"Zmiana atrybutów:  " : L"Status changed:  ") + formatTime(st.st_ctime);
    MessageBoxW(hwnd, text.c_str(), title, MB_OK | MB_ICONINFORMATION);
#endif
}

// ---- Drag out of the window (OLE drag and drop to other programs) ----

// Drops when the button the drag is done with is released, and cancels on Escape or a press of the other button,
// like Windows Explorer (DragQueryContinue). A drag with the right button ends at a Windows Explorer target in its
// menu of Copy here / Move here / Create shortcuts here.
class DragOutDropSource final : public IDropSource {
public:
    explicit DragOutDropSource(bool rightButton) : m_rightButton(rightButton) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDropSource)) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = InterlockedDecrement(&m_refs);
        if (left == 0) delete this;
        return static_cast<ULONG>(left);
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escapePressed, DWORD keyState) override {
        return DragQueryContinue(escapePressed, keyState, m_rightButton);
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    LONG m_refs = 1;
    bool m_rightButton = false;
};

static std::wstring FormatNavFolderTitle(const std::wstring& path, Lang lang) {
    const Strings& s = GetStrings(lang);
    if (path.empty() || path == L"THIS_PC") return s.navThisPC;
    if (path == L"RECYCLE_BIN") return s.navRecycleBin;
    if (FtpClient::IsFtpPath(path)) return FtpClient::GetFtpLeafName(path);
    if (RepoBrowser::IsRepoUrl(path)) {
        const std::wstring repoLeaf = RepoBrowser::LeafName(path);
        return repoLeaf.empty() ? path : repoLeaf;
    }
    std::wstring leaf = PathUtils::GetFileName(path);
    return leaf.empty() ? path : leaf;
}

static std::wstring NormalizeNavDirKey(const std::wstring& path) {
    if (path == L"THIS_PC") return L"__HEADER_PC__";
    if (path == L"RECYCLE_BIN") return L"__RECYCLE_BIN__";
    return PathUtils::NormalizePathKey(path);
}
static ExplorerApp* g_appInstance = nullptr;
constexpr WORD kEditCancelCode = 0x0FF0;   // sent by InlineEditSubclassProc when the user presses Escape

static LRESULT CALLBACK InlineEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(hwnd), EN_MAXTEXT), reinterpret_cast<LPARAM>(hwnd));
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(hwnd), kEditCancelCode), reinterpret_cast<LPARAM>(hwnd));
            return 0;
        }
    } else if (msg == WM_CHAR && (wParam == L'\r' || wParam == L'\n' || wParam == 27)) {
        return 0;
    }
    return CallWindowProcW(g_origEditProc, hwnd, msg, wParam, lParam);
}

ExplorerApp::ExplorerApp() {
    g_appInstance = this;
}

ExplorerApp::~ExplorerApp() {
    AppLog::Info(L"App", L"Explorer2 shutting down");
    m_transfers.Shutdown();
    if (m_taskbarList) {
        m_taskbarList->Release();
        m_taskbarList = nullptr;
    }
    m_contentPane.Shutdown();
    m_mediaPlayer.Shutdown();
    MediaConvert::CleanUp();
    m_imageCache.Shutdown();
    m_fileEngine.Shutdown();
    DiscardDeviceResources();

    m_textLayouts.Clear();
    if (m_fmtRegular) m_fmtRegular->Release();
    if (m_fmtSmall) m_fmtSmall->Release();
    if (m_fmtSmallTrim) m_fmtSmallTrim->Release();
#ifdef _WIN32
    if (m_darkEditBrush) DeleteObject(m_darkEditBrush);
#endif
    if (m_fmtBold) m_fmtBold->Release();
    if (m_fmtCenterSmall) m_fmtCenterSmall->Release();
    if (m_fmtViewerHud) m_fmtViewerHud->Release();
    if (m_dwriteFactory) m_dwriteFactory->Release();
    if (m_d2dFactory) m_d2dFactory->Release();
    if (m_editFont) DeleteObject(m_editFont);
}

bool ExplorerApp::Initialize(HINSTANCE hInstance, int nCmdShow, const std::wstring& initialPath) {
    m_hInstance = hInstance;

    AppLog::Init();
    AppLog::InstallCrashHandler();
    {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        AppLog::Info(L"App", std::wstring(L"Explorer2 v") + E2_VERSION_FULL_WSTR + L" started  (pid " + std::to_wstring(GetCurrentProcessId()) + L")  exe: " + exe);
        AppLog::Info(L"App", std::wstring(L"Start folder: ") + (initialPath.empty() ? L"(default)" : initialPath) + L"   log file: " + AppLog::FilePath());
    }

    if (!CreateDeviceIndependentResources()) {
        return false;
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = ExplorerApp::WndProcStatic;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    HICON hAppIconBig = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON hAppIconSm = static_cast<HICON>(LoadImageW(
        hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!hAppIconBig) hAppIconBig = LoadIconW(GetModuleHandleW(L"shell32.dll"), MAKEINTRESOURCEW(4));
    if (!hAppIconSm)  hAppIconSm  = hAppIconBig;
    wc.hIcon = hAppIconBig;
    wc.hIconSm = hAppIconSm;
    wc.lpszClassName = L"Explorer2MainWndClass";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"Explorer2",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1240, 760,
        nullptr, nullptr, hInstance, this);

    if (!m_hwnd) { AppLog::Error(L"App", L"Could not create the main window"); return false; }
    AppLog::SetNotify(m_hwnd, WM_APP_LOG_ADDED);

    m_systemDpi = GetWindowDpiCompat(m_hwnd);
    {
        // Developer aid: EXPLORER2_FORCE_DPI=144 draws as on a 150% display, to check the DPI handling on a 100% one.
        // Moving the window to another monitor (WM_DPICHANGED) returns to the real DPI.
        wchar_t forced[16] = {};
        if (GetEnvironmentVariableW(L"EXPLORER2_FORCE_DPI", forced, 16) > 0) {
            const int v = _wtoi(forced);
            if (v >= 72 && v <= 480) m_systemDpi = static_cast<UINT>(v);
        }
    }
    // The user's own scale (Settings tab) is needed before the window gets its size, so it is read ahead of the other
    // settings. (The Linux build's software renderer scales by the render target's DPI since 2026-11-20.)
    m_uiScalePct = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"UI", L"UiScalePct", 100, UiSettingsPath().c_str())), 75, 250);
    m_dpi = EffectiveDpi();
    {
        // CreateWindowExW took 1240 x 760 as pixels: give the window that size in DIPs instead, and never more than
        // its screen's work area (a 1024 x 768 screen would otherwise get a window wider than the screen, whose
        // right part, with ribbon buttons, cannot be reached)
        RECT wr = {};
        GetWindowRect(m_hwnd, &wr);
        int w = DipToPx(1240.0f);
        int h = DipToPx(760.0f);
        int x = wr.left;
        int y = wr.top;
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            const RECT& wa = mi.rcWork;
            w = std::min<int>(w, wa.right - wa.left);
            h = std::min<int>(h, wa.bottom - wa.top);
            x = std::clamp<int>(x, wa.left, wa.right - w);
            y = std::clamp<int>(y, wa.top, wa.bottom - h);
        }
        if (x != wr.left || y != wr.top || w != wr.right - wr.left || h != wr.bottom - wr.top) {
            SetWindowPos(m_hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    AppLog::Info(L"App", L"Display scaling: " + std::to_wstring(m_systemDpi) + L" DPI (" + std::to_wstring(m_systemDpi * 100 / 96) +
                         L"%), UI scale " + std::to_wstring(m_uiScalePct) + L"%, drawing at " + std::to_wstring(m_dpi) + L" DPI");

    RecreateEditFont();

    m_addressEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_BORDER | ES_AUTOHSCROLL,
        0, 0, 100, 24,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDIT_ADDRESS)), hInstance, nullptr);
    SendMessageW(m_addressEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    g_origEditProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        m_addressEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InlineEditSubclassProc)));
    // Folder-path suggestions (drop-down list like Windows Explorer's address bar)
    SHAutoComplete(m_addressEdit, SHACF_FILESYS_DIRS | SHACF_AUTOSUGGEST_FORCE_ON | SHACF_AUTOAPPEND_FORCE_OFF);

    m_searchEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_BORDER | ES_AUTOHSCROLL,
        0, 0, 100, 24,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDIT_SEARCH)), hInstance, nullptr);
    SendMessageW(m_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    SetWindowLongPtrW(m_searchEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InlineEditSubclassProc));

    m_renameEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_BORDER | ES_AUTOHSCROLL,
        0, 0, 100, 22,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDIT_RENAME)), hInstance, nullptr);
    SendMessageW(m_renameEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    SetWindowLongPtrW(m_renameEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InlineEditSubclassProc));

    m_fileEngine.Initialize(m_hwnd);
    RepoBrowser::SetNotifyWindow(m_hwnd);    // repository listings read in the background refresh the view
    NetShares::SetNotifyWindow(m_hwnd);      // so do a server's shares, and a server that answers late
    m_fileEngine.StartUndoStagingSweep();   // clears undo copies that earlier sessions could not remove
    m_transfers.Initialize(m_hwnd);
    m_wmTaskbarBtnCreated = RegisterWindowMessageW(L"TaskbarButtonCreated");
    m_imageCache.Initialize(m_hwnd);
    m_shellEmulator.InitializeAsync();
    m_mediaPlayer.Initialize(m_hwnd);
    std::thread([hwnd = m_hwnd] { if (MediaConvert::FindConverter()) PostMessageW(hwnd, WM_APP_CONVERTER_FOUND, 0, 0); }).detach();
    m_contentPane.Initialize(m_hwnd, hInstance, m_d2dFactory, m_dwriteFactory);
    DragAcceptFiles(m_hwnd, TRUE);
    AddClipboardFormatListener(m_hwnd);     // WM_CLIPBOARDUPDATE: the "Schowek" tab's history
    AppLog::Info(L"App", L"Init step 1: Subsystems initialized");

    m_pinnedFolders = FileEngine::GetDefaultQuickAccessFolders(m_lang);
    LoadUiSettings();
    {
        std::wstring queuePersistPath = PathUtils::GetParentPath(MonitorStore::DataDir()) + L"\\transfer_queue.dat";
        size_t recoveredXfers = m_transfers.EnableQueuePersistence(queuePersistPath);
        if (recoveredXfers > 0) {
            const bool pl = (m_lang == Lang::PL);
            m_statusToast = (pl ? L"\x23F8 Przywrócono niedokończone transfery po restarcie ("
                                : L"\x23F8 Restored unfinished transfers after restart (") +
                            std::to_wstring(recoveredXfers) +
                            (pl ? L") — kliknij [Wznów] w karcie Transfery"
                                : L") — click [Resume] in Transfers");
            m_statusToastExpireTick = GetTickCount64() + 7500;
            AppLog::Info(L"Transfer", L"Recovered " + std::to_wstring(recoveredXfers) + L" unfinished transfer job(s) as Paused");
            UpdateTaskbarProgress();
        }
    }
    RebuildTreeNodes();
    m_driveListSignature = DriveListSignature();
#ifndef _WIN32
    // Linux has no WM_DEVICECHANGE: the mount table is looked at every few seconds instead (a small /proc file)
    SetTimer(m_hwnd, ID_TIMER_DRIVES, 3000, nullptr);
#endif
    RefreshWinEState(true);
    // The look for a newer release waits until the window is up and idle
    SetTimer(m_hwnd, ID_TIMER_UPDATE, 4000, nullptr);
    // The virtual memory indicator of the status bar
    TickMemoryWatch();
    SetTimer(m_hwnd, ID_TIMER_MEMWATCH, 2000, nullptr);
    AppLog::Info(L"App", L"Init step 2: Settings loaded & Tree nodes built");

    std::wstring startDir = initialPath;
    if (startDir.empty()) {
        // A network folder is not looked at here (a server that does not answer would hold the start for ~20 s):
        // NavigateTo asks its server in the background
        if (!m_currentPath.empty() && (IsVirtualFolder(m_currentPath) || NetShares::IsNetworkPath(m_currentPath) ||
                                       GetFileAttributesW(m_currentPath.c_str()) != INVALID_FILE_ATTRIBUTES)) {
            startDir = m_currentPath;
        } else {
            wchar_t cwd[MAX_PATH] = {};
            GetCurrentDirectoryW(MAX_PATH, cwd);
            startDir = cwd;
        }
    }

    AppLog::Info(L"App", L"Init step 3: Navigating to " + startDir);
    NavigateTo(startDir, true);
    AppLog::Info(L"App", L"Init step 4: NavigateTo completed");

    // If the user enabled background recording earlier, make sure the single shared recorder is alive
    // (e.g. after a reboot without autostart). Any window can revive it; only one instance ever runs.
    // An administrator recorder is never started from here (that would pop a UAC prompt at every launch).
    {
        MonitorSettings ms = MonitorStore::LoadSettings();
        if (ms.enabled && !ms.elevated && !MonitorDaemon::IsRunning()) {
            MonitorDaemon::Start(false);
        }
    }

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    AppLog::Info(L"App", L"Init step 5: ShowWindow & UpdateWindow completed");
    return true;
}

int ExplorerApp::RunMessageLoop() {
    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

bool ExplorerApp::CreateDeviceIndependentResources() {
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &m_d2dFactory);
    if (FAILED(hr)) return false;

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&m_dwriteFactory));
    if (FAILED(hr)) return false;

    m_dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        12.0f, L"pl-PL", &m_fmtRegular);
    if (m_fmtRegular) {
        m_fmtRegular->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_fmtRegular->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject* ellipsis = nullptr;
        m_dwriteFactory->CreateEllipsisTrimmingSign(m_fmtRegular, &ellipsis);
        m_fmtRegular->SetTrimming(&trim, ellipsis);
        if (ellipsis) ellipsis->Release();
    }

    m_dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        11.0f, L"pl-PL", &m_fmtSmall);
    if (m_fmtSmall) {
        m_fmtSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_fmtSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    // The same, for captions that must stay inside their box (ribbon tabs and group titles): cut with an ellipsis
    m_dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        11.0f, L"pl-PL", &m_fmtSmallTrim);
    if (m_fmtSmallTrim) {
        m_fmtSmallTrim->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_fmtSmallTrim->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject* ellipsis = nullptr;
        m_dwriteFactory->CreateEllipsisTrimmingSign(m_fmtSmallTrim, &ellipsis);
        m_fmtSmallTrim->SetTrimming(&trim, ellipsis);
        if (ellipsis) ellipsis->Release();
    }

    m_dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        12.0f, L"pl-PL", &m_fmtBold);
    if (m_fmtBold) {
        m_fmtBold->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_fmtBold->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    m_dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        11.5f, L"pl-PL", &m_fmtCenterSmall);
    if (m_fmtCenterSmall) {
        m_fmtCenterSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_fmtCenterSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject* ellipsis = nullptr;
        m_dwriteFactory->CreateEllipsisTrimmingSign(m_fmtCenterSmall, &ellipsis);
        m_fmtCenterSmall->SetTrimming(&trim, ellipsis);
        if (ellipsis) ellipsis->Release();
    }

    m_dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr,
        DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        13.0f, L"pl-PL", &m_fmtViewerHud);
    if (m_fmtViewerHud) {
        m_fmtViewerHud->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_fmtViewerHud->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    return true;
}

bool ExplorerApp::CreateDeviceResources() {
    if (m_rt) return true;

    RECT rc = {};
    GetClientRect(m_hwnd, &rc);
    D2D1_SIZE_U size = D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top);

    // Pixels are the client area's real ones; drawing code works in DIPs, which the target scales by m_dpi / 96
    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties();
    rtProps.dpiX = static_cast<float>(m_dpi);
    rtProps.dpiY = static_cast<float>(m_dpi);

    HRESULT hr = m_d2dFactory->CreateHwndRenderTarget(
        rtProps,
        D2D1::HwndRenderTargetProperties(m_hwnd, size, D2D1_PRESENT_OPTIONS_IMMEDIATELY),
        &m_rt);
    if (FAILED(hr)) return false;

    m_rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &m_solidBrush);
    return true;
}

void ExplorerApp::DiscardDeviceResources() {
    m_mediaPlayer.DiscardDeviceResources();
    m_imageCache.DiscardDeviceResources();
    ReleaseClipThumbs();
    if (m_solidBrush) {
        m_solidBrush->Release();
        m_solidBrush = nullptr;
    }
    if (m_rt) {
        m_rt->Release();
        m_rt = nullptr;
    }
}

void ExplorerApp::OnResize(UINT width, UINT height) {
    if (m_rt) {
        m_rt->Resize(D2D1::SizeU(width, height));
    }
    ClampScrollOffset();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

D2D1_SIZE_F ExplorerApp::ClientSizeDip() const {
    RECT rc = {};
    GetClientRect(m_hwnd, &rc);
    return D2D1::SizeF(PxToDip(rc.right - rc.left), PxToDip(rc.bottom - rc.top));
}

// Screen pixels of a point given in client DIPs (where popup menus open)
POINT ExplorerApp::ClientDipToScreen(float x, float y) const {
    POINT pt = { DipToPx(x), DipToPx(y) };
    ClientToScreen(m_hwnd, &pt);
    return pt;
}

// Shows a native child window (edit box) over a rectangle of the D2D layout
void ExplorerApp::PlaceChildDip(HWND child, float left, float top, float width, float height) {
    if (!child) return;
    m_childDipRects[child] = D2D1::RectF(left, top, left + width, top + height);
    SetWindowPos(child, HWND_TOP, DipToPx(left), DipToPx(top), DipToPx(width), DipToPx(height), SWP_SHOWWINDOW);
}

void ExplorerApp::RecreateEditFont() {
    HFONT oldFont = m_editFont;
    m_editFont = CreateFontW(
        -MulDiv(13, static_cast<int>(m_dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    for (HWND edit : { m_addressEdit, m_searchEdit, m_renameEdit }) {
        if (edit) SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), TRUE);
    }
    if (oldFont) DeleteObject(oldFont);
}

// The window moved to a monitor with another scale factor, or the user changed the scaling
void ExplorerApp::ApplyDpi(UINT dpi) {
    if (dpi < 48) dpi = 96;
    if (dpi == m_dpi) return;
    AppLog::Info(L"App", L"Display scaling changed: " + std::to_wstring(m_dpi) + L" -> " + std::to_wstring(dpi) + L" DPI");
    m_dpi = dpi;
    if (m_rt) m_rt->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
    RecreateEditFont();
    // Open edit boxes keep their place in the layout (and what the user typed)
    for (const auto& [child, r] : m_childDipRects) {
        if (IsWindow(child) && IsWindowVisible(child)) {
            SetWindowPos(child, nullptr, DipToPx(r.left), DipToPx(r.top), DipToPx(r.right - r.left), DipToPx(r.bottom - r.top),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

LRESULT CALLBACK ExplorerApp::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ExplorerApp* app = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<ExplorerApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        app->m_hwnd = hwnd;
    } else {
        app = reinterpret_cast<ExplorerApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (app) {
        return app->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT ExplorerApp::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (m_wmTaskbarBtnCreated != 0 && msg == m_wmTaskbarBtnCreated) {
        if (m_taskbarList) {
            m_taskbarList->Release();
            m_taskbarList = nullptr;
        }
        m_lastTbState = 0;
        m_lastTbPermille = -1;
        UpdateTaskbarProgress();
        return 0;
    }

    switch (msg) {
    case WM_SIZE:
        OnResize(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_ERASEBKGND:
        return 1;

#ifdef _WIN32
    case WM_CTLCOLOREDIT:
        // The address, search and rename boxes are real EDIT controls: in the dark theme they are dark as well
        // (they stayed white with black text, a bright box in a dark window)
        if (m_darkMode) {
            if (!m_darkEditBrush) m_darkEditBrush = CreateSolidBrush(RGB(0x18, 0x1B, 0x20));
            SetTextColor(reinterpret_cast<HDC>(wParam), RGB(0xE2, 0xE8, 0xF0));
            SetBkColor(reinterpret_cast<HDC>(wParam), RGB(0x18, 0x1B, 0x20));
            return reinterpret_cast<LRESULT>(m_darkEditBrush);
        }
        break;
#endif

    case WM_PAINT:
        OnPaint();
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_MEDIA) {
            if (!m_mediaPlayer.HasMedia()) return 0;
            bool changed = m_mediaPlayer.ContinueOpening();
            // A film opened in the viewer is meant to be watched: what Windows cannot play is converted at once. The
            // preview pane only offers it, or walking through a folder would convert every film in it.
            if (m_viewMode == ViewMode::FullViewer && m_mediaPlayer.WantsConversion()) changed = m_mediaPlayer.StartConversion() || changed;
            if (changed || m_mediaPlayer.IsPlaying()) InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (wParam == ID_TIMER_WORK_ANIM) {
            if (m_viewMode == ViewMode::Hardware && !IsProgramsView() && !IsMonitoringView() && !IsLanView() && !IsLogView() && !IsBackupsView() && !IsTransfersView() &&
                !IsClipboardView()) {
                m_hwInspector.ApplyStagedData();
                if (m_hwLiveRefresh) {
                    ULONGLONG now = GetTickCount64();
                    if (now - m_lastHwLiveUpdateTick >= 450) {
                        m_lastHwLiveUpdateTick = now;
                        m_hwInspector.UpdateLiveTelemetry();
                    }
                }
            }
            if (m_transfers.HasRunningJobs() || IsTransfersView()) {
                m_transfers.GetTelemetry();
            }
            UpdateTaskbarProgress();
            if (m_pendingDeferredDirRefresh && !m_transfers.HasRunningJobs()) {
                m_pendingDeferredDirRefresh = false;
                RefreshCurrentFolder();
            }
            {
                ULONGLONG nowMs = GetTickCount64();
                if (nowMs - m_lastBackupTickMs >= 4000) {
                    m_lastBackupTickMs = nowMs;
                    m_backups.TickScheduler();
                }
            }
            if (PreviewPaneVisible()) {
                m_contentPane.StepAnimation();
            }
            // A pull / branch switch changed the working tree: reload the listing once git is done
            if (m_gitReloadFolderWhenIdle && !m_git.IsBusy()) {
                m_gitReloadFolderWhenIdle = false;
                RefreshCurrentFolder();
            }
            // Log the end of background jobs the UI only polls
            {
                const bool gitBusy = m_git.IsBusy();
                if (m_gitWasBusy && !gitBusy && m_gitActionLogPending) {
                    m_gitActionLogPending = false;
                    std::wstring out = m_git.SnapshotOutput();
                    while (!out.empty() && (out.back() == L'\n' || out.back() == L'\r' || out.back() == L' ')) out.pop_back();
                    size_t nl = out.find_last_of(L'\n');
                    std::wstring lastLine = (nl == std::wstring::npos) ? out : out.substr(nl + 1);
                    if (m_git.LastActionSucceeded()) AppLog::Ok(L"Git", L"Action finished" + (lastLine.empty() ? std::wstring() : L": " + lastLine));
                    else AppLog::Error(L"Git", L"Action failed" + (lastLine.empty() ? std::wstring() : L": " + lastLine));
                }
                m_gitWasBusy = gitBusy;
                const bool lanScan = m_lan.IsScanning();
                if (m_lanWasScanning && !lanScan) {
                    AppLog::Ok(L"LAN", L"Network scan finished: " + std::to_wstring(m_lan.SnapshotHosts().size()) + L" host(s), " +
                                       std::to_wstring(m_lan.SnapshotSsdp().size()) + L" SSDP device(s)");
                }
                m_lanWasScanning = lanScan;
            }
            // Folder sizes the workers have found since the last look. They are fetched here, at the pace of
            // this timer, and not on a message for each result: WM_TIMER comes after input and after WM_PAINT,
            // so a scan of thousands of folders cannot keep the window from painting or from the user.
            // Fetching them reads every size of the folder, and sorts the list again when it is sorted by size
            // (170 ms for 15,000 entries): it gets a fifth of the window's time at most.
            if (GetTickCount64() >= m_nextFolderSizeSyncTick && m_fileEngine.TakeFolderSizesChanged()) {
                const ULONGLONG syncStartedTick = GetTickCount64();
                SyncFolderSizesFromCache();
                const ULONGLONG syncEndedTick = GetTickCount64();
                m_nextFolderSizeSyncTick = syncEndedTick + std::min<ULONGLONG>((syncEndedTick - syncStartedTick) * 4, 2000);
            }
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (wParam == ID_TIMER_DRIVES) {
#ifdef _WIN32
            KillTimer(m_hwnd, ID_TIMER_DRIVES);     // one shot, armed by WM_DEVICECHANGE
#endif
            OnDrivesChanged();
        } else if (wParam == ID_TIMER_UPDATE) {
            KillTimer(m_hwnd, ID_TIMER_UPDATE);
            StartUpdateCheckIfDue();
        } else if (wParam == ID_TIMER_MEMWATCH) {
            TickMemoryWatch();
        } else if (wParam == ID_TIMER_GIT) {
            if (GitDockVisible() && !m_git.IsBusy()) SyncGitRepo(true);
        } else if (wParam == ID_TIMER_MONITOR) {
            if (IsMonitoringView()) {
                // Long ranges are re-parsed less often (the recorder only appends one row per interval)
                if (m_monRangeIdx < 3 || GetTickCount64() - m_monLoadTick > 30000) m_monForceReload = true;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else {
                KillTimer(m_hwnd, ID_TIMER_MONITOR);
            }
        } else if (wParam == ID_TIMER_SLIDESHOW) {
            if (m_viewMode == ViewMode::FullViewer && m_viewerSlideshow && !m_items.empty()) {
                int oldFocus = m_focusedIndex;
                StepViewerImage(1);
                if (m_focusedIndex == oldFocus) {
                    // Wrap around to first image
                    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
                        if (m_items[i].isImage || m_items[i].isVideo) {
                            SelectSingle(i, true);
                            ResetViewerZoom();
                            EnsureItemVisible(i);
                            InvalidateRect(m_hwnd, nullptr, FALSE);
                            break;
                        }
                    }
                }
            } else {
                m_viewerSlideshow = false;
                KillTimer(m_hwnd, ID_TIMER_SLIDESHOW);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (m_renameEdit && IsWindowVisible(m_renameEdit)) {
            CommitAddressOrRenameEdit(m_renameEdit);
        }
        SetFocus(m_hwnd);
        CancelInlineEdits(false);
        OnMouseDown(PxToDip(GET_X_LPARAM(lParam)), PxToDip(GET_Y_LPARAM(lParam)), false, wParam);
        return 0;

    case WM_RBUTTONDOWN:
        if (m_renameEdit && IsWindowVisible(m_renameEdit)) {
            CommitAddressOrRenameEdit(m_renameEdit);
        }
        SetFocus(m_hwnd);
        CancelInlineEdits(false);
        OnMouseDown(PxToDip(GET_X_LPARAM(lParam)), PxToDip(GET_Y_LPARAM(lParam)), true, wParam);
        return 0;

    case WM_MBUTTONDOWN: {
        float mx = PxToDip(GET_X_LPARAM(lParam));
        float my = PxToDip(GET_Y_LPARAM(lParam));
        if (IsTabBarVisible()) {
            for (const auto& th : m_tabHits) {
                if (!th.isNewTabBtn && PathUtils::PtInRectF(mx, my, th.tabRect)) {
                    CloseTab(th.tabIndex);
                    return 0;
                }
            }
        }
        for (const auto& bc : m_breadcrumbs) {
            if (PathUtils::PtInRectF(mx, my, bc.hitRect) && !bc.path.empty()) {
                CreateNewTab(bc.path, true);
                return 0;
            }
        }
        if (IsSplitViewActive()) {
            for (const auto& bc : m_otherPane.breadcrumbs) {
                if (PathUtils::PtInRectF(mx, my, bc.hitRect) && !bc.path.empty()) {
                    CreateNewTab(bc.path, true);
                    return 0;
                }
            }
        }
        D2D1_RECT_F fullRect = GetFullWorkspaceRect();
        if (!m_isFullScreen && m_showNavPane && mx < m_treePaneWidth && my >= fullRect.top && my <= fullRect.bottom) {
            for (const auto& node : m_treeNodes) {
                if (PathUtils::PtInRectF(mx, my, node.hitRect) && !node.path.empty() && node.normKey != L"__HEADER_FTP__") {
                    CreateNewTab(node.path, true);
                    return 0;
                }
            }
        }
        D2D1_RECT_F contentRect = GetContentItemsRect();
        bool onItem = false;
        int hitIdx = HitTestItem(mx, my, contentRect, &onItem);
        if (hitIdx >= 0 && hitIdx < static_cast<int>(m_items.size()) && onItem && m_items[hitIdx].isDirectory) {
            CreateNewTab(m_items[hitIdx].fullPath, true);
            return 0;
        }
        return 0;
    }

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wParam);
        POINT pt = {};
        DragQueryPoint(hDrop, &pt);
        UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> dropped;
        dropped.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            std::wstring p(len, L'\0');
            DragQueryFileW(hDrop, i, p.data(), len + 1);
            if (!p.empty()) dropped.push_back(std::move(p));
        }
        DragFinish(hDrop);
        if (!dropped.empty()) {
            std::wstring dstDir = ResolveDropTargetFolder(PxToDip(pt.x), PxToDip(pt.y));
            if (dstDir.empty()) dstDir = m_currentPath;
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            ExecuteDropFiles(dropped, dstDir, ctrl, shift);
        }
        return 0;
    }

    case WM_CLOSE:
        SaveUiSettings(true);
        DestroyWindow(m_hwnd);
        return 0;

    case WM_ENDSESSION:
        // Windows is shutting down or the user is signing out: the process is ended right after this
        // message, without WM_CLOSE, so this is the last chance to save the settings.
        if (wParam) SaveUiSettings(true);
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt = {};
            GetCursorPos(&pt);
            ScreenToClient(m_hwnd, &pt);
            if (m_draggingTreeSplitter || m_draggingGitSplitter || m_draggingSplitSplitter || m_draggingPreviewSplitter || m_resizingCol >= 0 ||
                HitResizeHandle(PxToDip(pt.x), PxToDip(pt.y)) != 0 ||
                (PreviewPaneVisible() && m_contentPane.WantsHorizontalResizeCursor(PxToDip(pt.x), PxToDip(pt.y)))) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            // The crop frame of the viewer: the cursor says which way a corner or an edge would go
            if (IsViewerCropping()) {
                const float cx = PxToDip(pt.x), cy = PxToDip(pt.y);
                int grip = m_viewerCropDrag;
                if (grip == kCropGripNone) {
                    grip = ViewerCropGripAt(cx, cy);
                    // off the picture the arrow stays: the bars and the filmstrip are clicked there
                    const D2D1_RECT_F& pic = m_viewerImageRect;
                    if (grip == kCropGripNew && !(cx >= pic.left && cx <= pic.right && cy >= pic.top && cy <= pic.bottom)) grip = kCropGripNone;
                }
                LPCWSTR shape = nullptr;
                switch (grip) {
                case kCropGripTopLeft:
                case kCropGripBottomRight: shape = IDC_SIZENWSE; break;
                case kCropGripTopRight:
                case kCropGripBottomLeft:  shape = IDC_SIZENESW; break;
                case kCropGripTop:
                case kCropGripBottom:      shape = IDC_SIZENS; break;
                case kCropGripLeft:
                case kCropGripRight:       shape = IDC_SIZEWE; break;
#ifdef IDC_SIZEALL
                case kCropGripMove:        shape = IDC_SIZEALL; break;
#else
                case kCropGripMove:        shape = IDC_CROSS; break;     // the Linux build has no four-way arrow
#endif
                case kCropGripNew:         shape = IDC_CROSS; break;
                default: break;
                }
                if (shape) {
                    SetCursor(LoadCursorW(nullptr, shape));
                    return TRUE;
                }
            }
            // A side of the viewer's picture: a click there shows the previous / next file
            if (!m_viewerDraggingPan && ViewerSideForClick(PxToDip(pt.x), PxToDip(pt.y)) != 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_MOUSEMOVE:
        OnMouseMove(PxToDip(GET_X_LPARAM(lParam)), PxToDip(GET_Y_LPARAM(lParam)), wParam);
        return 0;

#ifdef _WIN32
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        // The mouse went to another window in the middle of a drag of items: Win+D showing the desktop, Alt+Tab,
        // another window coming to the front (WM_ACTIVATEAPP below). See InterruptItemDrag.
        if (!(msg == WM_CAPTURECHANGED && reinterpret_cast<HWND>(lParam) == m_hwnd)) InterruptItemDrag();
        break;
#endif

    case WM_APP_DRAG_HANDOFF:
        if (m_isDraggingItems) HandOffItemDrag();       // (ends the drag instead when the button is no longer held)
        return 0;

    case WM_LBUTTONUP:
        OnMouseUp(PxToDip(GET_X_LPARAM(lParam)), PxToDip(GET_Y_LPARAM(lParam)), false, wParam);
        return 0;

    case WM_RBUTTONUP:
        OnMouseUp(PxToDip(GET_X_LPARAM(lParam)), PxToDip(GET_Y_LPARAM(lParam)), true, wParam);
        return 0;

    case WM_LBUTTONDBLCLK:
        OnMouseDoubleClick(PxToDip(GET_X_LPARAM(lParam)), PxToDip(GET_Y_LPARAM(lParam)), wParam);
        return 0;

    case WM_MOUSEWHEEL: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(m_hwnd, &pt);
        OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam), PxToDip(pt.x), PxToDip(pt.y), GET_KEYSTATE_WPARAM(wParam));
        return 0;
    }

#ifdef WM_MOUSEHWHEEL
    case WM_MOUSEHWHEEL: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(m_hwnd, &pt);
        if (PreviewPaneVisible() && m_contentPane.OnMouseHWheel(GET_WHEEL_DELTA_WPARAM(wParam), PxToDip(pt.x), PxToDip(pt.y))) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return TRUE;
        }
        break;
    }
#endif

    case WM_DPICHANGED: {
        // Moved to a monitor with another scale factor (or the scaling changed): draw at the new DPI and take the
        // window size Windows suggests, which keeps the layout the same size in DIPs
        m_systemDpi = (HIWORD(wParam) >= 48) ? HIWORD(wParam) : 96;
        ApplyDpi(EffectiveDpi());
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            SetWindowPos(m_hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }

    case WM_XBUTTONDOWN:
        if (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) {
            NavigateBack();
        } else if (GET_XBUTTON_WPARAM(wParam) == XBUTTON2) {
            NavigateForward();
        }
        return TRUE;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        OnKeyDown(wParam);
        return 0;

    case WM_CHAR:
        OnChar(static_cast<wchar_t>(wParam));
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (id == ID_EDIT_SEARCH && code == EN_CHANGE) {
            if (m_settingSearchEditText) return 0;   // the text was set from code (SetSearchEditText), not typed
            wchar_t buf[256] = {};
            GetWindowTextW(m_searchEdit, buf, 256);
            if (IsProgramsView()) {
                // On the Programy tab the search box filters the program list instead of searching files
                m_progFilter = buf;
                m_hwScrollY = 0.0f;
            } else {
                m_filterText = buf;
                TriggerAsyncSearch();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if ((id == ID_EDIT_ADDRESS || id == ID_EDIT_RENAME || id == ID_EDIT_SEARCH) && code == EN_MAXTEXT) {
            CommitAddressOrRenameEdit(reinterpret_cast<HWND>(lParam));
        } else if ((id == ID_EDIT_ADDRESS || id == ID_EDIT_RENAME || id == ID_EDIT_SEARCH) && code == kEditCancelCode) {
            CancelInlineEdits(true);
        } else if (id == ID_EDIT_RENAME && code == EN_KILLFOCUS) {
            if (!m_renamingPath.empty() || m_renamingIndex >= 0 || m_editingSearchFieldCmd != 0) {
                CommitAddressOrRenameEdit(m_renameEdit);
            } else {
                CancelInlineEdits(false);
            }
        } else if (id == ID_EDIT_ADDRESS && code == EN_KILLFOCUS) {
            CancelInlineEdits(false);
        } else if (m_contentPane.GetNotepadEditHwnd() && reinterpret_cast<HWND>(lParam) == m_contentPane.GetNotepadEditHwnd() && code == EN_CHANGE) {
            m_contentPane.OnNotepadEditChanged();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_APP_THUMB_READY:
    case WM_APP_FULLIMG_READY:
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

#ifdef _WIN32
    case WM_ACTIVATEAPP:
        // A drive letter can come or go without any device notification (subst, net use in a console window, a
        // mapped drive Windows reconnects): looked at when the user comes back to this window. One cheap call.
        if (wParam && DriveListSignature() != m_driveListSignature) SetTimer(m_hwnd, ID_TIMER_DRIVES, 150, nullptr);
        if (!wParam) InterruptItemDrag();       // Win+D, Alt+Tab in the middle of a drag of items
        break;

    case WM_DEVICECHANGE:
        // A volume arrived or left (a USB stick, a card, a mounted image). Several notifications come for one
        // device: the drive list is rebuilt once, shortly after the last of them.
        if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) {
            const auto* hdr = reinterpret_cast<const DEV_BROADCAST_HDR*>(lParam);
            if (hdr && hdr->dbch_devicetype == DBT_DEVTYP_VOLUME) SetTimer(m_hwnd, ID_TIMER_DRIVES, 700, nullptr);
        }
        return TRUE;
#endif

    case WM_APP_UPDATE_INFO: {
        // The worker of StartUpdateCheckIfDue has GitHub's answer (an empty tag: no answer)
        std::unique_ptr<std::wstring> tag(reinterpret_cast<std::wstring*>(lParam));
        if (tag) OnUpdateCheckResult(*tag);
        return 0;
    }

    case WM_APP_VOLUME_MOUNTED: {
        // The worker of BeginMountVolume is done
        std::unique_ptr<VolumeMountResult> result(reinterpret_cast<VolumeMountResult*>(lParam));
        if (result) OnVolumeMounted(*result);
        return 0;
    }

    case WM_APP_PREVIEW_READY:
        // The preview pane's worker has read the selected file (a result for a file no longer selected is dropped)
        if (m_contentPane.OnPreviewLoaded()) InvalidateRect(m_hwnd, nullptr, FALSE);
        EnsureWorkAnimTimerState();
        return 0;

    case WM_APP_EXT_ICONS_READY: {
        // Listings made before a file type's icon was known show a generic icon for it until now
        m_fileEngine.AcknowledgeIconNotification();
        bool changed = m_fileEngine.RefreshIconIndices(m_allItems);
        changed = m_fileEngine.RefreshIconIndices(m_items) || changed;
        changed = m_fileEngine.RefreshIconIndices(m_otherPane.allItems) || changed;
        changed = m_fileEngine.RefreshIconIndices(m_otherPane.items) || changed;
        for (auto& tab : m_tabs) {
            changed = m_fileEngine.RefreshIconIndices(tab.allItems) || changed;
            changed = m_fileEngine.RefreshIconIndices(tab.items) || changed;
        }
        if (changed) InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_APP_CONVERTER_FOUND: {
        // Folders listed before ffmpeg.exe was found: their .rmvb, .mpg ... count as films from now on
        const auto update = [](std::vector<FileEntry>& entries) {
            for (FileEntry& e : entries) if (!e.isDirectory && IsConvertibleVideoExtension(e.ext)) e.isVideo = true;
        };
        update(m_allItems);
        update(m_items);
        for (auto& tab : m_tabs) {
            update(tab.allItems);
            update(tab.items);
        }
        SyncMediaPlayerToSelection();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_APP_NET_REACHED:
        // A network server asked in the background has answered: the folder that waited for it is opened now (or
        // the reason it cannot be is shown). An answer about another server leaves the waiting folder waiting.
        if (!m_pendingNetNav.path.empty() &&
            NetShares::CheckReachable(m_pendingNetNav.path, 0, m_lang) != NetShares::Reach::Pending) {
            const PendingNetNav pending = m_pendingNetNav;
            m_pendingNetNav = PendingNetNav();
            if (!m_statusToast.empty() && m_statusToast[0] == L'\x23F3') m_statusToast.clear();
            NavigateTo(pending.path, pending.addToHistory, pending.selectName);
        }
        return 0;

    case WM_APP_DIR_CHANGED: {
        const ULONGLONG startedTick = GetTickCount64();
        bool refresh = !m_isSearchActive && m_renamingIndex < 0 && m_renamingPath.empty() &&
                       m_renamePending.load() == 0 && m_mergePending.load() == 0 &&
                       !m_imageCache.IsAnyImageTransforming();
        if (refresh) {
            // A running delete job counts as "touching" the folders it works in, like a copy or a move
            bool activeXferHere = m_transfers.IsTouchingDirectory(m_currentNormKey);
            if (!activeXferHere && IsSplitViewActive() && !m_otherPane.currentPath.empty()) {
                activeXferHere = m_transfers.IsTouchingDirectory(PathUtils::NormalizePathKey(m_otherPane.currentPath));
            }
            if (activeXferHere) {
                ULONGLONG nowTick = GetTickCount64();
                if (nowTick - m_lastDirChangedWhileXferTick < 1500) {
                    m_pendingDeferredDirRefresh = true;
                    refresh = false;
                } else {
                    m_lastDirChangedWhileXferTick = nowTick;
                    m_pendingDeferredDirRefresh = false;
                }
            } else {
                m_pendingDeferredDirRefresh = false;
            }
        }
        if (refresh) RefreshCurrentFolder();
        if (refresh && !NetShares::IsNetworkPath(m_currentPath)) {
            // Subfolders of the open folder that another program deleted leave the navigation tree too. Only the
            // tree's subfolders that the new listing lacks are looked at on the disk (an open %TEMP% in the tree
            // can have thousands, and this runs on every change in the folder).
            std::unordered_set<std::wstring> listed;
            for (const FileEntry& e : m_allItems) {
                if (e.isDirectory) listed.insert(e.normKey.empty() ? PathUtils::NormalizePathKey(e.fullPath) : e.normKey);
            }
            std::vector<std::wstring> missing;
            for (const TreeNode& tn : m_treeNodes) {
                if (!tn.isHeader && !tn.path.empty() && !listed.count(tn.normKey) &&
                    PathUtils::NormalizePathKey(PathUtils::GetParentPath(tn.path)) == m_currentNormKey) {
                    missing.push_back(tn.path);
                }
            }
            if (!missing.empty()) PruneVanishedTreeFolders(missing);
        }
        // The folder watcher waits for this before it posts its next message, and then leaves the window alone
        // for a few times as long as the refresh took (see FileEngine::DirChangeHandled)
        m_fileEngine.DirChangeHandled(GetTickCount64() - startedTick);
        return 0;
    }

    case WM_APP_IMAGE_ROTATED: {
        m_imageCache.TakeCompletedRotations();
        auto transforms = m_imageCache.TakeCompletedTransforms();
        if (!transforms.empty()) {
            const bool pl = (m_lang == Lang::PL);
            int okCount = 0;
            int failCount = 0;
            ImageTransformResult lastOk = {};
            ImageTransformResult lastFail = {};
            for (const auto& tr : transforms) {
                if (tr.ok) {
                    ++okCount;
                    lastOk = tr;
                    wchar_t logBuf[512] = {};
                    swprintf_s(logBuf, L"%s -> %s (%ux%u px -> %ux%u px, %s -> %s)",
                        PathUtils::GetFileName(tr.srcPath).c_str(),
                        PathUtils::GetFileName(tr.outPath).c_str(),
                        tr.origW, tr.origH, tr.newW, tr.newH,
                        FileEngine::FormatSizeDetailed(tr.origBytes).c_str(),
                        FileEngine::FormatSizeDetailed(tr.newBytes).c_str());
                    AppLog::Ok(L"ImageTools", logBuf);
                } else {
                    ++failCount;
                    lastFail = tr;
                    AppLog::Error(L"ImageTools", PathUtils::GetFileName(tr.srcPath) + L": " + tr.errorMsg);
                }
            }
            if (okCount > 0) {
                wchar_t msg[512] = {};
                std::wstring outName = PathUtils::GetFileName(lastOk.outPath);
                std::wstring oldSz = FileEngine::FormatSizeDetailed(lastOk.origBytes);
                std::wstring newSz = FileEngine::FormatSizeDetailed(lastOk.newBytes);
                if (okCount == 1 && !m_imageCache.IsAnyImageTransforming()) {
                    swprintf_s(msg, pl
                        ? L"\x2713 Obraz gotowy: %s  (%u\xD7%u px \x2192 %u\xD7%u px,  %s \x2192 %s)%s"
                        : L"\x2713 Image ready: %s  (%u\xD7%u px \x2192 %u\xD7%u px,  %s \x2192 %s)%s",
                        outName.c_str(), lastOk.origW, lastOk.origH, lastOk.newW, lastOk.newH, oldSz.c_str(), newSz.c_str(),
                        // a JPEG that was only turned: its compressed data was moved, not made anew
                        lastOk.lossless ? (pl ? L"  \x2022  bez utraty jakości" : L"  \x2022  no quality lost") : L"");
                } else {
                    swprintf_s(msg, pl
                        ? L"\x2713 Przetworzono: %s  (%u\xD7%u px, %s)"
                        : L"\x2713 Processed: %s  (%u\xD7%u px, %s)",
                        outName.c_str(), lastOk.newW, lastOk.newH, newSz.c_str());
                }
                m_statusToast = msg;
                m_statusToastExpireTick = GetTickCount64() + 5500;
                if (!m_imageCache.IsAnyImageTransforming() &&
                    PathUtils::NormalizePathKey(PathUtils::GetParentPath(lastOk.srcPath)) == m_currentNormKey) {
                    RefreshCurrentFolder(m_viewMode == ViewMode::FullViewer ? lastOk.srcPath : lastOk.outPath);
                }
            } else if (failCount > 0) {
                m_statusToast = (pl ? L"\x2717 Błąd przetwarzania obrazu: " : L"\x2717 Image processing error: ") +
                                PathUtils::GetFileName(lastFail.srcPath) + L" (" + lastFail.errorMsg + L")";
                m_statusToastExpireTick = GetTickCount64() + 6000;
            }
        }
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_APP_FOLDER_SIZE_UPDATED:
        // Sent once when the size workers have run out of work (and by the drive probes). Acknowledged before
        // the sizes are read, so that a result stored from here on is announced again.
        m_fileEngine.AcknowledgeSizeNotification();
        SyncFolderSizesFromCache();
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

    case WM_APP_SEARCH_UPDATED:
        if (m_isSearchActive) {
            m_fileEngine.SyncSearchResults(m_items, m_searchProgress);
            FileEngine::SortEntries(m_items, m_sortCol, m_sortAsc);
            ClampScrollOffset();
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_APP_LOG_ADDED:
        if (IsLogView()) InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;

    case WM_CLIPBOARDUPDATE:
        OnClipboardChanged();
        return 0;

#ifdef _WIN32
    case WM_INITMENUPOPUP:
        // The context menu's "Open with" submenu gets its programs the first time it opens
        if (FillOpenWithPopup(reinterpret_cast<HMENU>(wParam))) return 0;
        break;
#endif

    case WM_APP_MEMORY_CLOSED: {
        std::unique_ptr<MemoryCloseResult> r(reinterpret_cast<MemoryCloseResult*>(lParam));
        if (!r) return 0;
        const bool pl = (m_lang == Lang::PL);
        TickMemoryWatch();
        if (r->stillPids.empty()) {
            m_statusToast = (pl ? L"\x2713 Zamknięto: " : L"\x2713 Closed: ") + r->name +
                            (m_memPct >= 0 ? (pl ? L" - pamięć wirtualna: " : L" - virtual memory: ") + std::to_wstring(m_memPct) + L"%" : std::wstring());
            m_statusToastExpireTick = GetTickCount64() + 8000;
            AppLog::Ok(L"Memory", L"Closed: " + r->name);
        } else if (!r->forced) {
            m_statusToast.clear();
            const std::wstring q = pl
                ? L"Program \"" + r->name + L"\" nadal działa (procesy: " + std::to_wstring(r->stillPids.size()) + L").\n\n"
                  L"Zakończyć go na siłę? Niezapisane dane w nim przepadną."
                : L"\"" + r->name + L"\" is still running (processes: " + std::to_wstring(r->stillPids.size()) + L").\n\n"
                  L"End it by force? Unsaved data in it will be lost.";
            if (MessageBoxW(m_hwnd, q.c_str(), pl ? L"Pamięć wirtualna" : L"Virtual memory", MB_YESNO | MB_ICONWARNING) == IDYES) {
                StartMemoryProgramClose(r->name, r->stillPids, r->stillTicks, true);
            }
        } else {
            m_statusToast = (pl ? L"\x2717 Nie udało się zamknąć: " : L"\x2717 Could not close: ") + r->name +
                            (r->accessDenied ? (pl ? L" (brak uprawnień)" : L" (access denied)") : std::wstring());
            m_statusToastExpireTick = GetTickCount64() + 8000;
            AppLog::Error(L"Memory", L"Could not end: " + r->name + L" (" + std::to_wstring(r->stillPids.size()) + L" process(es) left)");
        }
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_APP_RENAME_DONE: {
        std::unique_ptr<RenameJobResult> r(reinterpret_cast<RenameJobResult*>(lParam));
        if (!r) return 0;
        if (m_renamePending.load() > 0) --m_renamePending;
        if (m_renamePending.load() == 0) m_renamePendingText.clear();
        const bool pl = (m_lang == Lang::PL);
        const std::wstring arrow = r->oldName + L"  \x2192  " + r->newName;
        if (r->ok && r->verified) {
            m_statusToast = (pl ? L"\x2713 Zmieniono nazwę: " : L"\x2713 Renamed: ") + arrow;
            m_statusToastExpireTick = GetTickCount64() + 5000;
            AppLog::Ok(L"Rename", L"Renamed and verified: " + r->oldPath + L"  ->  " + r->newPath);
        } else if (r->ok) {
            m_statusToast = (pl ? L"\x26A0 Zmiana nazwy zgłoszona jako udana, ale nie udało się jej potwierdzić: " : L"\x26A0 Rename reported success but could not be verified: ") + arrow;
            m_statusToastExpireTick = GetTickCount64() + 6000;
            AppLog::Warn(L"Rename", L"Reported success but the new name was not found afterwards: " + r->oldPath + L"  ->  " + r->newPath);
        } else {
            ShowRenameFailure(r->oldName, r->newName, SystemErrorText(r->error), r->error);
        }
        // Reload only when the user is still looking at the folder that contains the item
        if (PathUtils::NormalizePathKey(PathUtils::GetParentPath(r->oldPath)) == m_currentNormKey) {
            RefreshCurrentFolder(r->ok ? r->newPath : r->oldPath);
        }
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);

        // When an inline rename failed because a process holds an open handle / CWD / DLL lock on the file or folder,
        // open the Lock Inspector so the user can surgically unlock handles or close the process and retry in 1 click!
        if (!r->ok && !r->oldPath.empty() &&
            !IsVirtualFolder(r->oldPath) && !FtpClient::IsFtpPath(r->oldPath) && !RepoBrowser::IsRepoUrl(r->oldPath) &&
            IsLockOrPermissionWin32Error(r->error, /*includeAccessAndDir=*/true))
        {
            const std::wstring oldPathCopy = r->oldPath;
            const std::wstring oldNameCopy = r->oldName;
            const std::wstring newNameCopy = r->newName;

            LockDialogCallbacks cb;
            cb.failureOp = LockFailureOpKind::Rename;
            cb.operationSummary = oldNameCopy + L"  \x2192  " + newNameCopy;
            cb.failedDeleteCount = 1u;
            cb.deleteErrors = { { oldPathCopy, r->newPath, r->error, SystemErrorText(r->error), 0u } };
            cb.querySelfHold = [this]() -> SelfHoldInfo {
                SelfHoldInfo sh;
                sh.mediaPath = m_mediaPlayer.GetCurrentPath();
                sh.previewPath = m_contentPane.GetPreviewStateForTesting().currentPath;
                if (!IsVirtualFolder(m_currentPath) && !FtpClient::IsFtpPath(m_currentPath) && !RepoBrowser::IsRepoUrl(m_currentPath)) {
                    sh.activeFolderPath = m_currentPath;
                }
                return sh;
            };
            cb.releaseSelfHold = [this, oldPathCopy]() {
                m_mediaPlayer.CloseMedia();
                KillTimer(m_hwnd, ID_TIMER_MEDIA);
                m_contentPane.SyncToSelection(nullptr, false);
                m_imageCache.EvictPath(oldPathCopy);
                const std::wstring curNorm = PathUtils::NormalizePathKey(m_currentPath);
                const std::wstring tgtNorm = PathUtils::NormalizePathKey(oldPathCopy);
                if (!curNorm.empty() && !tgtNorm.empty() &&
                    (curNorm == tgtNorm ||
                     (curNorm.size() > tgtNorm.size() + 1u &&
                      (curNorm[tgtNorm.size()] == L'\\' || curNorm[tgtNorm.size()] == L'/') &&
                      curNorm.compare(0, tgtNorm.size(), tgtNorm) == 0)))
                {
                    const std::wstring parent = PathUtils::GetParentPath(oldPathCopy);
                    if (!parent.empty() && parent != oldPathCopy) NavigateTo(parent, true);
                }
            };
            cb.retryDeleteJob = [this, oldPathCopy, oldNameCopy, newNameCopy]() {
                StartRenameJob(oldPathCopy, oldNameCopy, newNameCopy);
            };
            FileLockInspector::ShowFileLockInspectorDialog(
                m_hwnd, m_hInstance, m_editFont, m_lang, { oldPathCopy }, cb);
        }
        return 0;
    }

    case WM_APP_MERGE_DONE: {
        std::unique_ptr<MergeFolderResult> r(reinterpret_cast<MergeFolderResult*>(lParam));
        if (!r) return 0;
        m_fileEngine.RemovePendingHiddenPath(r->srcDir);
        if (m_mergePending.load() > 0) --m_mergePending;
        if (m_mergePending.load() == 0) {
            m_mergePendingText.clear();
            *m_mergeMovedCount = 0;
        }
        const bool pl = (m_lang == Lang::PL);
        const std::wstring arrow = r->srcName + L"  \x2192  " + r->dstName;
        for (const auto& note : r->collisionNotes) {
            AppLog::Warn(L"Merge", L"Duplicate file kept under new name: " + note);
        }
        if (r->failures.empty() && r->srcRemoved) {
            std::wstring stats = (pl ? L" (przeniesiono " : L" (moved ") + std::to_wstring(r->movedItems) + (pl ? L" el." : L" item(s)");
            if (r->renamedCollisions > 0) {
                stats += (pl ? L", zachowano duplikatów: " : L", duplicates kept: ") + std::to_wstring(r->renamedCollisions);
            }
            stats += L")";
            m_statusToast = (pl ? L"\x2713 Scalono foldery: " : L"\x2713 Folders merged: ") + arrow + stats;
            m_statusToastExpireTick = GetTickCount64() + 6500;
            AppLog::Ok(L"Merge", L"Merged and verified (source folder removed): " + r->srcDir + L"  ->  " + r->dstDir + stats);
        } else if (r->failures.empty() && !r->srcRemoved) {
            m_statusToast = (pl ? L"\x26A0 Scalono pliki, ale folder źródłowy nadal istnieje: " : L"\x26A0 Files merged, but source folder still exists: ") + arrow;
            m_statusToastExpireTick = GetTickCount64() + 7500;
            AppLog::Warn(L"Merge", L"Moved items but source folder still exists: " + r->srcDir);
        } else {
            const auto& f0 = r->failures.front();
            std::wstring errTxt = f0.error ? SystemErrorText(f0.error) : std::wstring(pl ? L"błąd dostępu" : L"access error");
            m_statusToast = (pl ? L"\x2717 Błąd scalania: " : L"\x2717 Merge error: ") + arrow + L"  \x2014  " +
                            PathUtils::GetFileName(f0.path) + L": " + errTxt;
            m_statusToastExpireTick = GetTickCount64() + 9000;
            for (const auto& f : r->failures) {
                AppLog::Error(L"Merge", L"Failed on " + f.path + L"  ->  " + (f.error ? SystemErrorText(f.error) : std::wstring(L"unknown error")));
            }
        }
        if (PathUtils::NormalizePathKey(PathUtils::GetParentPath(r->srcDir)) == m_currentNormKey) {
            RefreshCurrentFolder(r->dstDir);
        }
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_APP_EXTRACT_DONE: {
        std::unique_ptr<ExtractJobResult> r(reinterpret_cast<ExtractJobResult*>(lParam));
        if (!r) return 0;
        if (m_extractPending.load() > 0) --m_extractPending;
        if (m_extractPending.load() == 0) m_extractPendingText.clear();
        m_extractLastDoneKey = PathUtils::NormalizePathKey(r->archivePath) + L"|" + PathUtils::NormalizePathKey(r->targetFolder);
        m_extractLastDoneTick = GetTickCount64();
        m_extractActive.erase(m_extractLastDoneKey);
        const bool pl = (m_lang == Lang::PL);
        std::wstring toast;
        if (r->ok) {
            toast = r->toSubfolder
                ? (pl ? L"\x2713 Rozpakowano do folderu: " : L"\x2713 Extracted to subfolder: ")
                : (pl ? L"\x2713 Rozpakowano archiwum do: " : L"\x2713 Extracted archive to: ");
            toast += r->targetFolder;
        } else {
            toast = (pl ? L"\x2717 Nie udało się rozpakować archiwum: " : L"\x2717 The archive could not be extracted: ") +
                    PathUtils::GetFileName(r->archivePath);
        }
        // Say what was not done the plain way, so that nothing looks as if it had been replaced or lost
        if (r->keptExisting > 0) {
            toast += (pl ? L"  \x2022  istniejących plików nie zastąpiono: " : L"  \x2022  existing files not replaced: ") +
                     std::to_wstring(r->keptExisting) + (pl ? L" (nowe zapisano jako \"nazwa (2)\")" : L" (new ones saved as \"name (2)\")");
        }
        if (r->refused > 0) {
            toast += (pl ? L"  \x2022  pominięto wpisy wychodzące poza folder: " : L"  \x2022  skipped entries pointing outside the folder: ") +
                     std::to_wstring(r->refused);
        }
        m_statusToast = toast;
        m_statusToastExpireTick = GetTickCount64() + (r->ok ? 6500 : 9000);
        const std::wstring logLine = r->archivePath + L"  ->  " + r->targetFolder +
            L"  (existing files kept: " + std::to_wstring(r->keptExisting) + L", entries refused: " + std::to_wstring(r->refused) + L")";
        if (r->ok) AppLog::Ok(L"Extract", L"Extracted: " + logLine);
        else AppLog::Error(L"Extract", L"Could not extract: " + logLine);

        // Show what arrived when the folder on screen is the one that was unpacked into, or the one above it
        const std::wstring targetKey = PathUtils::NormalizePathKey(r->targetFolder);
        if (targetKey == m_currentNormKey || PathUtils::NormalizePathKey(PathUtils::GetParentPath(r->targetFolder)) == m_currentNormKey) {
            RefreshCurrentFolder();
        }
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_APP_TRANSFER_UPDATE: {
        const bool pl = (m_lang == Lang::PL);
        auto events = m_transfers.TakeCompletionEvents();
        bool needRefreshMain = false;
        bool needRefreshOther = false;
        std::wstring otherNorm = m_otherPane.currentPath.empty() ? L"" : PathUtils::NormalizePathKey(m_otherPane.currentPath);

        std::vector<TransferCompletionEvent> deleteProblems;
        std::vector<TransferCompletionEvent> transferLockProblems;
        std::vector<std::wstring> goneFromTree;     // folders the jobs may have taken away from the navigation tree
        bool anyDeleteEnded = false;
        bool sizesForgotten = false;                // see FileEngine::EndDelete
        for (const auto& ev : events) {
            if (ev.op == TransferOp::Move && !ev.sourceDirs.empty()) {
                // A move names only the folders it took items from: their nodes in the tree are looked at
                std::unordered_set<std::wstring> fromKeys;
                for (const auto& sd : ev.sourceDirs) fromKeys.insert(PathUtils::NormalizePathKey(sd));
                for (const TreeNode& tn : m_treeNodes) {
                    if (!tn.isHeader && !tn.path.empty() && fromKeys.count(PathUtils::NormalizePathKey(PathUtils::GetParentPath(tn.path)))) {
                        goneFromTree.push_back(tn.path);
                    }
                }
            }
            if (ev.op == TransferOp::Delete) {
                goneFromTree.insert(goneFromTree.end(), ev.sources.begin(), ev.sources.end());
                // Whatever the job could not remove is still on disk and has to be listed again. What it removed is
                // taken off the known sizes of the folders above it: the tree's, the listing's, the treemap's
                // blocks (a block deleted from inside a folder of the treemap / sunburst, through its own menu).
                anyDeleteEnded = true;
                if (m_fileEngine.EndDelete(ev.sources)) sizesForgotten = true;
                for (const auto& sd : ev.sourceDirs) {
                    std::wstring sNorm = PathUtils::NormalizePathKey(sd);
                    if (sNorm == m_currentNormKey) needRefreshMain = true;
                    if (!otherNorm.empty() && sNorm == otherNorm) needRefreshOther = true;
                }
                if (ReportDeleteJobResult(ev)) deleteProblems.push_back(ev);
                continue;
            }

            std::wstring dstNorm = PathUtils::NormalizePathKey(ev.targetDir);
            if (dstNorm == m_currentNormKey) needRefreshMain = true;
            if (!otherNorm.empty() && dstNorm == otherNorm) needRefreshOther = true;
            for (const auto& sd : ev.sourceDirs) {
                std::wstring sNorm = PathUtils::NormalizePathKey(sd);
                if (sNorm == m_currentNormKey) needRefreshMain = true;
                if (!otherNorm.empty() && sNorm == otherNorm) needRefreshOther = true;
            }

            std::wstring dstLeaf = FtpClient::IsFtpPath(ev.targetDir)
                ? FtpClient::GetFtpLeafName(ev.targetDir)
                : PathUtils::GetFileName(ev.targetDir);
            if (dstLeaf.empty()) dstLeaf = ev.targetDir;
            const wchar_t* verbPl = (ev.op == TransferOp::Move) ? L"Przeniesiono " : L"Skopiowano ";
            const wchar_t* verbEn = (ev.op == TransferOp::Move) ? L"Moved " : L"Copied ";

            if (ev.finalState == TransferJobState::Cancelled) {
                m_statusToast = (pl ? L"\x26A0 Anulowano transfer do " : L"\x26A0 Cancelled transfer to ") + dstLeaf;
                m_statusToastExpireTick = GetTickCount64() + 3600;
                AppLog::Warn(L"Transfer", L"Job #" + std::to_wstring(ev.jobId) + L" cancelled -> " + ev.targetDir);
            } else if (ev.finalState == TransferJobState::CompletedWithErrors) {
                m_statusToast = (pl ? L"\x26A0 Transfer z błędami (" : L"\x26A0 Transfer with errors (") +
                                std::to_wstring(ev.errorCount) + (pl ? L"): kliknij [Transfery] aby ponowić" : L"): open [Transfers] to retry");
                m_statusToastExpireTick = GetTickCount64() + 5500;
                AppLog::Warn(L"Transfer", L"Job #" + std::to_wstring(ev.jobId) + L" finished with " +
                             std::to_wstring(ev.errorCount) + L" error(s) -> " + ev.targetDir);
                for (const auto& fe : ev.firstErrors) {
                    const bool isLockErr = IsLockOrPermissionWin32Error(
                        fe.win32Error, /*includeAccessAndDir=*/ev.op == TransferOp::Move);
                    if (isLockErr && !fe.srcPath.empty() &&
                        !IsVirtualFolder(fe.srcPath) && !FtpClient::IsFtpPath(fe.srcPath) && !RepoBrowser::IsRepoUrl(fe.srcPath))
                    {
                        transferLockProblems.push_back(ev);
                        break;
                    }
                }
            } else {
                wchar_t secBuf[32] = {};
                swprintf_s(secBuf, L"%.2f s", static_cast<double>(ev.elapsedMs) / 1000.0);
                m_statusToast = L"\x2713 " + std::wstring(pl ? verbPl : verbEn) +
                                std::to_wstring(ev.doneFiles) + (pl ? L" el. (" : L" item(s) (") +
                                FileEngine::FormatSizeDetailed(ev.doneBytes) + L")  \x2192  " + dstLeaf +
                                L"  \x2022  " + secBuf + L" (" + TransferManager::FormatSpeed(ev.avgBytesPerSec) + L")";
                m_statusToastExpireTick = GetTickCount64() + 4500;
                AppLog::Ok(L"Transfer", std::wstring(ev.op == TransferOp::Move ? L"Move" : L"Copy") + L" #" +
                           std::to_wstring(ev.jobId) + L": " + std::to_wstring(ev.doneFiles) + L" files (" +
                           FileEngine::FormatSizeDetailed(ev.doneBytes) + L") -> " + ev.targetDir +
                           L" @ " + TransferManager::FormatSpeed(ev.avgBytesPerSec));
            }
        }

        if (needRefreshMain) {
            m_pendingDeferredDirRefresh = false;
            RefreshCurrentFolder();
        }
        if (needRefreshOther && IsSplitViewActive()) {
            m_pendingDeferredDirRefresh = false;
            int prevActive = m_activePane;
            SwapWithOtherPane();
            m_activePane = 1 - prevActive;
            RefreshCurrentFolder();
            SwapWithOtherPane();
            m_activePane = prevActive;
        }
        if (!goneFromTree.empty()) PruneVanishedTreeFolders(goneFromTree);
        if (anyDeleteEnded) {
            // A removed folder whose size was not known, or a size worked out while the job ran: such sizes were
            // forgotten (see FileEngine::EndDelete)
            if (sizesForgotten) AskAgainForForgottenSizes();
            SyncFolderSizesFromCache();
        }
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        // Shown last, once the lists are up to date: what a delete or transfer job could not move/copy/remove, and why
        for (const auto& ev : deleteProblems) ShowDeleteFailures(ev);
        for (const auto& ev : transferLockProblems) ShowTransferLockFailures(ev);
        return 0;
    }

    case WM_DESTROY:
        RemoveClipboardFormatListener(m_hwnd);
        ReleaseClipThumbs();
        m_openWithMenuApps.clear();
        m_shellEmulator.ReleaseOpenWithCache();
        RepoBrowser::Shutdown();            // ends a repository read still running (and the svn / git it runs)
        NetShares::Shutdown();              // a server that answers later has no window to tell
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
        KillTimer(m_hwnd, ID_TIMER_WORK_ANIM);
        m_workAnimIntervalMs = 0;
        if (m_taskbarList) {
            m_taskbarList->SetProgressState(m_hwnd, TBPF_NOPROGRESS);
            m_taskbarList->Release();
            m_taskbarList = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

void ExplorerApp::SyncMediaPlayerToSelection() {
    // The preview pane shows the focused item only while it is selected, as in Windows Explorer: after a Ctrl+click
    // took it out of the selection the pane shows the one item still selected, if there is one, and otherwise
    // empties and its film stops - as after a click on empty space (forum #53: the last preview stayed until the
    // pane was closed). The full viewer shows the focused item.
    const FileEntry* shown = nullptr;
    if (m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size()) &&
        (m_viewMode == ViewMode::FullViewer || m_items[m_focusedIndex].isSelected)) {
        shown = &m_items[m_focusedIndex];
    } else if (m_viewMode != ViewMode::FullViewer) {
        for (const FileEntry& e : m_items) {
            if (!e.isSelected) continue;
            if (shown) { shown = nullptr; break; }      // more than one: none of them
            shown = &e;
        }
    }
    m_contentPane.SyncToSelection(shown, PreviewPaneVisible());
    EnsureWorkAnimTimerState();

    bool inMediaViewer = (m_viewMode == ViewMode::FullViewer || PreviewPaneVisible());
    if (inMediaViewer && shown) {
        const FileEntry& item = *shown;
        if (item.isVideo || item.isAudio) {
            std::wstring mediaPath = item.fullPath;
            if (GetFileAttributesW(mediaPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                std::wstring arcFile, innerEntry;
                if (ArchiveExplorer::SplitVirtualArchivePath(mediaPath, arcFile, innerEntry) && !innerEntry.empty()) {
                    std::wstring tempFile;
                    if (ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerEntry, tempFile) && !tempFile.empty()) {
                        mediaPath = tempFile;
                    }
                }
            }
            if (m_mediaPlayer.GetCurrentPath() != mediaPath) {
                m_mediaPlayer.OpenAndPlay(mediaPath);
                SetTimer(m_hwnd, ID_TIMER_MEDIA, 33, nullptr);
            }
            return;
        }
    }
    if (m_mediaPlayer.HasMedia()) {
        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
    }
}

void ExplorerApp::NavigateTo(const std::wstring& path, bool addToHistory, const std::wstring& selectFileName) {
#ifndef _WIN32
    if (IsUnmountedVolumePath(path)) {
        // A stick or card that is plugged in but not mounted: it is mounted first, and its folder is opened when
        // that has worked (OnVolumeMounted)
        BeginMountVolume(UnmountedVolumeDevice(path));
        return;
    }
#endif
    std::wstring resolvedInput = FileEngine::ResolveAddressInput(path, m_currentPath);
    std::wstring cleanPath = resolvedInput.empty() ? PathUtils::TrimTrailingSlashes(path) : resolvedInput;
    // A newer navigation replaces one that waits for a network server, and its "connecting" note
    if (!m_pendingNetNav.path.empty() && !m_statusToast.empty() && m_statusToast[0] == L'\x23F3') m_statusToast.clear();
    m_pendingNetNav = PendingNetNav();

    if (cleanPath == L"NETWORK") {
        // "Sieć" (Network): the LAN scanner is Explorer2's network place (its hosts open their shares)
        ExecuteRibbonCommand(CMD_TAB_LAN);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (FtpClient::IsFtpPath(cleanPath)) {
        std::wstring ftpErr;
        if (!FtpClient::CanReachFtpEndpoint(cleanPath, &ftpErr)) {
            m_statusToast = ftpErr.empty()
                ? (m_lang == Lang::PL ? L"Brak odpowiedzi serwera FTP" : L"FTP server is unreachable")
                : ftpErr;
            m_statusToastExpireTick = GetTickCount64() + 5000;
            AppLog::Warn(L"FTP", m_statusToast);
            if (m_currentPath.empty()) {
                NavigateTo(L"THIS_PC", false);
                return;
            }
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    } else if (RepoBrowser::IsRepoUrl(cleanPath)) {
        // A repository folder: RepoBrowser lists it in the background (the view says so until it arrives)
    } else if (!IsVirtualFolder(cleanPath)) {
        if (NetShares::IsNetworkPath(cleanPath)) {
            // \\server\share\... or a drive mapped to a share: the server is asked in the background first. Windows
            // waits ~20 s for one that does not answer, and the window must not freeze for that.
            std::wstring netMessage;
            const NetShares::Reach reach = NetShares::CheckReachable(cleanPath, 1500, m_lang, &netMessage);
            if (reach != NetShares::Reach::Ok) {
                if (m_currentPath.empty()) NavigateTo(L"THIS_PC", false);   // at start-up: not an empty window
                if (reach == NetShares::Reach::Pending) {
                    m_pendingNetNav.path = cleanPath;                         // opened when the server answers
                    m_pendingNetNav.selectName = selectFileName;
                    m_pendingNetNav.addToHistory = addToHistory;
                    m_statusToast = (m_lang == Lang::PL ? L"\x23F3 Łączenie z " : L"\x23F3 Connecting to ") + cleanPath + L"\x2026";
                    m_statusToastExpireTick = GetTickCount64() + 60000;
                    AppLog::Info(L"Navigate", L"Waiting for the network server of " + cleanPath);
                } else {
                    m_statusToast = L"\x26A0 " + netMessage;
                    m_statusToastExpireTick = GetTickCount64() + 6000;
                    AppLog::Warn(L"Navigate", netMessage);
                }
                EnsureWorkAnimTimerState();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        } else {
            std::wstring offlineName;
            if (m_fileEngine.IsDriveOffline(cleanPath, m_lang, &offlineName)) {
                m_statusToast = (m_lang == Lang::PL ? L"Dysk jest niedostępny (offline): " : L"Drive is unavailable (offline): ") + offlineName;
                m_statusToastExpireTick = GetTickCount64() + 4000;
                AppLog::Warn(L"Navigate", L"Drive unavailable (offline): " + cleanPath);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
        DWORD attrs = GetFileAttributesW(cleanPath.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            const DWORD err = (attrs == INVALID_FILE_ATTRIBUTES) ? GetLastError() : ERROR_DIRECTORY;
            if (!ArchiveExplorer::IsVirtualArchivePath(cleanPath)) {
                AppLog::Warn(L"Navigate", L"Folder not found or not a folder: " + cleanPath);
                const bool pl = (m_lang == Lang::PL);
                const wchar_t* what = (err == ERROR_DIRECTORY) ? (pl ? L"To nie jest folder: " : L"Not a folder: ")
                    : (err == ERROR_ACCESS_DENIED || err == ERROR_NETWORK_ACCESS_DENIED || err == ERROR_LOGON_FAILURE)
                        ? (pl ? L"Brak dostępu: " : L"Access denied: ")
                        : (pl ? L"Nie znaleziono folderu: " : L"Folder not found: ");
                m_statusToast = L"\x26A0 " + std::wstring(what) + cleanPath;
                m_statusToastExpireTick = GetTickCount64() + 5000;
                EnsureWorkAnimTimerState();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                if (m_currentPath.empty()) NavigateTo(L"THIS_PC", false);   // at start-up: not an empty window
                return;
            }
        }
#ifndef _WIN32
        // A folder that exists but may not be listed (another user's home, /root, a 0700 folder): say so and stay
        // where we were, as Windows Explorer does, instead of showing it as an empty folder
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
            ::access(Explorer2::Compat::NativePath(cleanPath.c_str()).c_str(), R_OK | X_OK) != 0 &&
            (errno == EACCES || errno == EPERM)) {
            AppLog::Warn(L"Navigate", L"Access denied: " + cleanPath);
            m_statusToast = L"\x26A0 " + std::wstring(m_lang == Lang::PL ? L"Brak dost\x0119pu: " : L"Access denied: ") + cleanPath;
            m_statusToastExpireTick = GetTickCount64() + 5000;
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            if (m_currentPath.empty()) NavigateTo(L"THIS_PC", false);   // at start-up: not an empty window
            return;
        }
#endif
    }

    m_mediaPlayer.CloseMedia();
    KillTimer(m_hwnd, ID_TIMER_MEDIA);

    // Save current folder's scroll offset and focused item before leaving
    const std::wstring prevPath = m_currentPath;
    if (!m_currentNormKey.empty() && !m_isSearchActive) {
        FolderViewState& saved = m_folderViewStates[m_currentNormKey];
        saved.scrollY = m_scrollY;
        saved.filmstripScrollX = m_filmstripScrollX;
        if (m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) {
            saved.focusedPath = m_items[m_focusedIndex].fullPath;
        }
    }

    // If leaving a subfolder back to its parent/ancestor (via Back, Up, or Breadcrumb), remember the subfolder we came from
    std::wstring effectiveSelectName = selectFileName;
    if (effectiveSelectName.empty() && !prevPath.empty() && !IsVirtualFolder(prevPath)) {
        if (cleanPath == L"THIS_PC" && ((prevPath.size() >= 2 && prevPath[1] == L':') || prevPath[0] == L'/')) {
            effectiveSelectName = (prevPath[0] == L'/') ? L"/" : (prevPath.substr(0, 2) + L"\\");
        } else if (!IsVirtualFolder(cleanPath)) {
            std::wstring cleanPrefix = PathUtils::EnsureTrailingSlash(cleanPath);
            if (prevPath.size() > cleanPrefix.size() &&
                _wcsnicmp(prevPath.c_str(), cleanPrefix.c_str(), cleanPrefix.size()) == 0) {
                std::wstring rel = prevPath.substr(cleanPrefix.size());
                size_t slash = rel.find_first_of(L"\\/");
                effectiveSelectName = (slash == std::wstring::npos) ? rel : rel.substr(0, slash);
            }
        }
    }

    m_currentPath = cleanPath;
    m_currentNormKey = NormalizeNavDirKey(cleanPath);
    RecordVisitedDirectory(m_currentPath);
    m_fileEngine.WatchDirectory(m_currentPath);

    if (m_viewMode == ViewMode::Hardware) {
        m_viewMode = m_lastNonViewerMode;
        if (m_activeRibbonTab == RibbonTab::Hardware ||
            m_activeRibbonTab == RibbonTab::Programs ||
            m_activeRibbonTab == RibbonTab::Monitoring ||
            m_activeRibbonTab == RibbonTab::Lan ||
            m_activeRibbonTab == RibbonTab::Log ||
            m_activeRibbonTab == RibbonTab::Backups ||
            m_activeRibbonTab == RibbonTab::Transfers ||
            m_activeRibbonTab == RibbonTab::Clipboard) {
            m_activeRibbonTab = RibbonTab::Home;
        }
    }

    if (addToHistory) {
        if (m_historyIndex + 1 < static_cast<int>(m_history.size())) {
            m_history.erase(m_history.begin() + m_historyIndex + 1, m_history.end());
        }
        if (m_history.empty() || m_history.back() != m_currentPath) {
            m_history.push_back(m_currentPath);
            m_historyIndex = static_cast<int>(m_history.size()) - 1;
        }
    }

    m_filterText.clear();
    m_fileEngine.CancelAsyncSearch();
    m_isSearchActive = false;
    m_searchProgress = {};
    m_editingSearchFieldCmd = 0;
    if (m_searchEdit && IsWindowVisible(m_searchEdit)) {
        SetSearchEditText(L"");
        ShowWindow(m_searchEdit, SW_HIDE);
    }

    m_imageCache.BumpViewportGeneration();
    m_allItems = m_fileEngine.EnumerateDirectory(m_currentPath, m_showHidden, m_showExtensions, m_lang);
    ApplyFilterAndSort();
    RebuildBreadcrumbs();
    SyncGitRepo();

    bool restoredScroll = false;
    auto stateIt = m_folderViewStates.find(m_currentNormKey);
    if (stateIt != m_folderViewStates.end()) {
        m_scrollY = stateIt->second.scrollY;
        m_filmstripScrollX = stateIt->second.filmstripScrollX;
        ClampScrollOffset();
        restoredScroll = true;
        if (effectiveSelectName.empty() && !stateIt->second.focusedPath.empty()) {
            effectiveSelectName = stateIt->second.focusedPath;
        }
    } else {
        m_scrollY = 0.0f;
        m_filmstripScrollX = 0.0f;
    }
    ResetViewerZoom();

    std::wstring folderTitle = FormatNavFolderTitle(m_currentPath, m_lang);
    SetWindowTextW(m_hwnd, folderTitle.c_str());

    m_focusedIndex = -1;
    m_anchorIndex = -1;
    if (!effectiveSelectName.empty()) {
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            if (_wcsicmp(m_items[i].name.c_str(), effectiveSelectName.c_str()) == 0 ||
                _wcsicmp(m_items[i].fullPath.c_str(), effectiveSelectName.c_str()) == 0) {
                SelectSingle(i, true);
                if (restoredScroll) {
                    D2D1_RECT_F contentRect = GetContentItemsRect();
                    D2D1_RECT_F itemRect = GetItemRect(i, contentRect);
                    if (itemRect.top < contentRect.top || itemRect.bottom > contentRect.bottom) {
                        EnsureItemVisible(i);
                    }
                } else {
                    EnsureItemVisible(i);
                }
                break;
            }
        }
    } else if (m_viewMode == ViewMode::FullViewer && !m_items.empty()) {
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            if (m_items[i].isImage || m_items[i].isVideo || m_items[i].isAudio) {
                SelectSingle(i, true);
                break;
            }
        }
        if (m_focusedIndex < 0) SelectSingle(0, true);
    }

    if (m_viewMode == ViewMode::Hardware) {
        m_viewMode = m_lastNonViewerMode;
        if (m_activeRibbonTab == RibbonTab::Hardware || m_activeRibbonTab == RibbonTab::Programs ||
            m_activeRibbonTab == RibbonTab::Monitoring || m_activeRibbonTab == RibbonTab::Lan ||
            m_activeRibbonTab == RibbonTab::Log || m_activeRibbonTab == RibbonTab::Clipboard) {
            m_activeRibbonTab = RibbonTab::Home;
        }
    }

    if ((m_viewMode == ViewMode::Proportions || m_viewMode == ViewMode::PieChart) && m_currentPath != L"THIS_PC") {
        m_fileEngine.RequestFolderSizes(m_items, false);
        EnsureWorkAnimTimerState();
    }

    SyncMediaPlayerToSelection();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::NavigateBack() {
    if (m_historyIndex > 0) {
        m_historyIndex--;
        NavigateTo(m_history[m_historyIndex], false);
    }
}

void ExplorerApp::NavigateForward() {
    if (m_historyIndex + 1 < static_cast<int>(m_history.size())) {
        m_historyIndex++;
        NavigateTo(m_history[m_historyIndex], false);
    }
}

void ExplorerApp::NavigateUp() {
    if (m_currentPath.empty() || m_currentPath == L"THIS_PC") return;
    if (m_currentPath == L"RECYCLE_BIN") {
        NavigateTo(L"THIS_PC", true);
        return;
    }
    if (FtpClient::IsFtpPath(m_currentPath)) {
        std::wstring childName = FtpClient::GetFtpLeafName(m_currentPath);
        std::wstring parentUrl = FtpClient::GetParentFtpUrl(m_currentPath);
        if (!parentUrl.empty()) {
            NavigateTo(parentUrl, true, childName);
        }
        return;
    }
    if (RepoBrowser::IsRepoUrl(m_currentPath)) {
        const std::wstring parentUrl = RepoBrowser::ParentUrl(m_currentPath);
        if (!parentUrl.empty()) NavigateTo(parentUrl, true, RepoBrowser::LeafName(m_currentPath));
        return;
    }
    if ((m_currentPath.size() <= 3 && m_currentPath[1] == L':') || m_currentPath == L"/") {
        NavigateTo(L"THIS_PC", true, m_currentPath);
        return;
    }
    if (NetShares::IsServerRoot(m_currentPath)) {           // \\server (its shares): This PC is above it
        NavigateTo(L"THIS_PC", true);
        return;
    }
    std::wstring childName = PathUtils::GetFileName(m_currentPath);
    std::wstring parent = PathUtils::GetParentPath(m_currentPath);
    if (!parent.empty()) {
        NavigateTo(parent, true, childName);
    }
}

bool ExplorerApp::RefuseReadOnlyFolder(const std::wstring& path) {
    const bool pl = (m_lang == Lang::PL);
    if (NetShares::IsServerRoot(path)) {
        m_statusToast = pl ? L"\x26A0 To lista udziałów serwera: otwórz udział, żeby w nim tworzyć, wklejać lub usuwać"
                           : L"\x26A0 This is the server's list of shares: open a share to create, paste or delete in it";
    } else if (RepoBrowser::IsRepoUrl(path)) {
        m_statusToast = pl ? L"\x26A0 Repozytoria są tylko do odczytu (skopiuj pliki do zwykłego folderu)"
                           : L"\x26A0 Repositories are read-only (copy the files into a standard folder)";
    } else {
        return false;
    }
    m_statusToastExpireTick = GetTickCount64() + 3800;
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return true;
}

void ExplorerApp::RefreshFromUser() {
    if (m_viewMode == ViewMode::Hardware) {
        if (IsProgramsView()) {
            ExecuteRibbonCommand(CMD_PROG_REFRESH);
        } else if (IsMonitoringView()) {
            ExecuteRibbonCommand(CMD_MON_REFRESH);
        } else if (IsLanView()) {
            m_lan.PingAllHostsOnce();
            m_statusToast = m_lang == Lang::PL ? L"\x2713 Odświeżono ping dla wszystkich wykrytych hostów"
                                               : L"\x2713 Refreshed ping for all discovered hosts";
            m_statusToastExpireTick = GetTickCount64() + 2600;
            EnsureWorkAnimTimerState();
        } else if (!IsLogView() && !IsBackupsView() && !IsTransfersView() && !IsClipboardView()) {
            ExecuteRibbonCommand(CMD_HW_REFRESH);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (DriveListSignature() != m_driveListSignature) OnDrivesChanged();    // also the drive list, when it is out of date
    if (RepoBrowser::IsRepoUrl(m_currentPath)) RepoBrowser::Invalidate(m_currentPath);
    if (NetShares::IsNetworkPath(m_currentPath)) NetShares::Invalidate(m_currentPath);   // the server is asked again
    PruneVanishedTreeFolders({});       // folders deleted behind the tree's back leave it
    RefreshCurrentFolder();
    if (PreviewPaneVisible()) m_contentPane.ReloadShownFolder();
}

void ExplorerApp::RefreshCurrentFolder(const std::wstring& preserveSelectedPath) {
    if (FtpClient::IsFtpPath(m_currentPath)) {
        FtpClient::InvalidateListingCache();
    }
    // A repository's root becomes known with its first listing: the breadcrumbs name it from then on
    if (RepoBrowser::IsRepoUrl(m_currentPath)) RebuildBreadcrumbs();
    // What was selected, and the focused item, come back as they were. (The focused item alone used to be selected
    // after every refresh - also one the user had just taken out of the selection, whose preview then came back -
    // and the rest of a multi-selection was dropped.) A caller's preserveSelectedPath is selected alone, as before.
    const std::wstring selPath = preserveSelectedPath;
    std::unordered_set<std::wstring> keepSelected;
    std::wstring focusPath;
    if (selPath.empty()) {
        for (const FileEntry& e : m_items) {
            if (e.isSelected) keepSelected.insert(e.normKey.empty() ? PathUtils::NormalizePathKey(e.fullPath) : e.normKey);
        }
        if (m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) focusPath = m_items[m_focusedIndex].fullPath;
    }
    float prevScroll = m_scrollY;
    m_allItems = m_fileEngine.EnumerateDirectory(m_currentPath, m_showHidden, m_showExtensions, m_lang);
    ApplyFilterAndSort();
    SyncGitRepo();
    m_scrollY = prevScroll;
    ClampScrollOffset();

    if (!selPath.empty()) {
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            if (_wcsicmp(m_items[i].fullPath.c_str(), selPath.c_str()) == 0) {
                SelectSingle(i, true);
                break;
            }
        }
    } else if (!focusPath.empty() || !keepSelected.empty()) {
        m_focusedIndex = -1;
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            FileEntry& e = m_items[i];
            e.isSelected = keepSelected.count(e.normKey.empty() ? PathUtils::NormalizePathKey(e.fullPath) : e.normKey) > 0;
            if (m_focusedIndex < 0 && !focusPath.empty() && _wcsicmp(e.fullPath.c_str(), focusPath.c_str()) == 0) m_focusedIndex = i;
        }
        m_anchorIndex = m_focusedIndex;
        SyncMediaPlayerToSelection();
    }
    if ((m_viewMode == ViewMode::Proportions || m_viewMode == ViewMode::PieChart) && m_currentPath != L"THIS_PC") {
        m_fileEngine.RequestFolderSizes(m_items, false);
        EnsureWorkAnimTimerState();
    }

    if (IsSplitViewActive() && !m_inSplitRefresh && !m_otherPane.currentPath.empty() && !m_otherPane.isSearchActive) {
        m_inSplitRefresh = true;
        SwapWithOtherPane();
        m_overrideMainRect = true;
        m_customMainRect = GetSplitPaneContentMainRect(1 - m_activePane);
        std::wstring otherSel;
        if (m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) {
            otherSel = m_items[m_focusedIndex].fullPath;
        }
        float otherPrevScroll = m_scrollY;
        m_allItems = m_fileEngine.EnumerateDirectory(m_currentPath, m_showHidden, m_showExtensions, m_lang);
        ApplyFilterAndSort();
        m_scrollY = otherPrevScroll;
        ClampScrollOffset();
        if (!otherSel.empty()) {
            for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
                if (_wcsicmp(m_items[i].fullPath.c_str(), otherSel.c_str()) == 0) {
                    SelectSingle(i, true);
                    break;
                }
            }
        }
        m_overrideMainRect = false;
        SwapWithOtherPane();
        m_inSplitRefresh = false;
    }

    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::RebuildBreadcrumbs() {
    m_breadcrumbs.clear();
    const Strings& s = GetStrings(m_lang);

    BreadcrumbSegment rootSeg;
    rootSeg.label = s.navThisPC;
    rootSeg.path = L"THIS_PC";
    m_breadcrumbs.push_back(rootSeg);

    if (m_currentPath.empty() || m_currentPath == L"THIS_PC") {
        return;
    }
    if (m_currentPath == L"RECYCLE_BIN") {
        BreadcrumbSegment binSeg;
        binSeg.label = s.navRecycleBin;
        binSeg.path = L"RECYCLE_BIN";
        m_breadcrumbs.push_back(binSeg);
        return;
    }

    if (FtpClient::IsFtpPath(m_currentPath)) {
        FtpUrlInfo parsed;
        if (FtpClient::ParseFtpUrl(m_currentPath, parsed)) {
            FtpUrlInfo hostRoot = parsed;
            hostRoot.remotePath = L"/";
            BreadcrumbSegment hostSeg;
            hostSeg.label = L"FTP: " + parsed.host + (parsed.port != 21 ? (L":" + std::to_wstring(parsed.port)) : L"");
            hostSeg.path = FtpClient::BuildFtpUrl(hostRoot);
            m_breadcrumbs.push_back(hostSeg);

            std::wstring rp = parsed.remotePath;
            size_t pos = 0;
            std::wstring accum = L"";
            while (pos < rp.size()) {
                while (pos < rp.size() && (rp[pos] == L'/' || rp[pos] == L'\\')) ++pos;
                if (pos >= rp.size()) break;
                size_t nextSlash = rp.find_first_of(L"/\\", pos);
                if (nextSlash == std::wstring::npos) nextSlash = rp.size();
                if (nextSlash > pos) {
                    std::wstring part = rp.substr(pos, nextSlash - pos);
                    accum += L"/" + part;
                    FtpUrlInfo segUrl = parsed;
                    segUrl.remotePath = accum;
                    BreadcrumbSegment seg;
                    seg.label = part;
                    seg.path = FtpClient::BuildFtpUrl(segUrl);
                    m_breadcrumbs.push_back(seg);
                }
                pos = nextSlash + 1;
            }
        }
        return;
    }

    if (RepoBrowser::IsRepoUrl(m_currentPath)) {
        // "SVN: host/repos/x" or "git: owner/repo", then each folder below the repository's top
        const std::wstring root = RepoBrowser::RootUrl(m_currentPath);
        BreadcrumbSegment repoSeg;
        repoSeg.label = RepoBrowser::RootLabel(m_currentPath);
        repoSeg.path = root;
        m_breadcrumbs.push_back(repoSeg);
        std::wstring cur = PathUtils::TrimTrailingSlashes(m_currentPath);
        if (cur.size() > root.size() + 1 && _wcsnicmp(cur.c_str(), root.c_str(), root.size()) == 0 && cur[root.size()] == L'/') {
            size_t pos = root.size() + 1;
            while (pos < cur.size()) {
                size_t slash = cur.find(L'/', pos);
                if (slash == std::wstring::npos) slash = cur.size();
                if (slash > pos) {
                    BreadcrumbSegment seg;
                    seg.path = cur.substr(0, slash);
                    seg.label = RepoBrowser::LeafName(seg.path);
                    m_breadcrumbs.push_back(seg);
                }
                pos = slash + 1;
            }
        }
        return;
    }

    if (NetShares::IsUncPath(m_currentPath)) {
        // "Sieć" (Network) in place of This PC, "\\server" (the list of its shares), then the share and each folder
        m_breadcrumbs.front().label = s.navNetwork;
        m_breadcrumbs.front().path = L"NETWORK";
        const std::wstring server = NetShares::ServerName(m_currentPath);
        BreadcrumbSegment serverSeg;
        serverSeg.label = L"\\\\" + server;
        serverSeg.path = L"\\\\" + server;
        m_breadcrumbs.push_back(serverSeg);
        const std::wstring cur = PathUtils::TrimTrailingSlashes(m_currentPath);
        size_t pos = 2 + server.size() + 1;
        while (pos < cur.size()) {
            size_t slash = cur.find_first_of(L"\\/", pos);
            if (slash == std::wstring::npos) slash = cur.size();
            if (slash > pos) {
                BreadcrumbSegment seg;
                seg.label = cur.substr(pos, slash - pos);
                seg.path = cur.substr(0, slash);
                m_breadcrumbs.push_back(seg);
            }
            pos = slash + 1;
        }
        return;
    }

    if (m_currentPath.size() >= 2 && m_currentPath[1] == L':') {
        std::wstring driveRoot = m_currentPath.substr(0, 2) + L"\\";
        wchar_t dlChar = static_cast<wchar_t>(towupper(m_currentPath[0]));
        static std::wstring s_cachedDriveLabels[26];
        static bool s_cachedDriveProbed[26] = {};
        std::wstring dl = m_currentPath.substr(0, 2);
        std::wstring driveLabel = dl;
        if (dlChar >= L'A' && dlChar <= L'Z') {
            int dIdx = dlChar - L'A';
            if (!s_cachedDriveProbed[dIdx]) {
                s_cachedDriveProbed[dIdx] = true;
                wchar_t volName[MAX_PATH] = {};
                if (GetDriveTypeW(driveRoot.c_str()) == DRIVE_REMOTE) {
                    // "Main (\\NAS191725) (Z:)", read locally: the volume of a network drive is never asked here
                    s_cachedDriveLabels[dIdx] = FileEngine::MappedNetworkDriveLabel(dlChar, m_lang);
                } else if (GetVolumeInformationW(driveRoot.c_str(), volName, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0) &&
                           volName[0]) {
                    s_cachedDriveLabels[dIdx] = std::wstring(volName) + L" (" + dl + L")";
                } else {
                    s_cachedDriveLabels[dIdx] = dl;
                }
            }
            driveLabel = s_cachedDriveLabels[dIdx];
        }
        BreadcrumbSegment driveSeg;
        driveSeg.label = driveLabel;
        driveSeg.path = driveRoot;
        m_breadcrumbs.push_back(driveSeg);

        size_t pos = 3;
        while (pos < m_currentPath.size()) {
            size_t nextSlash = m_currentPath.find_first_of(L"\\/", pos);
            if (nextSlash == std::wstring::npos) nextSlash = m_currentPath.size();
            if (nextSlash > pos) {
                BreadcrumbSegment seg;
                seg.label = m_currentPath.substr(pos, nextSlash - pos);
                seg.path = m_currentPath.substr(0, nextSlash);
                m_breadcrumbs.push_back(seg);
            }
            pos = nextSlash + 1;
        }
    } else if (!m_currentPath.empty() && m_currentPath[0] == L'/') {
        BreadcrumbSegment rootFsSeg;
        rootFsSeg.label = (m_lang == Lang::PL) ? L"System Linux (/)" : L"Linux Root (/)";
        rootFsSeg.path = L"/";
        m_breadcrumbs.push_back(rootFsSeg);

        size_t pos = 1;
        while (pos < m_currentPath.size()) {
            size_t nextSlash = m_currentPath.find_first_of(L"\\/", pos);
            if (nextSlash == std::wstring::npos) nextSlash = m_currentPath.size();
            if (nextSlash > pos) {
                BreadcrumbSegment seg;
                seg.label = m_currentPath.substr(pos, nextSlash - pos);
                seg.path = m_currentPath.substr(0, nextSlash);
                m_breadcrumbs.push_back(seg);
            }
            pos = nextSlash + 1;
        }
    }
}

static std::wstring ComputeItemGroupBucket(const FileEntry& item, GroupByMode mode, Lang lang, int& outBucketOrder) {
    const bool pl = (lang == Lang::PL);
    outBucketOrder = 0;
    if (mode == GroupByMode::None) return L"";

    if (mode == GroupByMode::NameInitial) {
        if (item.isDirectory || item.isDrive) {
            outBucketOrder = 0;
            return pl ? L"Foldery" : L"Folders";
        }
        wchar_t ch = item.name.empty() ? L'#' : static_cast<wchar_t>(towupper(item.name[0]));
        if (ch >= L'0' && ch <= L'9') { outBucketOrder = 1; return L"0\x2013" L"9"; }
        if (ch >= L'A' && ch <= L'E') { outBucketOrder = 2; return L"A\x2013" L"E"; }
        if (ch >= L'F' && ch <= L'J') { outBucketOrder = 3; return L"F\x2013" L"J"; }
        if (ch >= L'K' && ch <= L'O') { outBucketOrder = 4; return L"K\x2013" L"O"; }
        if (ch >= L'P' && ch <= L'T') { outBucketOrder = 5; return L"P\x2013" L"T"; }
        if (ch >= L'U' && ch <= L'Z') { outBucketOrder = 6; return L"U\x2013" L"Z"; }
        outBucketOrder = 7;
        return pl ? L"Inne (#)" : L"Other (#)";
    }

    if (mode == GroupByMode::DateBucket) {
        FILETIME nowFt = {};
        GetSystemTimeAsFileTime(&nowFt);
        ULARGE_INTEGER nowUl = {}, itemUl = {};
        nowUl.LowPart = nowFt.dwLowDateTime;
        nowUl.HighPart = nowFt.dwHighDateTime;
        itemUl.LowPart = item.writeTime.dwLowDateTime;
        itemUl.HighPart = item.writeTime.dwHighDateTime;
        constexpr uint64_t kDay100ns = 24ULL * 3600ULL * 10000000ULL;
        uint64_t age = (nowUl.QuadPart > itemUl.QuadPart) ? (nowUl.QuadPart - itemUl.QuadPart) : 0ULL;
        if (age < kDay100ns)        { outBucketOrder = 1; return pl ? L"Dziś" : L"Today"; }
        if (age < 2 * kDay100ns)    { outBucketOrder = 2; return pl ? L"Wczoraj" : L"Yesterday"; }
        if (age < 7 * kDay100ns)    { outBucketOrder = 3; return pl ? L"W tym tygodniu" : L"Earlier this week"; }
        if (age < 30 * kDay100ns)   { outBucketOrder = 4; return pl ? L"W tym miesiącu" : L"Earlier this month"; }
        if (age < 365 * kDay100ns)  { outBucketOrder = 5; return pl ? L"W tym roku" : L"Earlier this year"; }
        outBucketOrder = 6;
        return pl ? L"Starsze" : L"A long time ago";
    }

    if (mode == GroupByMode::FileType) {
        outBucketOrder = item.isDirectory ? 0 : 1;
        return item.typeName.empty() ? (pl ? L"Plik" : L"File") : item.typeName;
    }

    if (mode == GroupByMode::SizeTier) {
        if (item.isDirectory && item.size == 0) {
            outBucketOrder = 0;
            return pl ? L"Foldery" : L"Folders";
        }
        uint64_t sz = item.size;
        if (sz == 0)                       { outBucketOrder = 1; return pl ? L"Puste (0 B)" : L"Empty (0 B)"; }
        if (sz < 100ULL * 1024)            { outBucketOrder = 2; return pl ? L"Bardzo małe (< 100 KB)" : L"Tiny (< 100 KB)"; }
        if (sz < 1024ULL * 1024)           { outBucketOrder = 3; return pl ? L"Małe (100 KB – 1 MB)" : L"Small (100 KB – 1 MB)"; }
        if (sz < 100ULL * 1024 * 1024)     { outBucketOrder = 4; return pl ? L"Średnie (1 – 100 MB)" : L"Medium (1 – 100 MB)"; }
        if (sz < 1024ULL * 1024 * 1024)    { outBucketOrder = 5; return pl ? L"Duże (100 MB – 1 GB)" : L"Large (100 MB – 1 GB)"; }
        outBucketOrder = 6;
        return pl ? L"Ogromne (> 1 GB)" : L"Huge (> 1 GB)";
    }
    return L"";
}

void ExplorerApp::ApplyFilterAndSort() {
    auto applyGroupingSort = [&]() {
        if (m_groupBy == GroupByMode::None || m_items.size() <= 1) return;
        std::stable_sort(m_items.begin(), m_items.end(), [&](const FileEntry& a, const FileEntry& b) {
            int ordA = 0, ordB = 0;
            std::wstring lblA = ComputeItemGroupBucket(a, m_groupBy, m_lang, ordA);
            std::wstring lblB = ComputeItemGroupBucket(b, m_groupBy, m_lang, ordB);
            if (ordA != ordB) return ordA < ordB;
            return _wcsicmp(lblA.c_str(), lblB.c_str()) < 0;
        });
    };

    if (m_isSearchActive) {
        FileEngine::SortEntries(m_items, m_sortCol, m_sortAsc);
        applyGroupingSort();
        ClampScrollOffset();
        return;
    }

    m_items.clear();
    m_items.reserve(m_allItems.size());

    if (m_filterText.empty()) {
        m_items = m_allItems;
    } else {
        std::wstring needle = PathUtils::ToLower(m_filterText);
        for (const auto& item : m_allItems) {
            std::wstring hay = PathUtils::ToLower(item.name);
            if (hay.find(needle) != std::wstring::npos ||
                (!item.originalPath.empty() && PathUtils::ToLower(item.originalPath).find(needle) != std::wstring::npos)) {
                m_items.push_back(item);
            }
        }
    }

    FileEngine::SortEntries(m_items, m_sortCol, m_sortAsc);
    applyGroupingSort();
    ClampScrollOffset();
}

D2D1_RECT_F ExplorerApp::GetFullWorkspaceRect() const {
    const D2D1_SIZE_F clientDip = ClientSizeDip();
    float w = clientDip.width;
    float h = clientDip.height;

    if (m_isFullScreen) {
        return D2D1::RectF(0.0f, 0.0f, w, h);
    }

    float topY = kRibbonTabsHeight + (m_ribbonCollapsed ? 0.0f : kRibbonBodyHeight) + kNavBarHeight;
    float bottomY = std::max(topY, h - kStatusBarHeight);
    float leftX = m_showNavPane ? m_treePaneWidth : 0.0f;
    float rightX = PreviewPaneVisible() ? std::max(leftX + 100.0f, w - m_previewPaneWidth) : w;
    if (GitDockVisible()) rightX = std::max(leftX + 100.0f, rightX - m_gitDockWidth);

    return D2D1::RectF(leftX, topY, rightX, bottomY);
}

D2D1_RECT_F ExplorerApp::GetSplitPaneOuterRect(int paneIdx) const {
    D2D1_RECT_F full = GetFullWorkspaceRect();
    if (!IsSplitViewActive()) return full;
    float totalW = std::max(100.0f, full.right - full.left);
    float splitX = full.left + std::round(totalW * std::clamp(m_splitRatio, 0.20f, 0.80f));
    if (paneIdx == 0) {
        return D2D1::RectF(full.left, full.top, std::max(full.left + 60.0f, splitX - 3.0f), full.bottom);
    } else {
        return D2D1::RectF(std::min(full.right - 60.0f, splitX + 3.0f), full.top, full.right, full.bottom);
    }
}

D2D1_RECT_F ExplorerApp::GetSplitPaneContentMainRect(int paneIdx) const {
    return GetSplitPaneOuterRect(paneIdx);
}

D2D1_RECT_F ExplorerApp::GetMainViewRect() const {
    if (m_overrideMainRect) {
        return m_customMainRect;
    }
    if (IsSplitViewActive()) {
        return GetSplitPaneContentMainRect(m_activePane);
    }
    return GetFullWorkspaceRect();
}

void ExplorerApp::SwapStateWith(ExplorerPaneState& state) {
    std::swap(m_currentPath, state.currentPath);
    std::swap(m_currentNormKey, state.currentNormKey);
    std::swap(m_history, state.history);
    std::swap(m_historyIndex, state.historyIndex);
    std::swap(m_filterText, state.filterText);
    std::swap(m_isSearchActive, state.isSearchActive);
    std::swap(m_allItems, state.allItems);
    std::swap(m_items, state.items);
    std::swap(m_breadcrumbs, state.breadcrumbs);
    std::swap(m_sortCol, state.sortCol);
    std::swap(m_sortAsc, state.sortAsc);
    std::swap(m_groupBy, state.groupBy);
    std::swap(m_scrollY, state.scrollY);
    std::swap(m_filmstripScrollX, state.filmstripScrollX);
    std::swap(m_focusedIndex, state.focusedIndex);
    std::swap(m_anchorIndex, state.anchorIndex);
    std::swap(m_hoverIndex, state.hoverIndex);
    std::swap(m_hoverRowActionKind, state.hoverRowActionKind);
    std::swap(m_ScrollbarThumbRect, state.scrollbarThumbRect);
    std::swap(m_folderViewStates, state.folderViewStates);
    std::swap(m_treemapHits, state.treemapHits);
    std::swap(m_hoverTreemapHitIndex, state.hoverTreemapHitIndex);
    std::swap(m_pieHits, state.pieHits);
    std::swap(m_hoverPieHitIndex, state.hoverPieHitIndex);
    std::swap(m_pieCenterPt, state.pieCenterPt);
    std::swap(m_pieCenterRadius, state.pieCenterRadius);
}

void ExplorerApp::SwapWithOtherPane() {
    SwapStateWith(m_otherPane);
}

void ExplorerApp::CreateNewTab(const std::wstring& initialPath, bool switchToNew) {
    CancelInlineEdits(false);
    if (m_splitView) {
        m_splitView = false;
        m_activePane = 0;
    }
    if (m_tabs.empty()) {
        m_tabs.resize(1);
        m_activeTab = 0;
    }
    std::wstring targetPath = initialPath.empty() ? (m_currentPath.empty() ? L"THIS_PC" : m_currentPath) : initialPath;
    int newIdx = static_cast<int>(m_tabs.size());
    m_tabs.emplace_back();

    if (switchToNew) {
        SwapStateWith(m_tabs[m_activeTab]);
        m_activeTab = newIdx;
        NavigateTo(targetPath, true);
    } else {
        int prevTab = m_activeTab;
        SwapStateWith(m_tabs[prevTab]);
        m_activeTab = newIdx;
        NavigateTo(targetPath, true);
        SwapStateWith(m_tabs[newIdx]);
        m_activeTab = prevTab;
        SwapStateWith(m_tabs[prevTab]);
    }
    const bool pl = (m_lang == Lang::PL);
    m_statusToast = (pl ? L"\x2795 Otwarto nową kartę: " : L"\x2795 Opened new tab: ") +
                    FormatNavFolderTitle(targetPath, m_lang);
    m_statusToastExpireTick = GetTickCount64() + 2600;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::SwitchToTab(int tabIndex) {
    if (tabIndex < 0 || tabIndex >= static_cast<int>(m_tabs.size()) || tabIndex == m_activeTab) return;
    CancelInlineEdits(false);
    SwapStateWith(m_tabs[m_activeTab]);
    m_activeTab = tabIndex;
    SwapStateWith(m_tabs[m_activeTab]);
    m_fileEngine.WatchDirectory(m_currentPath);
    RebuildBreadcrumbs();
    SyncGitRepo();
    SyncMediaPlayerToSelection();
    ClampScrollOffset();
    std::wstring folderTitle = FormatNavFolderTitle(m_currentPath, m_lang);
    SetWindowTextW(m_hwnd, folderTitle.c_str());
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::CloseTab(int tabIndex) {
    if (m_tabs.size() <= 1 || tabIndex < 0 || tabIndex >= static_cast<int>(m_tabs.size())) return;
    CancelInlineEdits(false);
    if (tabIndex == m_activeTab) {
        int nextIdx = (tabIndex + 1 < static_cast<int>(m_tabs.size())) ? (tabIndex + 1) : (tabIndex - 1);
        SwitchToTab(nextIdx);
    }
    m_tabs.erase(m_tabs.begin() + tabIndex);
    if (tabIndex < m_activeTab) {
        --m_activeTab;
    }
    if (m_tabs.size() == 1) {
        m_tabs.clear();
        m_activeTab = 0;
    }
    ClampScrollOffset();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

std::wstring ExplorerApp::ResolveDropTargetFolder(float x, float y, std::wstring* outTargetLabel) const {
    if (outTargetLabel) outTargetLabel->clear();

    // 1. Check Multi-Tab Bar
    if (IsTabBarVisible()) {
        for (const auto& th : m_tabHits) {
            if (!th.isNewTabBtn && th.tabIndex >= 0 && th.tabIndex < static_cast<int>(m_tabs.size()) &&
                PathUtils::PtInRectF(x, y, th.tabRect)) {
                std::wstring tabPath = (th.tabIndex == m_activeTab) ? m_currentPath : m_tabs[th.tabIndex].currentPath;
                if (!tabPath.empty() && tabPath != L"THIS_PC") {
                    if (outTargetLabel) *outTargetLabel = FormatNavFolderTitle(tabPath, m_lang);
                    return tabPath;
                }
            }
        }
    }

    // 2. Check Breadcrumb segments (both panes when Split View is active)
    // (not This PC, Network or a server's list of shares: nothing can be copied there)
    auto dropTargetCrumb = [](const BreadcrumbSegment& bc) {
        return !bc.path.empty() && bc.path != L"THIS_PC" && bc.path != L"NETWORK" && !NetShares::IsServerRoot(bc.path);
    };
    for (const auto& bc : m_breadcrumbs) {
        if (PathUtils::PtInRectF(x, y, bc.hitRect) && dropTargetCrumb(bc)) {
            if (outTargetLabel) *outTargetLabel = bc.label;
            return bc.path;
        }
    }
    if (IsSplitViewActive()) {
        for (const auto& bc : m_otherPane.breadcrumbs) {
            if (PathUtils::PtInRectF(x, y, bc.hitRect) && dropTargetCrumb(bc)) {
                if (outTargetLabel) *outTargetLabel = bc.label;
                return bc.path;
            }
        }
    }

    // 3. Check Left Navigation Tree
    D2D1_RECT_F fullRect = GetFullWorkspaceRect();
    if (!m_isFullScreen && m_showNavPane && x < m_treePaneWidth && y >= fullRect.top && y <= fullRect.bottom) {
        for (const auto& node : m_treeNodes) {
            if (PathUtils::PtInRectF(x, y, node.hitRect) && !node.path.empty() &&
                node.path != L"THIS_PC" && node.normKey != L"__HEADER_FTP__") {
                if (outTargetLabel) *outTargetLabel = node.label;
                return node.path;
            }
        }
    }

    // 4. Check inactive Split Pane
    if (IsSplitViewActive()) {
        int otherIdx = 1 - m_activePane;
        D2D1_RECT_F otherOuter = GetSplitPaneOuterRect(otherIdx);
        if (PathUtils::PtInRectF(x, y, otherOuter)) {
            if (m_otherPane.currentPath != L"RECYCLE_BIN" &&
                m_otherPane.hoverIndex >= 0 && m_otherPane.hoverIndex < static_cast<int>(m_otherPane.items.size())) {
                const auto& oItem = m_otherPane.items[m_otherPane.hoverIndex];
                if (oItem.isDirectory && !oItem.isDrive) {
                    if (outTargetLabel) *outTargetLabel = oItem.displayName;
                    return oItem.fullPath;
                }
            }
            if (!m_otherPane.currentPath.empty() && m_otherPane.currentPath != L"THIS_PC") {
                if (outTargetLabel) *outTargetLabel = FormatNavFolderTitle(m_otherPane.currentPath, m_lang);
                return m_otherPane.currentPath;
            }
        }
    }

    // 5. Check folder item in active content view
    if (m_currentPath != L"RECYCLE_BIN") {
        D2D1_RECT_F contentRect = GetContentItemsRect();
        bool onItem = false;
        int hitIdx = HitTestItem(x, y, contentRect, &onItem);
        if (hitIdx >= 0 && hitIdx < static_cast<int>(m_items.size()) && onItem) {
            const auto& item = m_items[hitIdx];
            if (item.isDirectory && !item.isDrive) {
                if (outTargetLabel) *outTargetLabel = item.displayName;
                return item.fullPath;
            }
        }
    }

    return L"";
}

void ExplorerApp::StartManagedTransfer(
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& targetDir,
    bool isMove,
    bool forceVerifyXxHash)
{
    if (srcPaths.empty() || targetDir.empty() || IsVirtualFolder(targetDir)) return;
    const bool pl = (m_lang == Lang::PL);

    if (ArchiveExplorer::IsVirtualArchivePath(targetDir)) {
        m_statusToast = pl ? L"\x26A0 Archiwa są tylko do odczytu (wypakuj pliki do zwykłego folderu)"
                           : L"\x26A0 Archives are read-only (extract files into a standard folder)";
        m_statusToastExpireTick = GetTickCount64() + 3800;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (RefuseReadOnlyFolder(targetDir)) return;

    // Resolve any source items originating inside a virtual archive by extracting to temp staging, and repository
    // files by their temp copy (a repository folder cannot be copied out: that is said, not skipped silently)
    std::vector<std::wstring> effectiveSrc;
    effectiveSrc.reserve(srcPaths.size());
    bool effectiveIsMove = isMove;
    size_t repoFailed = 0;
    std::wstring repoError;
    for (const auto& sp : srcPaths) {
        std::wstring arcFile, innerEntry;
        if (ArchiveExplorer::SplitVirtualArchivePath(sp, arcFile, innerEntry) && !innerEntry.empty()) {
            std::wstring tempFile;
            if (ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerEntry, tempFile) && !tempFile.empty()) {
                effectiveSrc.push_back(std::move(tempFile));
                effectiveIsMove = false;
            }
        } else if (RepoBrowser::IsRepoUrl(sp)) {
            effectiveIsMove = false;                    // nothing is ever removed from a repository
            std::wstring tempFile, err;
            const auto item = std::find_if(m_items.begin(), m_items.end(), [&](const FileEntry& e) { return e.fullPath == sp; });
            if (item != m_items.end() && item->isDirectory) {
                ++repoFailed;
                repoError = pl ? L"foldery nie są kopiowane z repozytorium" : L"folders are not copied out of a repository";
            } else if (RepoBrowser::FetchFileToTemp(sp, tempFile, &err) && !tempFile.empty()) {
                effectiveSrc.push_back(std::move(tempFile));
            } else {
                ++repoFailed;
                repoError = err;
            }
        } else {
            effectiveSrc.push_back(sp);
        }
    }
    if (repoFailed > 0) {
        m_statusToast = (pl ? L"\x26A0 Nie skopiowano z repozytorium: " : L"\x26A0 Not copied out of the repository: ") +
                        std::to_wstring(repoFailed) + L" (" + repoError + L")";
        m_statusToastExpireTick = GetTickCount64() + 5000;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    if (effectiveSrc.empty()) return;

    TransferConfig overrideCfg;
    const TransferConfig* cfgPtr = nullptr;
    if (forceVerifyXxHash) {
        overrideCfg = m_transfers.GetConfig();
        overrideCfg.verifyMode = TransferVerifyMode::XxHash64;
        cfgPtr = &overrideCfg;
    }

    int jobId = m_transfers.EnqueueTransfer(effectiveSrc, targetDir, effectiveIsMove ? TransferOp::Move : TransferOp::Copy, cfgPtr);
    if (jobId > 0) {
        m_xferSelectedJobId = jobId;
        std::wstring dstLeaf = FtpClient::IsFtpPath(targetDir)
            ? FtpClient::GetFtpLeafName(targetDir)
            : PathUtils::GetFileName(targetDir);
        if (dstLeaf.empty()) dstLeaf = targetDir;
        m_statusToast = (effectiveIsMove ? (pl ? L"\x23F3 Przenoszenie (" : L"\x23F3 Moving (")
                                         : (pl ? L"\x23F3 Kopiowanie (" : L"\x23F3 Copying (")) +
                        std::to_wstring(effectiveSrc.size()) + (pl ? L" el.)  \x2192  " : L" item(s))  \x2192  ") + dstLeaf +
                        (forceVerifyXxHash ? L"  [XXH64]" : L"");
        m_statusToastExpireTick = GetTickCount64() + 3000;
        AppLog::Info(L"Transfer", std::wstring(effectiveIsMove ? L"Queued Move #" : L"Queued Copy #") +
                     std::to_wstring(jobId) + L" (" + std::to_wstring(effectiveSrc.size()) + L" item(s)) -> " + targetDir);
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool ExplorerApp::StartShellDragOut(const std::vector<std::wstring>& paths, bool rightButton) {
    std::vector<std::wstring> local;
    for (const auto& p : paths) {
        if (!p.empty() && !FtpClient::IsFtpPath(p) && !RepoBrowser::IsRepoUrl(p) && !IsVirtualFolder(p)) local.push_back(p);
    }
    if (local.empty()) return false;

    IDataObject* data = FileEngine::CreateShellDataObject(local);
    if (!data) {
        AppLog::Warn(L"Drag", L"Could not hand the dragged items to Windows: " + DescribePaths(local));
        return false;
    }
    AppLog::Info(L"Drag", L"Dragging out of the window: " + DescribePaths(local));
    DragOutDropSource* source = new DragOutDropSource(rightButton);
    DWORD effect = DROPEFFECT_NONE;
    // Runs its own message loop until the drop or Escape; the target decides between copy, move and shortcut.
    // A target that moves files on disk (Windows Explorer) does the move itself.
    const HRESULT hr = SHDoDragDrop(m_hwnd, data, source, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    source->Release();

    if (hr == DRAGDROP_S_DROP) {
        // After an "optimized move" (Windows Explorer moving the files itself) the target reports DROPEFFECT_NONE, so
        // that the source does not delete anything; what really happened is in the data object
        auto performed = [data](const wchar_t* formatName) -> DWORD {
            FORMATETC fmt = { static_cast<CLIPFORMAT>(RegisterClipboardFormatW(formatName)), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
            STGMEDIUM med = {};
            DWORD value = DROPEFFECT_NONE;
            if (SUCCEEDED(data->GetData(&fmt, &med))) {
                if (const DWORD* p = static_cast<const DWORD*>(GlobalLock(med.hGlobal))) {
                    value = *p;
                    GlobalUnlock(med.hGlobal);
                }
                ReleaseStgMedium(&med);
            }
            return value;
        };
        DWORD done = effect;
        if (done == DROPEFFECT_NONE) done = performed(L"Logical Performed DropEffect");   // CFSTR_LOGICALPERFORMEDDROPEFFECT
        if (done == DROPEFFECT_NONE) done = performed(L"Performed DropEffect");           // CFSTR_PERFORMEDDROPEFFECT
        const wchar_t* what = (done & DROPEFFECT_MOVE) ? L"moved" : (done & DROPEFFECT_LINK) ? L"linked"
                            : (done & DROPEFFECT_COPY) ? L"copied" : L"declined by the target";
        // Dropped back on this window: WM_DROPFILES does the copy or move here (ExecuteDropFiles)
        POINT cursor = {};
        GetCursorPos(&cursor);
        const HWND under = WindowFromPoint(cursor);
        const bool onThisWindow = under && GetAncestor(under, GA_ROOT) == m_hwnd;
        AppLog::Info(L"Drag", std::wstring(onThisWindow ? L"Dropped back on this window (" : L"Dropped on another program (") + what + L")");
        if ((done & DROPEFFECT_MOVE) && !onThisWindow) RefreshCurrentFolder();
    } else if (FAILED(hr)) {
        wchar_t hex[16] = {};
        swprintf_s(hex, L"0x%08lX", static_cast<unsigned long>(hr));
        AppLog::Warn(L"Drag", std::wstring(L"Windows drag and drop failed: ") + hex);
    }
    data->Release();
    return true;
}

void ExplorerApp::EndItemDrag() {
    const bool wasDragging = m_isDraggingItems;
    m_isDraggingItems = false;          // first: letting go of the mouse below sends WM_CAPTURECHANGED
    m_dragWithRightButton = false;
    m_dragPaths.clear();
    m_dragTargetDir.clear();
    m_dragTargetLabel.clear();
    if (wasDragging && GetCapture() == m_hwnd) ReleaseCapture();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::HandOffItemDrag() {
    // Only with the button really held down: Windows' drag would otherwise drop at once, on whatever window is under
    // the pointer (the button let go a moment ago, or mouse messages that did not come from the mouse)
    if (!DragButtonHeld()) {
        EndItemDrag();
        return;
    }
    const std::vector<std::wstring> paths = m_dragPaths;
    const bool rightButton = m_dragWithRightButton;
    EndItemDrag();
    StartShellDragOut(paths, rightButton);
}

bool ExplorerApp::DragButtonHeld() const {
#ifdef SM_SWAPBUTTON
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
#else
    const bool swapped = false;
#endif
    // GetAsyncKeyState reads the physical buttons: with the buttons swapped (a left-handed mouse) the left one is the
    // physical right button
    const bool physicalRight = (m_dragWithRightButton != swapped);
    return (GetAsyncKeyState(physicalRight ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0;
}

// Win+D showing the desktop, Alt+Tab or another window coming to the front take the mouse from this window. With the
// button still held the drag goes on as a Windows drag and drop, so the items can still be dropped on the desktop or
// in another program (GitHub issue #4: the drag used to just stop). The hand-off is posted: it runs a message loop of
// its own, which must not start inside the message that reported the loss.
void ExplorerApp::InterruptItemDrag() {
    if (!m_isDraggingItems) return;
    if (DragButtonHeld()) PostMessageW(m_hwnd, WM_APP_DRAG_HANDOFF, 0, 0);
    else EndItemDrag();
}

void ExplorerApp::ShowDropMenu(const std::vector<std::wstring>& paths, const std::wstring& targetDir, POINT screenPt) {
    if (paths.empty() || targetDir.empty() || targetDir == L"THIS_PC") return;
    const bool pl = (m_lang == Lang::PL);
    const bool toBin = (targetDir == L"RECYCLE_BIN");
    auto isLocal = [](const std::wstring& p) {
        return !p.empty() && !FtpClient::IsFtpPath(p) && !RepoBrowser::IsRepoUrl(p) && !IsVirtualFolder(p);
    };
    bool canLink = isLocal(targetDir) && std::all_of(paths.begin(), paths.end(), isLocal);
#ifdef E2_WIN32_HAL
    canLink = false;                    // the Linux build makes no shortcuts (.lnk files are a Windows thing)
#endif
    enum : UINT { kCopy = 1, kMove, kLink, kCancel };
    HMENU hMenu = CreatePopupMenu();
    if (!toBin) AppendMenuW(hMenu, MF_STRING, kCopy, pl ? L"Kopiuj tutaj" : L"Copy here");
    AppendMenuW(hMenu, MF_STRING, kMove, pl ? L"Przenieś tutaj" : L"Move here");
    if (canLink) AppendMenuW(hMenu, MF_STRING, kLink, pl ? L"Utwórz skróty tutaj" : L"Create shortcuts here");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, kCancel, pl ? L"Anuluj" : L"Cancel");
    // In bold what a drag with the left button would do: move on the same drive, copy elsewhere
    SetMenuDefaultItem(hMenu, (toBin || DropStaysOnDrive(paths[0], targetDir)) ? kMove : kCopy, FALSE);
    const UINT sel = static_cast<UINT>(TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                                      screenPt.x, screenPt.y, 0, m_hwnd, nullptr));
    DestroyMenu(hMenu);
    if (sel == kCopy || sel == kMove) {
        ExecuteDropFiles(paths, targetDir, sel == kCopy, sel == kMove);
    } else if (sel == kLink) {
        size_t made = 0;
        std::wstring lastLink;
        for (const auto& p : paths) {
            if (CreateShortcutIn(targetDir, p, &lastLink)) ++made;
        }
        if (made > 0 && PathUtils::NormalizePathKey(targetDir) == PathUtils::NormalizePathKey(m_currentPath)) {
            RefreshCurrentFolder(lastLink);
        }
        std::wstring leaf = PathUtils::GetFileName(targetDir);
        if (leaf.empty()) leaf = targetDir;
        m_statusToast = (made == paths.size())
            ? (pl ? L"Utworzono skróty: " : L"Shortcuts created: ") + std::to_wstring(made) + L"  \x2192  " + leaf
            : (pl ? L"\x26A0 Nie utworzono skrótów: " : L"\x26A0 Shortcuts not created: ") + std::to_wstring(paths.size() - made) +
              (pl ? L" z " : L" of ") + std::to_wstring(paths.size());
        m_statusToastExpireTick = GetTickCount64() + 3500;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool ExplorerApp::CreateShortcutIn(const std::wstring& folder, const std::wstring& target, std::wstring* outLink) {
    std::wstring name = PathUtils::GetFileName(target);
    if (name.empty()) {
        for (wchar_t c : target) {              // a drive: "D:\" gives "D - skrót.lnk"
            if (c != L':' && c != L'\\' && c != L'/') name += c;
        }
    }
    if (name.empty() || folder.empty() || IsVirtualFolder(folder)) return false;
    const std::wstring stem = PathUtils::EnsureTrailingSlash(folder) + name + (m_lang == Lang::PL ? L" - skrót" : L" - Shortcut");
    // A shortcut of that name may be there already (a second drop of the same file): "(2)", "(3)"... as in Windows
    // Explorer, instead of overwriting it
    for (int i = 1; i < 1000; ++i) {
        const std::wstring lnk = stem + (i > 1 ? L" (" + std::to_wstring(i) + L")" : std::wstring()) + L".lnk";
        if (GetFileAttributesW(lnk.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        if (!ShellMenuEmulator::CreateShortcutFile(target, lnk)) return false;
        if (outLink) *outLink = lnk;
        return true;
    }
    return false;
}

void ExplorerApp::ExecuteDropFiles(const std::vector<std::wstring>& srcPaths, const std::wstring& targetDir, bool forceCopy, bool forceMove) {
    if (srcPaths.empty() || targetDir.empty() || targetDir == L"THIS_PC") return;
    if (targetDir == L"RECYCLE_BIN") {
        // Dropping items onto Kosz sends them to the Recycle Bin just like Windows Explorer. These items: it used to
        // delete the selection, so files dropped from another program stayed and whatever was selected went to the
        // bin (in the Recycle Bin view: was offered for deleting for good).
        std::vector<std::wstring> toBin;
        std::wstring readOnly;
        for (const auto& p : srcPaths) {
            const bool shownInBin = m_currentPath == L"RECYCLE_BIN" &&
                std::any_of(m_items.begin(), m_items.end(), [&p](const FileEntry& e) { return e.fullPath == p; });
            if (shownInBin || IsInsideWindowsRecycleBin(p)) continue;      // already in the bin
            if (RepoBrowser::IsRepoUrl(p) || NetShares::IsServerRoot(p)) { readOnly = p; continue; }
            toBin.push_back(p);
        }
        if (!readOnly.empty()) RefuseReadOnlyFolder(readOnly);
        if (!toBin.empty()) DeletePaths(toBin, false);
        return;
    }
    std::wstring dstNorm = PathUtils::NormalizePathKey(targetDir);

    std::vector<std::wstring> validSrc;
    for (const auto& sp : srcPaths) {
        std::wstring spNorm = PathUtils::NormalizePathKey(sp);
        std::wstring parentPath = FtpClient::IsFtpPath(sp)
            ? FtpClient::GetParentFtpUrl(sp)
            : PathUtils::GetParentPath(sp);
        std::wstring parentNorm = PathUtils::NormalizePathKey(parentPath);
        if (spNorm == dstNorm || (parentNorm == dstNorm && !forceCopy)) continue;
        // Prevent dropping a folder into its own descendant
        if (dstNorm.size() > spNorm.size() && dstNorm.compare(0, spNorm.size(), spNorm) == 0 && dstNorm[spNorm.size()] == L'\\') {
            continue;
        }
        validSrc.push_back(sp);
    }
    if (validSrc.empty()) return;

    const bool doMove = forceMove ? true : (forceCopy ? false : DropStaysOnDrive(validSrc[0], targetDir));
    StartManagedTransfer(validSrc, targetDir, doMove, false);
}

void ExplorerApp::SetActivePane(int paneIdx) {
    paneIdx = (paneIdx == 0) ? 0 : 1;
    if (paneIdx == m_activePane) return;
    CancelInlineEdits(false);
    SwapWithOtherPane();
    m_activePane = paneIdx;
    m_fileEngine.WatchDirectory(m_currentPath);
    RebuildBreadcrumbs();
    SyncGitRepo();
    SyncMediaPlayerToSelection();
    std::wstring folderTitle = FormatNavFolderTitle(m_currentPath, m_lang);
    SetWindowTextW(m_hwnd, folderTitle.c_str());
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ToggleSplitView() {
    CancelInlineEdits(false);
    m_splitView = !m_splitView;
    if (m_splitView) {
        if (m_viewMode == ViewMode::Hardware || m_viewMode == ViewMode::FullViewer) {
            m_viewMode = m_lastNonViewerMode;
        }
        if (m_otherPane.currentPath.empty()) {
            std::wstring initPath = m_currentPath.empty() ? L"THIS_PC" : m_currentPath;
            int prevActive = m_activePane;
            SwapWithOtherPane();
            m_activePane = 1 - prevActive;
            NavigateTo(initPath, true);
            SwapWithOtherPane();
            m_activePane = prevActive;
            RebuildBreadcrumbs();
            SyncGitRepo();
        } else if (m_otherPane.breadcrumbs.empty()) {
            SwapWithOtherPane();
            RebuildBreadcrumbs();
            SwapWithOtherPane();
        }
    } else if (m_activePane != 0) {
        // When closing split view, keep whichever pane was active as the single main pane (index 0)
        m_activePane = 0;
    }
    ClampScrollOffset();
    SaveUiSettings();
    const bool pl = (m_lang == Lang::PL);
    m_statusToast = m_splitView
        ? (pl ? L"\x25EB Włączono podwójny widok (2 panele katalogów)  \x2022  Tab przełącza aktywny panel" : L"\x25EB Enabled Split View (2 directory panes)  \x2022  Tab switches active pane")
        : (pl ? L"\x25A1 Wyłączono podwójny widok (pojedynczy panel)" : L"\x25A1 Disabled Split View (single pane)");
    m_statusToastExpireTick = GetTickCount64() + 3200;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::CopyOrMoveToOtherPane(bool move) {
    const bool pl = (m_lang == Lang::PL);
    if (!IsSplitViewActive()) {
        ToggleSplitView();
        return;
    }
    if (m_currentPath == L"RECYCLE_BIN") {
        if (move && !m_otherPane.currentPath.empty() && !IsVirtualFolder(m_otherPane.currentPath)) {
            RestoreRecycleBinItems(false);
        } else {
            m_statusToast = pl ? L"\x26A0 Użyj [Przywróć], aby odzyskać elementy z Kosza"
                               : L"\x26A0 Use [Restore] to recover items from the Recycle Bin";
            m_statusToastExpireTick = GetTickCount64() + 3500;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    auto paths = GetSelectedPaths();
    if (paths.empty()) {
        m_statusToast = pl ? L"\x26A0 Zaznacz pliki lub foldery, aby skopiować / przenieść do drugiego panelu"
                           : L"\x26A0 Select files or folders to copy / move to the other pane";
        m_statusToastExpireTick = GetTickCount64() + 3500;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    const std::wstring dstDir = m_otherPane.currentPath;
    if (dstDir == L"RECYCLE_BIN") {
        if (move) {
            DeleteSelectedItems(false);
        } else {
            m_statusToast = pl ? L"\x26A0 Nie można kopiować do Kosza (użyj Przenieś lub Usuń)"
                               : L"\x26A0 Cannot copy into the Recycle Bin (use Move or Delete)";
            m_statusToastExpireTick = GetTickCount64() + 3500;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    if (dstDir.empty() || dstDir == L"THIS_PC") {
        m_statusToast = pl ? L"\x26A0 Otwórz folder docelowy w drugim panelu (nie można kopiować do „Ten komputer”)"
                           : L"\x26A0 Open a destination folder in the other pane (cannot copy into 'This PC')";
        m_statusToastExpireTick = GetTickCount64() + 3800;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (PathUtils::NormalizePathKey(m_currentPath) == PathUtils::NormalizePathKey(dstDir)) {
        m_statusToast = pl ? L"\x26A0 Oba panele wskazują ten sam folder: " + dstDir
                           : L"\x26A0 Both panes point to the same folder: " + dstDir;
        m_statusToastExpireTick = GetTickCount64() + 3500;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // Both local and FTP/FTPS dual-pane transfers run asynchronously via TransferManager
    StartManagedTransfer(paths, dstDir, move, false);
}

void ExplorerApp::BeginPaneAddressEdit(int paneIdx) {
    D2D1_RECT_F r = m_addressBarRect;
    if (IsSplitViewActive()) {
        SetActivePane(paneIdx);
        r = m_paneHeaderAddressRect[m_activePane];
        if (r.right <= r.left + 20.0f) r = m_addressBarRect;
    }
    PlaceChildDip(m_addressEdit, r.left, r.top, r.right - r.left, r.bottom - r.top);
    std::wstring addrText = (m_currentPath == L"THIS_PC")
        ? L""
        : ((m_currentPath == L"RECYCLE_BIN") ? std::wstring(GetStrings(m_lang).navRecycleBin) : m_currentPath);
    if (FtpClient::IsFtpPath(m_currentPath)) {
        FtpUrlInfo parsed;
        if (FtpClient::ParseFtpUrl(m_currentPath, parsed)) {
            addrText = FtpClient::BuildFtpUrl(parsed, false);
        }
    }
    SetWindowTextW(m_addressEdit, addrText.c_str());
    SetFocus(m_addressEdit);
    SendMessageW(m_addressEdit, EM_SETSEL, 0, -1);
}

D2D1_RECT_F ExplorerApp::GetGitDockRect() const {
    const D2D1_SIZE_F clientDip = ClientSizeDip();
    float w = clientDip.width;
    float h = clientDip.height;
    float topY = kRibbonTabsHeight + (m_ribbonCollapsed ? 0.0f : kRibbonBodyHeight) + kNavBarHeight;
    float bottomY = std::max(topY, h - kStatusBarHeight);
    float leftX = m_showNavPane ? m_treePaneWidth : 0.0f;
    float right = PreviewPaneVisible() ? std::max(leftX + 100.0f, w - m_previewPaneWidth) : w;
    float left = std::max(leftX + 100.0f, right - m_gitDockWidth);
    return D2D1::RectF(left, topY, right, bottomY);
}

D2D1_RECT_F ExplorerApp::GetPreviewPaneRect() const {
    const D2D1_SIZE_F clientDip = ClientSizeDip();
    float w = clientDip.width;
    float h = clientDip.height;
    float topY = kRibbonTabsHeight + (m_ribbonCollapsed ? 0.0f : kRibbonBodyHeight) + kNavBarHeight;
    float bottomY = std::max(topY, h - kStatusBarHeight);
    float leftX = m_showNavPane ? m_treePaneWidth : 0.0f;
    float left = std::max(leftX + 120.0f, w - m_previewPaneWidth);
    return D2D1::RectF(left, topY, w, bottomY);
}

int ExplorerApp::HitResizeHandle(float x, float y) const {
    if (m_isFullScreen) return 0;
    D2D1_RECT_F fullRect = GetFullWorkspaceRect();
    if (y < fullRect.top || y > fullRect.bottom) return 0;
    if (PreviewPaneVisible()) {
        float prevLeft = GetPreviewPaneRect().left;
        if (std::abs(x - prevLeft) <= 5.0f) return 5;
    }
    if (GitDockVisible()) {
        float dockLeft = GetGitDockRect().left;
        if (std::abs(x - dockLeft) <= 3.0f) return 2;
    }
    if (m_showNavPane && std::abs(x - m_treePaneWidth) <= 5.0f) return 1;
    if (IsSplitViewActive()) {
        float totalW = std::max(100.0f, fullRect.right - fullRect.left);
        float splitX = fullRect.left + std::round(totalW * std::clamp(m_splitRatio, 0.20f, 0.80f));
        if (std::abs(x - splitX) <= 5.0f) return 4;
    }
    D2D1_RECT_F checkRect = GetMainViewRect();
    bool checkSearch = m_isSearchActive;
    const std::wstring* checkPath = &m_currentPath;
    if (IsSplitViewActive()) {
        D2D1_RECT_F r0 = GetSplitPaneContentMainRect(0);
        D2D1_RECT_F r1 = GetSplitPaneContentMainRect(1);
        if (x >= r0.left && x <= r0.right) {
            checkRect = r0;
            checkSearch = (m_activePane == 0) ? m_isSearchActive : m_otherPane.isSearchActive;
            checkPath = (m_activePane == 0) ? &m_currentPath : &m_otherPane.currentPath;
        } else if (x >= r1.left && x <= r1.right) {
            checkRect = r1;
            checkSearch = (m_activePane == 1) ? m_isSearchActive : m_otherPane.isSearchActive;
            checkPath = (m_activePane == 1) ? &m_currentPath : &m_otherPane.currentPath;
        }
    }
    float hdrTop = checkRect.top + (IsTabBarVisible() ? 26.0f : 0.0f) + (checkSearch ? 28.0f : 0.0f);
    if (m_viewMode == ViewMode::Details && y >= hdrTop && y <= hdrTop + kDetailsHeaderHeight &&
        x >= checkRect.left && x <= checkRect.right) {
        float colW[5];
        GetDetailsColumnWidthsFor(checkRect, *checkPath, colW);
        float colX = checkRect.left + 6.0f;
        for (int c = 0; c < 5; ++c) {
            if (colW[c] <= 0.5f) continue;      // a column left out of a narrow list has no edge to drag
            colX += colW[c];
            if (std::abs(x - colX) <= 5.0f) return 3;
        }
    }
    return 0;
}

static std::wstring UiSettingsPath() {
    return PathUtils::GetParentPath(MonitorStore::DataDir()) + L"\\settings.ini";
}

namespace {
// "I:" for a path on a drive letter, empty for anything else
std::wstring DriveNameOf(const std::wstring& path) {
    const std::wstring p = PathUtils::StripExtendedWinPrefix(path);
    if (p.size() >= 2 && p[1] == L':' && std::iswalpha(p[0])) return std::wstring(1, static_cast<wchar_t>(std::towupper(p[0]))) + L":";
    return {};
}

// What kind of place has no Recycle Bin, for the "delete for good?" questions. They used to say "this drive (e.g.
// a network share)" for a USB stick as well (forum #53).
std::wstring NoRecycleBinLine(const std::wstring& path, TransferManager::NoRecycleBinReason reason, bool pl) {
    using R = TransferManager::NoRecycleBinReason;
    const std::wstring drive = DriveNameOf(path);
    const std::wstring disk = drive.empty() ? std::wstring(pl ? L"Ten dysk" : L"This drive") : ((pl ? L"Dysk " : L"Drive ") + drive);
    switch (reason) {
    case R::Network:
        return pl ? L"To dysk sieciowy: nie ma na nim Kosza." : L"This is a network drive: it has no Recycle Bin.";
    case R::Removable:
        return disk + (pl ? L" to pamięć wymienna (pendrive, karta pamięci): Windows nie prowadzi na niej Kosza."
                          : L" is removable storage (a USB stick or a memory card): Windows keeps no Recycle Bin there.");
    case R::RamDisk:
        return disk + (pl ? L" to dysk RAM: nie ma na nim Kosza." : L" is a RAM disk: it has no Recycle Bin.");
    case R::Optical:
        return disk + (pl ? L" to płyta CD / DVD: nie ma na niej Kosza." : L" is an optical disc: it has no Recycle Bin.");
    case R::NoTrashHere:
        return pl ? L"To miejsce nie ma Kosza (udział sieciowy, tmpfs albo systemowy system plików)."
                  : L"This place has no trash (a network share, tmpfs or a system file system).";
    case R::None:
        break;
    }
    return pl ? L"Ten dysk nie ma Kosza." : L"This drive has no Recycle Bin.";
}

// Why the shell would not take items into the Recycle Bin, for the question asked after a delete job
std::wstring RecycleBinRefusalLine(const std::wstring& path, bool pl) {
    const auto missing = TransferManager::RecycleBinMissingReason(path);
    if (missing != TransferManager::NoRecycleBinReason::None) return NoRecycleBinLine(path, missing, pl);
    const std::wstring drive = DriveNameOf(path);
    const std::wstring onDrive = drive.empty() ? std::wstring() : ((pl ? L" na dysku " : L" on drive ") + drive);
    if (TransferManager::RecycleBinSwitchedOff(path)) {
        return pl ? (L"Kosz jest wyłączony" + onDrive + L" (we Właściwościach Kosza: \"Nie przenoś plików do Kosza\").")
                  : (L"The Recycle Bin is switched off" + onDrive + L" (in its properties: \"Don't move files to the Recycle Bin\").");
    }
    return pl ? (L"Kosz" + onDrive + L" nie ma na nie miejsca (jego największy rozmiar ustawia się we Właściwościach Kosza) "
                 L"albo ten dysk nie ma Kosza.")
              : (L"The Recycle Bin" + onDrive + L" has no room for them (its maximum size is set in its properties), "
                 L"or the drive has no Recycle Bin.");
}
} // namespace

namespace {
// The language of a first start, before the user has chosen one: Polish where the system is set to Polish, English
// everywhere else. The switch is in the "Ustawienia" tab, and nobody should have to look for it in a language
// they do not read.
Lang SystemLanguage() {
#ifdef _WIN32
    return (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_POLISH) ? Lang::PL : Lang::EN;
#else
    for (const char* variable : { "LC_ALL", "LC_MESSAGES", "LANG" }) {
        const char* value = std::getenv(variable);
        if (value && *value) return IsPolishLocaleName(value) ? Lang::PL : Lang::EN;
    }
    return Lang::EN;
#endif
}
} // namespace

void ExplorerApp::LoadUiSettings() {
    std::wstring ini = UiSettingsPath();
    const int langSetting = static_cast<int>(GetPrivateProfileIntW(L"UI", L"Lang", -1, ini.c_str()));
    m_lang = (langSetting == 1) ? Lang::EN : (langSetting == 0 ? Lang::PL : SystemLanguage());
    int vm = GetPrivateProfileIntW(L"UI", L"ViewMode", static_cast<int>(ViewMode::Details), ini.c_str());
    if (vm >= 0 && vm <= static_cast<int>(ViewMode::PieChart)) {
        m_viewMode = static_cast<ViewMode>(vm);
        m_lastNonViewerMode = m_viewMode;
    }
    m_showNavPane = GetPrivateProfileIntW(L"UI", L"ShowNavPane", 1, ini.c_str()) != 0;
    m_treePaneWidth = std::clamp(static_cast<float>(GetPrivateProfileIntW(L"UI", L"TreePaneWidth", 265, ini.c_str())), 140.0f, 500.0f);
    m_gitDockWidth = std::clamp(static_cast<float>(GetPrivateProfileIntW(L"UI", L"GitDockWidth", 340, ini.c_str())), 260.0f, 900.0f);
    m_ribbonCollapsed = GetPrivateProfileIntW(L"UI", L"RibbonCollapsed", 0, ini.c_str()) != 0;
#ifdef _WIN32
    m_showHidden = GetPrivateProfileIntW(L"UI", L"ShowHidden", 1, ini.c_str()) != 0;
#else
    // Linux keeps its settings and caches in dot folders (.cache, .config, .local...): hidden unless asked for
    m_showHidden = GetPrivateProfileIntW(L"UI", L"ShowHidden", 0, ini.c_str()) != 0;
#endif
    m_showExtensions = GetPrivateProfileIntW(L"UI", L"ShowExtensions", 1, ini.c_str()) != 0;
    m_confirmDelete = GetPrivateProfileIntW(L"UI", L"ConfirmDelete", 0, ini.c_str()) != 0;
    m_darkMode = GetPrivateProfileIntW(L"UI", L"DarkMode", 0, ini.c_str()) != 0;
    m_gitEnabled = GetPrivateProfileIntW(L"UI", L"GitIntegration", 1, ini.c_str()) != 0;
    int splitPct = GetPrivateProfileIntW(L"UI", L"SplitRatioPct", 50, ini.c_str());
    m_splitRatio = std::clamp(static_cast<float>(splitPct) / 100.0f, 0.20f, 0.80f);
    m_showPreviewPane = GetPrivateProfileIntW(L"UI", L"ShowPreviewPane", 0, ini.c_str()) != 0;
    int prevW = GetPrivateProfileIntW(L"UI", L"PreviewPaneWidth", 450, ini.c_str());
    m_previewPaneWidth = std::clamp(static_cast<float>(prevW), 260.0f, 1000.0f);
    m_uiScalePct = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"UI", L"UiScalePct", 100, ini.c_str())), 75, 250);
    m_openMediaExternally = GetPrivateProfileIntW(L"UI", L"MediaOpenExternal", 0, ini.c_str()) != 0;
    m_openImagesExternally = GetPrivateProfileIntW(L"UI", L"ImagesOpenExternal", 0, ini.c_str()) != 0;
    m_hiddenRibbonTabs = static_cast<unsigned>(GetPrivateProfileIntW(L"UI", L"HiddenTabs", 0, ini.c_str())) &
                         ~kRibbonTabsAlwaysShown & ((1u << kRibbonTabCount) - 1u);
    m_clipHistoryEnabled = GetPrivateProfileIntW(L"Clipboard", L"History", 1, ini.c_str()) != 0;
    m_navSections = static_cast<unsigned>(GetPrivateProfileIntW(L"UI", L"NavSections", static_cast<int>(FileEngine::kNavAllSections), ini.c_str())) &
                    FileEngine::kNavAllSections;
    m_mediaPlayer.SetVolume(std::clamp(static_cast<int>(GetPrivateProfileIntW(L"UI", L"MediaVolumePct", 100, ini.c_str())), 0, 100) / 100.0);
    m_mediaPlayer.SetMuted(GetPrivateProfileIntW(L"UI", L"MediaMuted", 0, ini.c_str()) != 0);

    m_updateCheckEnabled = GetPrivateProfileIntW(L"Updates", L"Check", 1, ini.c_str()) != 0;
    {
        wchar_t tagBuf[64] = {};
        GetPrivateProfileStringW(L"Updates", L"LatestTag", L"", tagBuf, static_cast<DWORD>(std::size(tagBuf)), ini.c_str());
        int numbers[4];
        m_updateLatestTag = UpdateCheck::ParseVersion(tagBuf, numbers) ? std::wstring(tagBuf) : std::wstring();
        wchar_t lastBuf[32] = {};
        GetPrivateProfileStringW(L"Updates", L"LastCheck", L"0", lastBuf, static_cast<DWORD>(std::size(lastBuf)), ini.c_str());
        m_updateLastCheckUnix = std::max(0LL, std::wcstoll(lastBuf, nullptr, 10));
    }

    int sortCol = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"UI", L"SortCol", 0, ini.c_str())), 0, 3);
    m_sortCol = static_cast<SortColumn>(sortCol);
    m_sortAsc = GetPrivateProfileIntW(L"UI", L"SortAsc", 1, ini.c_str()) != 0;
    int grpBy = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"UI", L"GroupBy", 0, ini.c_str())), 0, 4);
    m_groupBy = static_cast<GroupByMode>(grpBy);

    static const int kDefaultCols[5] = { 320, 145, 155, 115, 128 };
    for (int c = 0; c < 5; ++c) {
        wchar_t colKey[32] = {};
        swprintf_s(colKey, L"ColWidth%d", c);
        int cw = GetPrivateProfileIntW(L"UI", colKey, kDefaultCols[c], ini.c_str());
        m_colWidths[c] = std::clamp(static_cast<float>(cw), 55.0f, 1200.0f);
    }

    wchar_t lastPathBuf[MAX_PATH * 2] = {};
    GetPrivateProfileStringW(L"UI", L"LastPath", L"", lastPathBuf, static_cast<DWORD>(std::size(lastPathBuf)), ini.c_str());
    std::wstring lp = PathUtils::TrimTrailingSlashes(lastPathBuf);
    if (!lp.empty()) {
        m_currentPath = lp;
    }

    int qaCount = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"QuickAccess", L"Count", -1, ini.c_str())), -1, 40);
    if (qaCount >= 0) {
        m_pinnedFolders.clear();
        for (int i = 0; i < qaCount; ++i) {
            wchar_t key[32] = {};
            swprintf_s(key, L"Pin%d", i);
            wchar_t val[MAX_PATH * 2] = {};
            GetPrivateProfileStringW(L"QuickAccess", key, L"", val, static_cast<DWORD>(std::size(val)), ini.c_str());
            std::wstring p = PathUtils::TrimTrailingSlashes(val);
            if (!p.empty()) {
                std::wstring lbl = PathUtils::GetFileName(p);
                if (lbl.empty()) lbl = p;
                m_pinnedFolders.push_back({ lbl, p });
            }
        }
    }

    int recentCount = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"RecentDirs", L"Count", 0, ini.c_str())), 0, 30);
    m_recentDirs.clear();
    for (int i = 0; i < recentCount; ++i) {
        wchar_t key[32] = {};
        swprintf_s(key, L"Dir%d", i);
        wchar_t val[MAX_PATH * 2] = {};
        GetPrivateProfileStringW(L"RecentDirs", key, L"", val, static_cast<DWORD>(std::size(val)), ini.c_str());
        std::wstring p = PathUtils::TrimTrailingSlashes(val);
        if (!p.empty()) {
            std::wstring nk = NormalizeNavDirKey(p);
            bool dup = false;
            for (const auto& existing : m_recentDirs) {
                std::wstring enk = NormalizeNavDirKey(existing);
                if (enk == nk) { dup = true; break; }
            }
            if (!dup) m_recentDirs.push_back(p);
        }
    }

    TransferConfig xcfg = m_transfers.GetConfig();
    int qm = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Transfers", L"QueueMode", 0, ini.c_str())), 0, 2);
    int cp = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Transfers", L"ConflictPolicy", 0, ini.c_str())), 0, 4);
    int vmX = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Transfers", L"VerifyMode", 0, ini.c_str())), 0, 2);
    xcfg.queueMode            = static_cast<TransferQueueMode>(qm);
    xcfg.conflictPolicy       = static_cast<TransferConflictPolicy>(cp);
    xcfg.verifyMode           = static_cast<TransferVerifyMode>(vmX);
    xcfg.bufferSizeKB         = static_cast<uint32_t>(std::clamp<int>(GetPrivateProfileIntW(L"Transfers", L"BufferSizeKB", 0, ini.c_str()), 0, 32768));
    xcfg.workerThreads        = static_cast<uint32_t>(std::clamp<int>(GetPrivateProfileIntW(L"Transfers", L"WorkerThreads", 0, ini.c_str()), 0, 8));
    xcfg.usePartFiles         = GetPrivateProfileIntW(L"Transfers", L"UsePartFiles", 1, ini.c_str()) != 0;
    xcfg.unbufferedLargeFiles = GetPrivateProfileIntW(L"Transfers", L"UnbufferedLarge", 0, ini.c_str()) != 0;
    xcfg.speedLimitMBps       = static_cast<uint32_t>(std::clamp<int>(GetPrivateProfileIntW(L"Transfers", L"SpeedLimitMBps", 0, ini.c_str()), 0, 10000));
    m_transfers.SetConfig(xcfg);
}

// Writes settings.ini for SaveUiSettings.
// Saving is asked for after many small changes on the UI thread, so the file is normally written by a
// short-lived background thread. Two rules keep that safe. Every snapshot gets a number and only the newest
// one is ever written, so an older snapshot cannot replace a newer one whichever thread runs first. And
// the file is replaced in one step (written under another name, then renamed over the old one), so a write
// that is cut short, by a crash or by the process ending, never leaves half a settings file behind.
namespace {

std::mutex g_settingsWriteMutex;                    // one write at a time
std::atomic<uint64_t> g_newestSettingsSnapshot{ 0 };

bool WriteSettingsFile(const std::wstring& ini, const std::wstring& content, DWORD& outError) {
    // UTF-16LE with a byte-order mark, as the profile functions that read it back expect. Not a copy of the
    // string's memory: on Linux that is UTF-32, and no setting was ever read back there (forum #62).
    const std::vector<uint8_t> bytes = Utf16Le::Encode(content, true);

    // The temporary name carries the process id: two windows of the program are two processes, and both
    // save at the same moment when Windows shuts down. Each then writes its own file, and the last rename wins.
    const std::wstring tmp = ini + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    outError = 0;
    if (!PathUtils::WriteFileBytes(tmp, bytes.data(), bytes.size())) {
        outError = GetLastError();
        DeleteFileW(tmp.c_str());
        return false;
    }
    // A virus scanner or an editor may have the old file open for a moment: try a few times before giving up
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (MoveFileExW(tmp.c_str(), ini.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        outError = GetLastError();
        if (outError != ERROR_SHARING_VIOLATION && outError != ERROR_ACCESS_DENIED && outError != ERROR_LOCK_VIOLATION) break;
        Sleep(40);
    }
    DeleteFileW(tmp.c_str());
    return false;
}

// A process that was killed in the middle of a save leaves its temporary file behind; this removes such
// files once they are old enough not to belong to a save that is under way in another window.
void RemoveStaleSettingsTempFiles(const std::wstring& ini) {
    const std::wstring folder = PathUtils::GetParentPath(ini);
    WIN32_FIND_DATAW fd = {};
    HANDLE find = FindFirstFileW((ini + L".*.tmp").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    FILETIME nowFt = {};
    GetSystemTimeAsFileTime(&nowFt);
    const ULONGLONG now = (static_cast<ULONGLONG>(nowFt.dwHighDateTime) << 32) | nowFt.dwLowDateTime;
    do {
        const ULONGLONG written = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        const bool olderThanTenMinutes = now > written && now - written > 10ULL * 60ULL * 10000000ULL;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && olderThanTenMinutes) {
            DeleteFileW((PathUtils::EnsureTrailingSlash(folder) + fd.cFileName).c_str());
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}

void SubmitSettingsSnapshot(std::wstring ini, std::wstring content, bool waitUntilWritten) {
    static std::once_flag staleFilesRemoved;
    std::call_once(staleFilesRemoved, [&ini]() { RemoveStaleSettingsTempFiles(ini); });

    const uint64_t number = ++g_newestSettingsSnapshot;
    auto write = [ini = std::move(ini), content = std::move(content), number]() {
        std::lock_guard<std::mutex> lock(g_settingsWriteMutex);
        if (number != g_newestSettingsSnapshot.load()) return;     // a newer snapshot exists and will be written
        DWORD error = 0;
        if (!WriteSettingsFile(ini, content, error)) {
            AppLog::Warn(L"Settings", L"Could not save " + ini + L" (error " + std::to_wstring(error) + L")");
        }
    };
    if (waitUntilWritten) {
        write();
        return;
    }
    try {
        std::thread(write).detach();
    } catch (const std::system_error&) {
        write();                                                   // no thread to be had: write it here
    }
}

} // namespace

void ExplorerApp::SaveUiSettings(bool waitUntilWritten) const {
    std::wstring ini = UiSettingsPath();
    int splitPct = static_cast<int>(std::round(std::clamp(m_splitRatio, 0.20f, 0.80f) * 100.0f));
    int prevW = static_cast<int>(std::round(m_previewPaneWidth));
    int treeW = static_cast<int>(std::round(m_treePaneWidth));
    int gitW = static_cast<int>(std::round(m_gitDockWidth));
    int cnt = std::min(static_cast<int>(m_recentDirs.size()), 30);
    int saveVm = static_cast<int>((m_viewMode == ViewMode::FullViewer || m_viewMode == ViewMode::Hardware) ? m_lastNonViewerMode : m_viewMode);

    std::wstring content;
    content.reserve(4096);
    content += L"[UI]\r\n";
    content += L"Lang=" + std::to_wstring(m_lang == Lang::EN ? 1 : 0) + L"\r\n";
    content += L"ViewMode=" + std::to_wstring(saveVm) + L"\r\n";
    content += L"ShowNavPane="; content += (m_showNavPane ? L"1\r\n" : L"0\r\n");
    content += L"TreePaneWidth=" + std::to_wstring(treeW) + L"\r\n";
    content += L"GitDockWidth=" + std::to_wstring(gitW) + L"\r\n";
    content += L"RibbonCollapsed="; content += (m_ribbonCollapsed ? L"1\r\n" : L"0\r\n");
    content += L"ShowHidden="; content += (m_showHidden ? L"1\r\n" : L"0\r\n");
    content += L"ShowExtensions="; content += (m_showExtensions ? L"1\r\n" : L"0\r\n");
    content += L"ConfirmDelete="; content += (m_confirmDelete ? L"1\r\n" : L"0\r\n");
    content += L"DarkMode="; content += (m_darkMode ? L"1\r\n" : L"0\r\n");
    content += L"GitIntegration="; content += (m_gitEnabled ? L"1\r\n" : L"0\r\n");
    content += L"SplitRatioPct=" + std::to_wstring(splitPct) + L"\r\n";
    content += L"ShowPreviewPane="; content += (m_showPreviewPane ? L"1\r\n" : L"0\r\n");
    content += L"PreviewPaneWidth=" + std::to_wstring(prevW) + L"\r\n";
    content += L"UiScalePct=" + std::to_wstring(m_uiScalePct) + L"\r\n";
    content += L"MediaOpenExternal="; content += (m_openMediaExternally ? L"1\r\n" : L"0\r\n");
    content += L"ImagesOpenExternal="; content += (m_openImagesExternally ? L"1\r\n" : L"0\r\n");
    content += L"HiddenTabs=" + std::to_wstring(m_hiddenRibbonTabs) + L"\r\n";
    content += L"NavSections=" + std::to_wstring(m_navSections) + L"\r\n";
    content += L"MediaVolumePct=" + std::to_wstring(static_cast<int>(std::lround(m_mediaPlayer.GetVolume() * 100.0))) + L"\r\n";
    content += L"MediaMuted="; content += (m_mediaPlayer.IsMuted() ? L"1\r\n" : L"0\r\n");
    content += L"SortCol=" + std::to_wstring(static_cast<int>(m_sortCol)) + L"\r\n";
    content += L"SortAsc="; content += (m_sortAsc ? L"1\r\n" : L"0\r\n");
    content += L"GroupBy=" + std::to_wstring(static_cast<int>(m_groupBy)) + L"\r\n";
    for (int c = 0; c < 5; ++c) {
        content += L"ColWidth" + std::to_wstring(c) + L"=" + std::to_wstring(static_cast<int>(std::round(m_colWidths[c]))) + L"\r\n";
    }
    if (!m_currentPath.empty() && !FtpClient::IsFtpPath(m_currentPath) && !RepoBrowser::IsRepoUrl(m_currentPath)) {
        content += L"LastPath=" + m_currentPath + L"\r\n";
    }
    content += L"\r\n[QuickAccess]\r\n";
    int qaCnt = std::min(static_cast<int>(m_pinnedFolders.size()), 40);
    content += L"Count=" + std::to_wstring(qaCnt) + L"\r\n";
    for (int i = 0; i < qaCnt; ++i) {
        content += L"Pin" + std::to_wstring(i) + L"=" + m_pinnedFolders[i].second + L"\r\n";
    }
    content += L"\r\n[RecentDirs]\r\n";
    content += L"Count=" + std::to_wstring(cnt) + L"\r\n";
    for (int i = 0; i < cnt; ++i) {
        content += L"Dir" + std::to_wstring(i) + L"=" + m_recentDirs[i] + L"\r\n";
    }

    content += L"\r\n[Clipboard]\r\n";
    content += L"History="; content += (m_clipHistoryEnabled ? L"1\r\n" : L"0\r\n");

    content += L"\r\n[Updates]\r\n";
    content += L"Check="; content += (m_updateCheckEnabled ? L"1\r\n" : L"0\r\n");
    content += L"LastCheck=" + std::to_wstring(m_updateLastCheckUnix) + L"\r\n";
    content += L"LatestTag=" + m_updateLatestTag + L"\r\n";

    TransferConfig xcfg = m_transfers.GetConfig();
    content += L"\r\n[Transfers]\r\n";
    content += L"QueueMode=" + std::to_wstring(static_cast<int>(xcfg.queueMode)) + L"\r\n";
    content += L"ConflictPolicy=" + std::to_wstring(static_cast<int>(xcfg.conflictPolicy)) + L"\r\n";
    content += L"VerifyMode=" + std::to_wstring(static_cast<int>(xcfg.verifyMode)) + L"\r\n";
    content += L"BufferSizeKB=" + std::to_wstring(xcfg.bufferSizeKB) + L"\r\n";
    content += L"WorkerThreads=" + std::to_wstring(xcfg.workerThreads) + L"\r\n";
    content += L"UsePartFiles="; content += (xcfg.usePartFiles ? L"1\r\n" : L"0\r\n");
    content += L"UnbufferedLarge="; content += (xcfg.unbufferedLargeFiles ? L"1\r\n" : L"0\r\n");
    content += L"SpeedLimitMBps=" + std::to_wstring(xcfg.speedLimitMBps) + L"\r\n";

    SubmitSettingsSnapshot(std::move(ini), std::move(content), waitUntilWritten);
}

// Finds the git repository or Subversion working copy (if any) that contains the folder being browsed and asks the
// worker to refresh it.
void ExplorerApp::SyncGitRepo(bool force, bool full) {
    std::wstring root;
    VcsKind kind = VcsKind::Git;
    if (m_gitEnabled && !m_currentPath.empty() && !IsVirtualFolder(m_currentPath)) {
        root = GitIntegration::FindRepoRoot(m_currentPath, &kind);
    }
    bool changed = (root != m_gitRoot || kind != m_gitKind);
    if (changed) {
        m_gitRoot = root;
        m_gitKind = kind;
        m_gitScrollY = 0.0f;
        m_gitSelectedCommit.clear();
        m_gitShowOutput = false;
        m_gitStateVersion = ~0ull;
        if (root.empty()) KillTimer(m_hwnd, ID_TIMER_GIT);
        else SetTimer(m_hwnd, ID_TIMER_GIT, 20000, nullptr);   // periodic refresh while a repo is shown
    }
    if (!m_gitRoot.empty()) {
        ULONGLONG now = GetTickCount64();
        if (changed || force || now - m_gitLastRequestTick > 2000) {   // coalesce bursts of folder refreshes
            m_gitLastRequestTick = now;
            m_git.RequestRefresh(m_gitRoot, m_gitKind, full);
            EnsureWorkAnimTimerState();
        }
    }
}

bool ExplorerApp::HandleGitDockClick(float x, float y, bool rightButton) {
    if (!GitDockVisible()) return false;
    if (!PathUtils::PtInRectF(x, y, GetGitDockRect())) return false;
    if (rightButton) {
        HMENU hMenu = CreatePopupMenu();
        if (hMenu) {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_REFRESH, GetStrings(m_lang).ctxRefresh);
            POINT pt = ClientDipToScreen(x, y);
            int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
            DestroyMenu(hMenu);
            if (cmd == CMD_CTX_REFRESH) {
                SyncGitRepo(true, true);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }
        return true;
    }

    const bool pl = (m_lang == Lang::PL);
    for (const GitDockHit& h : m_gitHits) {
        if (!PathUtils::PtInRectF(x, y, h.rect)) continue;
        switch (h.kind) {
        case GH_Tab:
            m_gitTab = h.index;
            m_gitScrollY = 0.0f;
            break;
        case GH_Refresh:
            SyncGitRepo(true, true);
            break;
        case GH_CheckUpdates:
            m_gitShowOutput = true;
            m_git.RunAction(m_gitRoot, GitAction::CheckUpdates);
            break;
        case GH_BrowseRepo:
            NavigateTo(h.arg, true);
            break;
        case GH_CopyText:
            FileEngine::CopyTextToClipboard(m_hwnd, h.arg);
            m_statusToast = pl ? L"\x2713 Skopiowano" : L"\x2713 Copied";
            m_statusToastExpireTick = GetTickCount64() + 2600;
            break;
        case GH_Fetch:
            m_gitShowOutput = true;
            AppLog::Info(L"Git", L"fetch  in " + m_gitRoot);
            m_gitActionLogPending = true;
            m_git.RunAction(m_gitRoot, GitAction::Fetch);
            break;
        case GH_Pull:
        case GH_Push: {
            const bool pull = (h.kind == GH_Pull);
            std::wstring q = (pull ? (pl ? L"Wykonać git pull (tylko fast-forward) w repozytorium:\n\n" : L"Run git pull (fast-forward only) in:\n\n")
                                   : (pl ? L"Wykonać git push z bieżącej gałęzi w repozytorium:\n\n" : L"Run git push for the current branch in:\n\n")) + m_gitRoot;
            if (MessageBoxW(m_hwnd, q.c_str(), pull ? L"git pull" : L"git push", MB_YESNO | MB_ICONQUESTION) != IDYES) break;
            m_gitShowOutput = true;
            AppLog::Info(L"Git", std::wstring(pull ? L"pull" : L"push") + L"  in " + m_gitRoot);
            m_gitActionLogPending = true;
            m_git.RunAction(m_gitRoot, pull ? GitAction::Pull : GitAction::Push);
            if (pull) m_gitReloadFolderWhenIdle = true;
            break;
        }
        case GH_DiffStat:
            m_gitShowOutput = true;
            m_git.RunAction(m_gitRoot, GitAction::ShowDiffStat);
            break;
        case GH_File: {
            std::wstring rel = h.arg;
            while (!rel.empty() && (rel.back() == L'/' || rel.back() == L'\\')) rel.pop_back();
            std::replace(rel.begin(), rel.end(), L'/', L'\\');
            std::wstring abs = PathUtils::EnsureTrailingSlash(m_gitRoot) + rel;
            DWORD attrs = GetFileAttributesW(abs.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                NavigateTo(abs, true);
            } else {
                std::wstring parent = PathUtils::GetParentPath(abs);
                if (!parent.empty()) NavigateTo(parent, true, attrs != INVALID_FILE_ATTRIBUTES ? PathUtils::GetFileName(abs) : L"");
            }
            break;
        }
        case GH_Commit:
            m_gitSelectedCommit = h.arg;
            m_gitShowOutput = true;
            m_git.RunAction(m_gitRoot, GitAction::ShowCommit, h.arg);
            break;
        case GH_CopyHash:
            FileEngine::CopyTextToClipboard(m_hwnd, h.arg);
            if (m_gitKind == VcsKind::Svn) m_statusToast = (pl ? L"\x2713 Skopiowano rewizję: r" : L"\x2713 Copied revision: r") + h.arg;
            else m_statusToast = (pl ? L"\x2713 Skopiowano hash: " : L"\x2713 Copied hash: ") + h.arg.substr(0, 10);
            m_statusToastExpireTick = GetTickCount64() + 2600;
            break;
        case GH_Branch: {
            std::wstring q = (pl ? L"Przełączyć na gałąź „" : L"Switch to branch \"") + h.arg + (pl ? L"”?\n\nNiezatwierdzone zmiany mogą uniemożliwić przełączenie (git zgłosi błąd i nic nie zmieni)." : L"\"?\n\nUncommitted changes may block the switch (git will report an error and change nothing).");
            if (MessageBoxW(m_hwnd, q.c_str(), L"git switch", MB_YESNO | MB_ICONQUESTION) != IDYES) break;
            m_gitShowOutput = true;
            AppLog::Info(L"Git", L"switch to branch " + h.arg + L"  in " + m_gitRoot);
            m_gitActionLogPending = true;
            m_git.RunAction(m_gitRoot, GitAction::Checkout, h.arg);
            m_gitReloadFolderWhenIdle = true;
            break;
        }
        case GH_CloseOutput:
            m_gitShowOutput = false;
            break;
        case GH_CopyOutput:
            FileEngine::CopyTextToClipboard(m_hwnd, m_gitOutput);
            if (m_gitKind == VcsKind::Svn) m_statusToast = pl ? L"\x2713 Skopiowano wynik svn" : L"\x2713 Copied svn output";
            else m_statusToast = pl ? L"\x2713 Skopiowano wynik git" : L"\x2713 Copied git output";
            m_statusToastExpireTick = GetTickCount64() + 2600;
            break;
        default: break;
        }
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }
    return true;
}

D2D1_RECT_F ExplorerApp::GetContentItemsRect() const {
    D2D1_RECT_F r = GetMainViewRect();
    if (IsTabBarVisible()) {
        r.top += 26.0f;
    }
    if (m_isSearchActive && m_viewMode != ViewMode::FullViewer && m_viewMode != ViewMode::Hardware) {
        r.top += 28.0f;
    }
    if (m_viewMode == ViewMode::Details) {
        r.top += kDetailsHeaderHeight;
    }
    if (m_viewMode != ViewMode::Proportions && m_viewMode != ViewMode::PieChart && m_viewMode != ViewMode::Hardware) {
        r.right = std::max(r.left, r.right - kScrollbarWidth);
    }
    return r;
}

void ExplorerApp::GetGridMetrics(const D2D1_RECT_F& contentRect, float& outCellW, float& outCellH, float& outIconSize, int& outCols) const {
    float availW = std::max(60.0f, contentRect.right - contentRect.left - 12.0f);
    switch (m_viewMode) {
    case ViewMode::SmallIcons:
        outIconSize = 20.0f;
        outCellW = 190.0f;
        outCellH = 26.0f;
        break;
    case ViewMode::List:
        outIconSize = 16.0f;
        outCellW = 220.0f;
        outCellH = 22.0f;
        break;
    case ViewMode::MediumIcons:
        outIconSize = 64.0f;
        outCellW = 96.0f;
        outCellH = 104.0f;
        break;
    case ViewMode::LargeIcons:
        outIconSize = 128.0f;
        outCellW = 152.0f;
        outCellH = 164.0f;
        break;
    case ViewMode::ExtraLargeIcons:
        outIconSize = 236.0f;
        outCellW = 256.0f;
        outCellH = 272.0f;
        break;
    case ViewMode::JumboIcons:
    default:
        outCellW = std::min(368.0f, std::max(240.0f, availW));
        outIconSize = outCellW - 24.0f;
        outCellH = outIconSize + 40.0f;
        break;
    }
    outCols = std::max(1, static_cast<int>(availW / outCellW));
}

bool ExplorerApp::DetailsRowButtonsShownFor(const std::wstring& path) {
    return path != L"THIS_PC" && !RepoBrowser::IsRepoUrl(path) && !NetShares::IsServerRoot(path);
}

void ExplorerApp::GetDetailsColumnWidthsFor(const D2D1_RECT_F& mainViewRect, const std::wstring& path, float out[5]) const {
    // The list is the view without its scrollbar (GetContentItemsRect), with 6 DIPs before the first column and 2
    // after the last one
    const float listW = std::max(0.0f, (mainViewRect.right - mainViewRect.left) - kScrollbarWidth);
    FitDetailsColumns(m_colWidths, DetailsRowButtonsShownFor(path), listW - 8.0f, out);
}

void ExplorerApp::GetDetailsColumnWidths(float out[5]) const {
    GetDetailsColumnWidthsFor(GetMainViewRect(), m_currentPath, out);
}

D2D1_RECT_F ExplorerApp::GetItemRect(int index, const D2D1_RECT_F& contentRect) const {
    if (index < 0 || index >= static_cast<int>(m_items.size())) {
        return D2D1::RectF(0, 0, 0, 0);
    }

    if (m_viewMode == ViewMode::Details) {
        float y = contentRect.top + index * kDetailsRowHeight - m_scrollY;
        float colW[5];
        GetDetailsColumnWidths(colW);
        float totalColsW = colW[0] + colW[1] + colW[2] + colW[3] + colW[4];
        float rowW = std::max(totalColsW, contentRect.right - contentRect.left - 4.0f);
        return D2D1::RectF(contentRect.left + 2.0f, y, contentRect.left + rowW, y + kDetailsRowHeight);
    }

    float cellW = 0, cellH = 0, iconSize = 0;
    int cols = 1;
    GetGridMetrics(contentRect, cellW, cellH, iconSize, cols);
    int col = index % cols;
    int row = index / cols;
    float x = contentRect.left + 8.0f + col * cellW;
    float y = contentRect.top + 6.0f + row * cellH - m_scrollY;
    return D2D1::RectF(x, y, x + cellW - 4.0f, y + cellH - 4.0f);
}

static int FindHoveredPieSectorIndex(float x, float y, const std::vector<PieSectorHitNode>& pieHits, D2D1_POINT_2F centerPt) {
    // 1. Check right-side legend rows first
    for (int i = 0; i < static_cast<int>(pieHits.size()); ++i) {
        if (pieHits[i].hasLegendRect && PathUtils::PtInRectF(x, y, pieHits[i].legendRect)) {
            return i;
        }
    }
    // 2. Check radial sunburst rings (from outermost ring inward)
    float dx = x - centerPt.x;
    float dy = y - centerPt.y;
    float dist = std::hypot(dx, dy);
    // 0 degrees = 12 o'clock (-90 deg standard atan2), clockwise [0..360)
    float angDeg = std::atan2(dy, dx) * (180.0f / 3.1415926535f) + 90.0f;
    if (angDeg < 0.0f) angDeg += 360.0f;
    if (angDeg >= 360.0f) angDeg -= 360.0f;

    for (int i = static_cast<int>(pieHits.size()) - 1; i >= 0; --i) {
        const auto& s = pieHits[i];
        if (dist >= s.innerRadius && dist <= s.outerRadius &&
            angDeg >= s.startAngleDeg && angDeg <= (s.startAngleDeg + s.sweepAngleDeg)) {
            return i;
        }
    }
    return -1;
}

int ExplorerApp::HitTestItem(float x, float y, const D2D1_RECT_F& contentRect, bool* outOnLabelOrIcon) const {
    if (outOnLabelOrIcon) *outOnLabelOrIcon = false;
    if (!PathUtils::PtInRectF(x, y, contentRect)) {
        return -1;
    }

    if (m_viewMode == ViewMode::Hardware) {
        return -1;
    }

    if (m_viewMode == ViewMode::Proportions) {
        for (int i = static_cast<int>(m_treemapHits.size()) - 1; i >= 0; --i) {
            if (PathUtils::PtInRectF(x, y, m_treemapHits[i].rect)) {
                if (outOnLabelOrIcon) *outOnLabelOrIcon = true;
                return m_treemapHits[i].topItemIndex;
            }
        }
        return -1;
    }

    if (m_viewMode == ViewMode::PieChart) {
        int sIdx = FindHoveredPieSectorIndex(x, y, m_pieHits, m_pieCenterPt);
        if (sIdx >= 0) {
            if (outOnLabelOrIcon) *outOnLabelOrIcon = true;
            return m_pieHits[sIdx].topItemIndex;
        }
        return -1;
    }

    if (m_viewMode == ViewMode::Details) {
        float relY = y - contentRect.top + m_scrollY;
        if (relY < 0.0f) return -1;
        int idx = static_cast<int>(relY / kDetailsRowHeight);
        if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
            float colW[5];
            GetDetailsColumnWidths(colW);
            float nameAndColsW = colW[0] + colW[1] + colW[2] + colW[3] + colW[4];
            if (x <= contentRect.left + nameAndColsW) {
                if (outOnLabelOrIcon) *outOnLabelOrIcon = true;
                return idx;
            }
        }
        return -1;
    }

    float cellW = 0, cellH = 0, iconSize = 0;
    int cols = 1;
    GetGridMetrics(contentRect, cellW, cellH, iconSize, cols);
    float relX = x - (contentRect.left + 8.0f);
    float relY = y - (contentRect.top + 6.0f) + m_scrollY;
    if (relX < 0.0f || relY < 0.0f) return -1;

    int col = static_cast<int>(relX / cellW);
    int row = static_cast<int>(relY / cellH);
    if (col >= cols) return -1;

    int idx = row * cols + col;
    if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
        D2D1_RECT_F r = GetItemRect(idx, contentRect);
        if (PathUtils::PtInRectF(x, y, r)) {
            if (outOnLabelOrIcon) *outOnLabelOrIcon = true;
            return idx;
        }
    }
    return -1;
}

float ExplorerApp::GetTotalContentHeight(const D2D1_RECT_F& contentRect) const {
    if (m_items.empty() || m_viewMode == ViewMode::Proportions || m_viewMode == ViewMode::PieChart || m_viewMode == ViewMode::Hardware) return 0.0f;
    if (m_viewMode == ViewMode::Details) {
        return static_cast<float>(m_items.size()) * kDetailsRowHeight + 8.0f;
    }
    float cellW = 0, cellH = 0, iconSize = 0;
    int cols = 1;
    GetGridMetrics(contentRect, cellW, cellH, iconSize, cols);
    int rows = (static_cast<int>(m_items.size()) + cols - 1) / cols;
    return rows * cellH + 16.0f;
}

void ExplorerApp::ClampScrollOffset() {
    D2D1_RECT_F contentRect = GetContentItemsRect();
    float viewH = std::max(1.0f, contentRect.bottom - contentRect.top);
    float totalH = GetTotalContentHeight(contentRect);
    float maxScroll = std::max(0.0f, totalH - viewH);
    m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);
}

void ExplorerApp::EnsureItemVisible(int index) {
    if (index < 0 || index >= static_cast<int>(m_items.size())) return;
    if (m_viewMode == ViewMode::Proportions || m_viewMode == ViewMode::PieChart || m_viewMode == ViewMode::Hardware) return;

    if (m_viewMode == ViewMode::FullViewer) {
        float thumbStep = 74.0f;
        D2D1_RECT_F mainRect = GetMainViewRect();
        float availW = std::max(100.0f, mainRect.right - mainRect.left);
        float targetX = index * thumbStep - (availW * 0.5f) + (thumbStep * 0.5f);
        float maxScrollX = std::max(0.0f, static_cast<float>(m_items.size()) * thumbStep - availW + 20.0f);
        m_filmstripScrollX = std::clamp(targetX, 0.0f, maxScrollX);
        return;
    }

    D2D1_RECT_F contentRect = GetContentItemsRect();
    D2D1_RECT_F itemR = GetItemRect(index, contentRect);
    if (itemR.top < contentRect.top) {
        m_scrollY -= (contentRect.top - itemR.top);
    } else if (itemR.bottom > contentRect.bottom) {
        m_scrollY += (itemR.bottom - contentRect.bottom);
    }
    ClampScrollOffset();
}

void ExplorerApp::SelectSingle(int index, bool makeAnchor) {
    for (auto& item : m_items) item.isSelected = false;
    if (index >= 0 && index < static_cast<int>(m_items.size())) {
        m_items[index].isSelected = true;
        m_focusedIndex = index;
        if (makeAnchor) m_anchorIndex = index;
    } else {
        m_focusedIndex = -1;
        if (makeAnchor) m_anchorIndex = -1;
    }
    SyncMediaPlayerToSelection();
}

void ExplorerApp::SelectRange(int fromIndex, int toIndex, bool keepExisting) {
    if (m_items.empty()) return;
    if (!keepExisting) {
        for (auto& item : m_items) item.isSelected = false;
    }
    int lo = std::clamp(std::min(fromIndex, toIndex), 0, static_cast<int>(m_items.size()) - 1);
    int hi = std::clamp(std::max(fromIndex, toIndex), 0, static_cast<int>(m_items.size()) - 1);
    for (int i = lo; i <= hi; ++i) {
        m_items[i].isSelected = true;
    }
    m_focusedIndex = std::clamp(toIndex, 0, static_cast<int>(m_items.size()) - 1);
    SyncMediaPlayerToSelection();
}

void ExplorerApp::SelectAll() {
    for (auto& item : m_items) item.isSelected = true;
    if (!m_items.empty() && m_focusedIndex < 0) m_focusedIndex = 0;
    SyncMediaPlayerToSelection();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::SelectNone() {
    for (auto& item : m_items) item.isSelected = false;
    SyncMediaPlayerToSelection();       // the preview pane empties with the selection
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::InvertSelection() {
    for (auto& item : m_items) item.isSelected = !item.isSelected;
    SyncMediaPlayerToSelection();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

std::vector<std::wstring> ExplorerApp::GetSelectedPaths() const {
    std::vector<std::wstring> paths;
    for (const auto& item : m_items) {
        if (item.isSelected) {
            paths.push_back(item.fullPath);
        }
    }
    if (paths.empty() && m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) {
        paths.push_back(m_items[m_focusedIndex].fullPath);
    }
    return paths;
}

int ExplorerApp::GetSelectedCount(uint64_t* outTotalBytes) const {
    int count = 0;
    uint64_t bytes = 0;
    for (const auto& item : m_items) {
        if (item.isSelected) {
            ++count;
            if (!item.isDirectory) bytes += item.size;
        }
    }
    if (outTotalBytes) *outTotalBytes = bytes;
    return count;
}

void ExplorerApp::UpdateMarqueeSelection(bool ctrlHeld, bool shiftHeld) {
    D2D1_RECT_F contentRect = GetContentItemsRect();
    float minX = std::min(m_boxStartPt.x, m_boxCurrentPt.x);
    float maxX = std::max(m_boxStartPt.x, m_boxCurrentPt.x);
    float minY = std::min(m_boxStartPt.y, m_boxCurrentPt.y);
    float maxY = std::max(m_boxStartPt.y, m_boxCurrentPt.y);

    D2D1_RECT_F boxScreen = D2D1::RectF(minX, minY - m_scrollY, maxX, maxY - m_scrollY);

    for (size_t i = 0; i < m_items.size(); ++i) {
        D2D1_RECT_F itemR = GetItemRect(static_cast<int>(i), contentRect);
        bool intersects = !(itemR.right < boxScreen.left ||
                            itemR.left > boxScreen.right ||
                            itemR.bottom < boxScreen.top ||
                            itemR.top > boxScreen.bottom);

        bool wasSelected = (i < m_preBoxSelection.size()) ? m_preBoxSelection[i] : false;
        if (ctrlHeld) {
            m_items[i].isSelected = intersects ? !wasSelected : wasSelected;
        } else if (shiftHeld) {
            m_items[i].isSelected = intersects || wasSelected;
        } else {
            m_items[i].isSelected = intersects;
        }

        if (intersects) {
            m_focusedIndex = static_cast<int>(i);
        }
    }
}

void ExplorerApp::OnMouseDown(float x, float y, bool rightButton, WPARAM keyFlags) {
    bool ctrlHeld  = (keyFlags & MK_CONTROL) != 0;
    bool shiftHeld = (keyFlags & MK_SHIFT) != 0;

    // A press of the other button in the middle of a drag of items cancels the drag, as in Windows Explorer
    if (m_isDraggingItems) {
        EndItemDrag();
        return;
    }
    // Set again below when this press may start a drag: one left from a press whose release this window never saw
    // (let go over another window) must not open a menu or change the selection at the next release
    m_dragCandidate = false;
    m_dragWithRightButton = false;
    m_dragDeferSingleSelect = false;
    m_dragSourceItemIdx = -1;

    // Git dock splitter (drag its left edge to resize the dock)
    if (!rightButton && HitResizeHandle(x, y) == 2) {
        m_draggingGitSplitter = true;
        SetCapture(m_hwnd);
        return;
    }

    // Git dock (right side): handled first, it never overlaps the ribbon / navigation chrome
    if (HandleGitDockClick(x, y, rightButton)) return;

    // 1. Check Ribbon & Chrome hit targets
    if (!rightButton && !m_isFullScreen) {
        for (const auto& btn : m_ribbonHits) {
            if (PathUtils::PtInRectF(x, y, btn.rect)) {
                // Copied first: the command may repaint, and a paint rebuilds m_ribbonHits
                const int cmdId = btn.id;
                const int jobId = btn.jobId;
                if (jobId != 0) m_hwActionArg = std::to_wstring(jobId);     // the per-job commands read their job here
                ExecuteRibbonCommand(cmdId);
                if (jobId != 0) m_hwActionArg.clear();
                return;
            }
        }

        float navTop = kRibbonTabsHeight + (m_ribbonCollapsed ? 0.0f : kRibbonBodyHeight);
        if (y >= navTop && y <= navTop + kNavBarHeight) {
            if (IsSplitViewActive()) {
                for (int paneIdx = 0; paneIdx < 2; ++paneIdx) {
                    const auto& bcs = (paneIdx == m_activePane) ? m_breadcrumbs : m_otherPane.breadcrumbs;
                    for (int i = 0; i < static_cast<int>(bcs.size()); ++i) {
                        const auto& bc = bcs[i];
                        if (PathUtils::PtInRectF(x, y, bc.arrowRect)) {
                            D2D1_RECT_F savedHit = bc.hitRect;
                            D2D1_RECT_F savedArrow = bc.arrowRect;
                            SetActivePane(paneIdx);
                            if (i < static_cast<int>(m_breadcrumbs.size())) {
                                m_breadcrumbs[i].hitRect = savedHit;
                                m_breadcrumbs[i].arrowRect = savedArrow;
                            }
                            ShowBreadcrumbSubfolderMenu(i);
                            return;
                        }
                        if (PathUtils::PtInRectF(x, y, bc.hitRect)) {
                            std::wstring targetPath = bc.path;
                            SetActivePane(paneIdx);
                            NavigateTo(targetPath, true);
                            return;
                        }
                    }
                    if (PathUtils::PtInRectF(x, y, m_paneHeaderAddressRect[paneIdx])) {
                        BeginPaneAddressEdit(paneIdx);
                        return;
                    }
                }
            } else {
                for (int i = 0; i < static_cast<int>(m_breadcrumbs.size()); ++i) {
                    const auto& bc = m_breadcrumbs[i];
                    if (PathUtils::PtInRectF(x, y, bc.arrowRect)) {
                        ShowBreadcrumbSubfolderMenu(i);
                        return;
                    }
                    if (PathUtils::PtInRectF(x, y, bc.hitRect)) {
                        NavigateTo(bc.path, true);
                        return;
                    }
                }
                if (PathUtils::PtInRectF(x, y, m_addressBarRect)) {
                    PlaceChildDip(m_addressEdit, m_addressBarRect.left, m_addressBarRect.top,
                                  m_addressBarRect.right - m_addressBarRect.left,
                                  m_addressBarRect.bottom - m_addressBarRect.top);
                    std::wstring addrText = (m_currentPath == L"THIS_PC")
                        ? L""
                        : ((m_currentPath == L"RECYCLE_BIN") ? std::wstring(GetStrings(m_lang).navRecycleBin) : m_currentPath);
                    if (FtpClient::IsFtpPath(m_currentPath)) {
                        FtpUrlInfo parsed;
                        if (FtpClient::ParseFtpUrl(m_currentPath, parsed)) {
                            addrText = FtpClient::BuildFtpUrl(parsed, false);
                        }
                    }
                    SetWindowTextW(m_addressEdit, addrText.c_str());
                    SetFocus(m_addressEdit);
                    SendMessageW(m_addressEdit, EM_SETSEL, 0, -1);
                    return;
                }
            }
            if (PathUtils::PtInRectF(x, y, m_searchBarRect)) {
                m_editingSearchFieldCmd = 0;
                if (m_activeRibbonTab != RibbonTab::Search && !IsProgramsView()) {
                    m_activeRibbonTab = RibbonTab::Search;
                    m_ribbonCollapsed = false;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                float navY = kRibbonTabsHeight + (m_ribbonCollapsed ? 0.0f : kRibbonBodyHeight) + 5.0f;
                PlaceChildDip(m_searchEdit, m_searchBarRect.left, navY,
                              m_searchBarRect.right - m_searchBarRect.left - 44.0f,
                              m_searchBarRect.bottom - m_searchBarRect.top);
                SetSearchEditText(IsProgramsView() ? m_progFilter.c_str() : m_filterText.c_str());
                SetFocus(m_searchEdit);
                SendMessageW(m_searchEdit, EM_SETSEL, 0, -1);
                return;
            }
        }

        D2D1_RECT_F fullRect = GetFullWorkspaceRect();
        if (m_showNavPane && std::abs(x - m_treePaneWidth) <= 5.0f && y >= fullRect.top && y <= fullRect.bottom) {
            m_draggingTreeSplitter = true;
            SetCapture(m_hwnd);
            return;
        }
        if (PreviewPaneVisible() && HitResizeHandle(x, y) == 5) {
            m_draggingPreviewSplitter = true;
            SetCapture(m_hwnd);
            return;
        }
        if (IsSplitViewActive() && HitResizeHandle(x, y) == 4) {
            m_draggingSplitSplitter = true;
            SetCapture(m_hwnd);
            return;
        }
    }

    // Check Right-Side File Content Pane click (Notepad / Hex / 3D / Media / Image Inspector)
    if (PreviewPaneVisible()) {
        D2D1_RECT_F prevRect = GetPreviewPaneRect();
        if (PathUtils::PtInRectF(x, y, prevRect)) {
            if (!rightButton && m_mediaPlayer.HasMedia() && PathUtils::PtInRectF(x, y, m_mediaVolumeBarRect)) {
                m_draggingMediaVolume = true;
                SetCapture(m_hwnd);
                SetMediaVolumeFromX(x);
                return;
            }
            if (!rightButton && m_mediaPlayer.HasMedia() && PathUtils::PtInRectF(x, y, m_mediaSeekBarRect)) {
                float pct = std::clamp((x - m_mediaSeekBarRect.left) / std::max(1.0f, m_mediaSeekBarRect.right - m_mediaSeekBarRect.left), 0.0f, 1.0f);
                m_mediaPlayer.SeekToSeconds(pct * m_mediaPlayer.GetDurationSec());
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            bool closeReq = false;
            int trigCmd = 0;
            std::wstring toastMsg;
            if (m_contentPane.OnMouseDown(x, y, rightButton, m_lang, &closeReq, &trigCmd, &toastMsg)) {
                if (closeReq) {
                    m_showPreviewPane = false;
                    SyncMediaPlayerToSelection();
                    ClampScrollOffset();
                    SaveUiSettings();
                } else if (trigCmd != 0) {
                    ExecuteRibbonCommand(trigCmd);
                    return;
                }
                std::wstring navPath = m_contentPane.TakePendingNavigation();
                if (!navPath.empty()) {
                    NavigateTo(navPath, true);
                    return;
                }
                ArchiveExplorer::ExtractRequest extract;
                if (m_contentPane.TakePendingExtract(extract)) {
                    StartExtractJob(extract.archivePath, extract.targetFolder, extract.toSubfolder);
                }
                if (!toastMsg.empty()) {
                    m_statusToast = toastMsg;
                    m_statusToastExpireTick = GetTickCount64() + 3600;
                }
                EnsureWorkAnimTimerState();
                SetCapture(m_hwnd);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
    }

    D2D1_RECT_F fullRect = GetFullWorkspaceRect();

    // Check Left Navigation Tree click (Left-Click expands/navigates; Right-Click opens Szybki dostęp / Tree Context Menu!)
    if (!m_isFullScreen && m_showNavPane && x < m_treePaneWidth && y >= fullRect.top && y <= fullRect.bottom) {
        int hitTreeIdx = -1;
        for (int i = 0; i < static_cast<int>(m_treeNodes.size()); ++i) {
            if (PathUtils::PtInRectF(x, y, m_treeNodes[i].hitRect)) {
                hitTreeIdx = i;
                break;
            }
        }
        if (rightButton) {
            POINT pt = ClientDipToScreen(x, y);
            ShowTreeContextMenu(pt.x, pt.y, hitTreeIdx);
            return;
        }
        if (hitTreeIdx >= 0) {
            const auto& node = m_treeNodes[hitTreeIdx];
            if (PathUtils::PtInRectF(x, y, node.chevronRect) || node.path.empty() || node.normKey == L"__HEADER_FTP__") {
                ToggleTreeNodeExpand(hitTreeIdx);
            } else {
                NavigateTo(node.path, true);
            }
        }
        return;
    }

    // If Split View is active and the user clicks anywhere inside the inactive pane, activate it immediately!
    if (IsSplitViewActive()) {
        int otherIdx = 1 - m_activePane;
        D2D1_RECT_F otherOuter = GetSplitPaneOuterRect(otherIdx);
        if (PathUtils::PtInRectF(x, y, otherOuter)) {
            SetActivePane(otherIdx);
        }
    }

    D2D1_RECT_F mainRect = GetMainViewRect();

    // 1b. Check Multi-Tab Bar clicks (when 2+ tabs are open)
    if (!rightButton && !m_isFullScreen && IsTabBarVisible()) {
        for (const auto& th : m_tabHits) {
            if (th.isNewTabBtn && PathUtils::PtInRectF(x, y, th.tabRect)) {
                CreateNewTab(L"", true);
                return;
            }
            if (!th.isNewTabBtn && PathUtils::PtInRectF(x, y, th.closeRect)) {
                CloseTab(th.tabIndex);
                return;
            }
            if (!th.isNewTabBtn && PathUtils::PtInRectF(x, y, th.tabRect)) {
                SwitchToTab(th.tabIndex);
                return;
            }
        }
    }

    // 2. If in FullViewer mode: check HUD buttons, seek bar, filmstrip click, or start image pan
    if (m_viewMode == ViewMode::FullViewer) {
        if (!rightButton) {
            for (const auto& btn : m_ribbonHits) {
                if (PathUtils::PtInRectF(x, y, btn.rect)) {
                    const int cmdId = btn.id;
                    const int jobId = btn.jobId;
                    if (jobId != 0) m_hwActionArg = std::to_wstring(jobId);
                    ExecuteRibbonCommand(cmdId);
                    if (jobId != 0) m_hwActionArg.clear();
                    return;
                }
            }

            // Volume slider: a click sets the volume, holding the button drags it
            if (m_mediaPlayer.HasMedia() && PathUtils::PtInRectF(x, y, m_mediaVolumeBarRect)) {
                m_draggingMediaVolume = true;
                SetCapture(m_hwnd);
                SetMediaVolumeFromX(x);
                return;
            }

            // Check Media Player Seek Bar click
            if (m_mediaPlayer.HasMedia() && PathUtils::PtInRectF(x, y, m_mediaSeekBarRect)) {
                float pct = std::clamp((x - m_mediaSeekBarRect.left) / std::max(1.0f, m_mediaSeekBarRect.right - m_mediaSeekBarRect.left), 0.0f, 1.0f);
                m_mediaPlayer.SeekToSeconds(pct * m_mediaPlayer.GetDurationSec());
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }

            float stripTop = mainRect.bottom - kFilmstripHeight;
            if (!m_isFullScreen && y >= stripTop && y <= mainRect.bottom && x >= mainRect.left && x <= mainRect.right) {
                float relX = (x - mainRect.left - 10.0f) + m_filmstripScrollX;
                int idx = static_cast<int>(relX / 74.0f);
                if (idx >= 0 && idx < static_cast<int>(m_items.size())) {
                    SelectSingle(idx, true);
                    ResetViewerZoom();
                    EnsureItemVisible(idx);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return;
            }

            if (x >= mainRect.left && x <= mainRect.right && y >= mainRect.top && y < (m_isFullScreen ? mainRect.bottom : stripTop)) {
                if (IsViewerCropping()) {
                    OnViewerCropMouseDown(x, y);        // the crop frame takes the mouse; the picture does not move under it
                } else if (m_mediaPlayer.HasMedia()) {
                    m_mediaPlayer.TogglePlayPause();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                } else {
                    // A click on the left or right part of a picture shown whole steps to the previous or next
                    // file when the button comes up (OnMouseUp); held and moved, the press is a pan as before
                    m_viewerSidePress = ViewerSideForClick(x, y);
                    m_viewerSidePressAt = D2D1::Point2F(x, y);
                    m_viewerDraggingPan = true;
                    m_viewerDragStart = D2D1::Point2F(x - m_viewerPanX, y - m_viewerPanY);
                    SetCapture(m_hwnd);
                }
            }
        } else {
            POINT pt = ClientDipToScreen(x, y);
            ShowContextMenu(pt.x, pt.y, m_focusedIndex);
        }
        return;
    }

    // 3. Check Details Header column click / resize (right-click opens View / Sort / Group / Refresh menu)
    float hdrTop = mainRect.top + (IsTabBarVisible() ? 26.0f : 0.0f) + (m_isSearchActive ? 28.0f : 0.0f);
    if (m_viewMode == ViewMode::Details &&
        y >= hdrTop && y <= hdrTop + kDetailsHeaderHeight &&
        x >= mainRect.left && x <= mainRect.right)
    {
        if (rightButton) {
            POINT pt = ClientDipToScreen(x, y);
            ShowContextMenu(pt.x, pt.y, -1);
            return;
        }
        float colW[5];
        GetDetailsColumnWidths(colW);
        float colX = mainRect.left + 6.0f;
        for (int c = 0; c < 5; ++c) {
            if (colW[c] <= 0.5f) continue;      // left out of a narrow list (FitDetailsColumns)
            float colRight = colX + colW[c];
            if (std::abs(x - colRight) <= 5.0f) {
                // In a list too narrow for the stored widths the columns are drawn narrower: the drag starts from
                // what is on screen, so those widths become the stored ones (hidden columns keep theirs)
                for (int k = 0; k < 5; ++k) {
                    if (colW[k] > 0.5f) m_colWidths[k] = colW[k];
                }
                m_resizingCol = c;
                m_resizeStartX = x;
                m_resizeStartWidth = m_colWidths[c];
                SetCapture(m_hwnd);
                return;
            }
            if (c < 4 && x >= colX && x < colRight) {
                SortColumn clickedCol = static_cast<SortColumn>(c);
                if (m_sortCol == clickedCol) {
                    m_sortAsc = !m_sortAsc;
                } else {
                    m_sortCol = clickedCol;
                    m_sortAsc = true;
                }
                ApplyFilterAndSort();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            colX = colRight;
        }
        return;
    }

    // 4. Check Scrollbar click/drag
    D2D1_RECT_F contentRect = GetContentItemsRect();
    if (!rightButton && x >= contentRect.right && x <= mainRect.right && y >= contentRect.top && y <= contentRect.bottom) {
        if (y >= m_ScrollbarThumbRect.top && y <= m_ScrollbarThumbRect.bottom) {
            m_draggingScrollbar = true;
            m_scrollbarDragOffsetY = y - m_ScrollbarThumbRect.top;
            SetCapture(m_hwnd);
        } else {
            float viewH = contentRect.bottom - contentRect.top;
            m_scrollY += (y < m_ScrollbarThumbRect.top) ? -viewH : viewH;
            ClampScrollOffset();
            m_imageCache.BumpViewportGeneration();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    // 5. Main Items Content Area: Hit-test item vs start Rubber-band Box Select
    if (PathUtils::PtInRectF(x, y, contentRect)) {
        if (m_viewMode == ViewMode::Hardware) {
            if (!rightButton) {
                for (const auto& card : m_hwCardHits) {
                    if (PathUtils::PtInRectF(x, y, card.rect)) {
                        if (card.cmdId != 0) {
                            m_hwActionIndex = card.actionIndex;
                            m_hwActionArg = card.actionArg;
                            ExecuteRibbonCommand(card.cmdId);
                        } else if (!card.copyText.empty()) {
                            if (OpenClipboard(m_hwnd)) {
                                EmptyClipboard();
                                size_t bytes = (card.copyText.size() + 1) * sizeof(wchar_t);
                                HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
                                if (hMem) {
                                    void* p = GlobalLock(hMem);
                                    if (p) {
                                        std::memcpy(p, card.copyText.c_str(), bytes);
                                        GlobalUnlock(hMem);
                                        SetClipboardData(CF_UNICODETEXT, hMem);
                                    }
                                }
                                CloseClipboard();
                            }
                            m_statusToast = (m_lang == Lang::PL ? L"\x2713 Skopiowano do schowka: " : L"\x2713 Copied to clipboard: ") + card.label;
                            m_statusToastExpireTick = GetTickCount64() + 2600;
                            InvalidateRect(m_hwnd, nullptr, FALSE);
                        }
                        return;
                    }
                }
            } else {
                const Strings& s = GetStrings(m_lang);
                std::wstring hoveredCopyText, hoveredLabel;
                for (const auto& card : m_hwCardHits) {
                    if (PathUtils::PtInRectF(x, y, card.rect) && !card.copyText.empty()) {
                        hoveredCopyText = card.copyText;
                        hoveredLabel = card.label;
                        break;
                    }
                }
                HMENU hMenu = CreatePopupMenu();
                if (hMenu) {
                    if (!hoveredCopyText.empty()) {
                        AppendMenuW(hMenu, MF_STRING, CMD_CTX_COPY, s.ctxCopy);
                        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                    }
                    AppendMenuW(hMenu, MF_STRING, CMD_CTX_REFRESH, s.ctxRefresh);
                    POINT pt = ClientDipToScreen(x, y);
                    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                    DestroyMenu(hMenu);
                    if (cmd == CMD_CTX_COPY && !hoveredCopyText.empty()) {
                        FileEngine::CopyTextToClipboard(m_hwnd, hoveredCopyText);
                        m_statusToast = (m_lang == Lang::PL ? L"\x2713 Skopiowano do schowka: " : L"\x2713 Copied to clipboard: ") + hoveredLabel;
                        m_statusToastExpireTick = GetTickCount64() + 2600;
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                    } else if (cmd == CMD_CTX_REFRESH) {
                        RefreshFromUser();
                    }
                }
            }
            return;
        }

        if (m_viewMode == ViewMode::PieChart && !rightButton && m_pieCenterRadius > 0.0f) {
            float distCenter = std::hypot(x - m_pieCenterPt.x, y - m_pieCenterPt.y);
            if (distCenter <= m_pieCenterRadius) {
                NavigateUp();
                return;
            }
        }

        bool onItem = false;
        int hitIdx = HitTestItem(x, y, contentRect, &onItem);

        // Check "Operacje" column buttons ([Kosz] / [Przywróć] and [Usuń]) in Details view
        float colW[5] = {};
        if (m_viewMode == ViewMode::Details) GetDetailsColumnWidths(colW);
        if (!rightButton && m_viewMode == ViewMode::Details && hitIdx >= 0 && colW[4] > 0.5f) {
            D2D1_RECT_F rowR = GetItemRect(hitIdx, contentRect);
            float opColX = contentRect.left + 6.0f + colW[0] + colW[1] + colW[2] + colW[3];
            const bool inBin = (m_currentPath == L"RECYCLE_BIN");
            D2D1_RECT_F trashBtn = D2D1::RectF(opColX + (inBin ? 4.0f : 6.0f), rowR.top + 2.0f, opColX + (inBin ? 68.0f : 62.0f), rowR.bottom - 2.0f);
            D2D1_RECT_F permBtn  = D2D1::RectF(opColX + (inBin ? 71.0f : 66.0f), rowR.top + 2.0f, opColX + 124.0f, rowR.bottom - 2.0f);
            if (PathUtils::PtInRectF(x, y, trashBtn)) {
                if (inBin) RestoreRecycleBinItems(false, hitIdx);
                else ConfirmAndDeleteRowItem(hitIdx, false);
                return;
            }
            if (PathUtils::PtInRectF(x, y, permBtn)) {
                ConfirmAndDeleteRowItem(hitIdx, true);
                return;
            }
        }

        // A block nested inside a folder of the treemap / sunburst is not one of this folder's items: it gets a
        // menu of its own. It used to get the menu of the top-level item that holds it, whose Delete would have
        // taken that whole folder away instead of the block that was clicked.
        if (rightButton && hitIdx >= 0 && (m_viewMode == ViewMode::Proportions || m_viewMode == ViewMode::PieChart)) {
            std::wstring blockPath;
            bool blockIsDirectory = false;
            if (NestedChartBlockAt(x, y, blockPath, blockIsDirectory)) {
                POINT pt = ClientDipToScreen(x, y);
                if (!blockPath.empty()) {
                    ShowChartBlockMenu(pt.x, pt.y, blockPath, blockIsDirectory);
                } else {
                    SelectNone();             // a block for several small items: the folder's own menu
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    ShowContextMenu(pt.x, pt.y, -1);
                }
                return;
            }
        }

        if (rightButton) {
            if (hitIdx >= 0) {
                if (!m_items[hitIdx].isSelected) {
                    SelectSingle(hitIdx, true);
                } else {
                    m_focusedIndex = hitIdx;
                }
                // On an item the menu comes when the button is let go (OnMouseUp), as in Windows Explorer: moved
                // away with the button held, the press is a drag with the right button, which ends in a menu of
                // Copy here / Move here / Create shortcuts here (GitHub issue #4)
                if (onItem && !IsVirtualFolder(m_currentPath) && !IsProgramsView()) {
                    m_dragCandidate = true;
                    m_dragWithRightButton = true;
                    m_dragDeferSingleSelect = false;
                    m_dragSourceItemIdx = hitIdx;
                    m_dragStartPt = D2D1::Point2F(x, y);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
            } else if (!ctrlHeld && !shiftHeld) {
                SelectNone();
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
            POINT pt = ClientDipToScreen(x, y);
            ShowContextMenu(pt.x, pt.y, hitIdx);
            return;
        }

        if (hitIdx >= 0 && onItem) {
            m_dragDeferSingleSelect = false;
            if (shiftHeld && m_anchorIndex >= 0) {
                SelectRange(m_anchorIndex, hitIdx, ctrlHeld);
            } else if (ctrlHeld) {
                m_items[hitIdx].isSelected = !m_items[hitIdx].isSelected;
                m_focusedIndex = hitIdx;
                m_anchorIndex = hitIdx;
                SyncMediaPlayerToSelection();
            } else if (m_items[hitIdx].isSelected && GetSelectedCount() > 1) {
                // Keep multi-selection intact if user starts dragging; collapse to single on MouseUp if not dragged
                m_focusedIndex = hitIdx;
                m_dragDeferSingleSelect = true;
            } else {
                SelectSingle(hitIdx, true);
            }
            if (!IsVirtualFolder(m_currentPath) && !IsProgramsView()) {
                m_dragCandidate = true;
                m_dragWithRightButton = false;
                m_dragSourceItemIdx = hitIdx;
                m_dragStartPt = D2D1::Point2F(x, y);
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (m_viewMode != ViewMode::Proportions && m_viewMode != ViewMode::PieChart && m_viewMode != ViewMode::Hardware) {
            if (!ctrlHeld && !shiftHeld) {
                SelectNone();
            }
            m_preBoxSelection.resize(m_items.size());
            for (size_t i = 0; i < m_items.size(); ++i) {
                m_preBoxSelection[i] = m_items[i].isSelected;
            }
            m_isBoxSelecting = true;
            m_boxStartPt = D2D1::Point2F(x, y + m_scrollY);
            m_boxCurrentPt = m_boxStartPt;
            SetCapture(m_hwnd);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void ExplorerApp::OnMouseMove(float x, float y, WPARAM keyFlags) {
    m_mousePt = D2D1::Point2F(x, y);

    // The viewer's side arrows follow the mouse (a click there steps to the previous / next file)
    if (m_viewMode == ViewMode::FullViewer || m_viewerSideHover != 0) {
        const int side = (keyFlags & MK_LBUTTON) ? 0 : ViewerSideForClick(x, y);
        if (side != m_viewerSideHover) {
            m_viewerSideHover = side;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    if (m_draggingMediaVolume) {
        SetMediaVolumeFromX(x);
        return;
    }

    if (m_draggingTreeSplitter) {
        m_treePaneWidth = std::clamp(x, 140.0f, 500.0f);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_draggingGitSplitter) {
        float dockRight = GetGitDockRect().right;
        float leftX = m_showNavPane ? m_treePaneWidth : 0.0f;
        float maxW = std::max(260.0f, dockRight - leftX - 240.0f);
        m_gitDockWidth = std::clamp(dockRight - x, 260.0f, std::min(900.0f, maxW));
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_draggingSplitSplitter) {
        D2D1_RECT_F full = GetFullWorkspaceRect();
        float totalW = std::max(100.0f, full.right - full.left);
        m_splitRatio = std::clamp((x - full.left) / totalW, 0.20f, 0.80f);
        ClampScrollOffset();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_draggingPreviewSplitter) {
        float w = ClientSizeDip().width;
        float leftX = m_showNavPane ? m_treePaneWidth : 0.0f;
        float maxW = std::max(260.0f, w - leftX - 220.0f);
        m_previewPaneWidth = std::clamp(w - x, 260.0f, std::min(1000.0f, maxW));
        ClampScrollOffset();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (PreviewPaneVisible() && m_contentPane.OnMouseMove(x, y, keyFlags)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    if (m_resizingCol >= 0) {
        float delta = x - m_resizeStartX;
        m_colWidths[m_resizingCol] = std::max(55.0f, m_resizeStartWidth + delta);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_draggingScrollbar) {
        D2D1_RECT_F contentRect = GetContentItemsRect();
        float trackH = std::max(1.0f, contentRect.bottom - contentRect.top);
        float thumbH = m_ScrollbarThumbRect.bottom - m_ScrollbarThumbRect.top;
        float scrollableTrack = std::max(1.0f, trackH - thumbH);
        float relThumbTop = std::clamp(y - m_scrollbarDragOffsetY - contentRect.top, 0.0f, scrollableTrack);
        float totalH = GetTotalContentHeight(contentRect);
        float maxScroll = std::max(0.0f, totalH - trackH);
        m_scrollY = (relThumbTop / scrollableTrack) * maxScroll;
        ClampScrollOffset();
        m_imageCache.BumpViewportGeneration();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_viewerCropDrag != kCropGripNone) {
        OnViewerCropMouseMove(x, y);
        return;
    }

    if (m_viewerDraggingPan) {
        // moved more than a twitch: a pan, not a click on a side
        if (m_viewerSidePress != 0 && std::hypot(x - m_viewerSidePressAt.x, y - m_viewerSidePressAt.y) > 4.0f) m_viewerSidePress = 0;
        m_viewerPanX = x - m_viewerDragStart.x;
        m_viewerPanY = y - m_viewerDragStart.y;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // The button a drag of items is done with: the left one, or the right one (which ends in a menu)
    const WPARAM dragButton = m_dragWithRightButton ? MK_RBUTTON : MK_LBUTTON;
    if (m_dragCandidate && (keyFlags & dragButton)) {
        if (std::hypot(x - m_dragStartPt.x, y - m_dragStartPt.y) >= 6.0f) {
            m_dragCandidate = false;
            m_dragDeferSingleSelect = false;
            m_dragPaths = GetSelectedPaths();
            if (!m_dragPaths.empty()) {
                m_isDraggingItems = true;
                SetCapture(m_hwnd);
            }
        }
    }

    if (m_isDraggingItems) {
        if (!(keyFlags & dragButton)) {
            EndItemDrag();
            return;
        }
        // The cursor left the window (the capture still reports it), or it is over another program's window that
        // lies on top of this one - an Android emulator kept in front, any window "always on top", a window moved
        // over this one: the drop is meant for that program (GitHub issue #4: an .apk dropped on the emulator went
        // nowhere). The drag continues as a Windows drag and drop. FTP items are not files Windows can take, so a
        // drag of only those stays inside the window.
        const D2D1_SIZE_F client = ClientSizeDip();
#ifdef E2_WIN32_HAL
        // The Linux build has no drag and drop with other programs yet (no XDND): a drag that overshoots the window's
        // edge stays a drag inside the window instead of being cancelled
        (void)client;
        const bool outside = false;
#else
        POINT cursor = {};
        GetCursorPos(&cursor);
        const HWND under = WindowFromPoint(cursor);
        const bool overOtherWindow = under && GetAncestor(under, GA_ROOT) != m_hwnd;
        const bool outside = (x < 0.0f || y < 0.0f || x >= client.width || y >= client.height) || overOtherWindow;
#endif
        if (outside && std::any_of(m_dragPaths.begin(), m_dragPaths.end(),
                                   [](const std::wstring& p) { return !p.empty() && !FtpClient::IsFtpPath(p) && !RepoBrowser::IsRepoUrl(p) && !IsVirtualFolder(p); })) {
            HandOffItemDrag();
            return;
        }
        m_dragTargetDir = ResolveDropTargetFolder(x, y, &m_dragTargetLabel);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_isBoxSelecting) {
        D2D1_RECT_F contentRect = GetContentItemsRect();
        if (y < contentRect.top + 18.0f) {
            m_scrollY -= 16.0f;
            ClampScrollOffset();
        } else if (y > contentRect.bottom - 18.0f) {
            m_scrollY += 16.0f;
            ClampScrollOffset();
        }

        m_boxCurrentPt = D2D1::Point2F(
            std::clamp(x, contentRect.left, contentRect.right),
            y + m_scrollY);
        UpdateMarqueeSelection((keyFlags & MK_CONTROL) != 0, (keyFlags & MK_SHIFT) != 0);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    D2D1_RECT_F contentRect = GetContentItemsRect();
    int prevHover = m_hoverIndex;
    int prevTreemapHover = m_hoverTreemapHitIndex;
    int prevPieHover = m_hoverPieHitIndex;
    int prevHwHover = m_hoverHwCardIndex;
    m_hoverTreemapHitIndex = -1;
    m_hoverPieHitIndex = -1;
    m_hoverHwCardIndex = -1;

    if (m_viewMode == ViewMode::Proportions) {
        for (int i = static_cast<int>(m_treemapHits.size()) - 1; i >= 0; --i) {
            if (PathUtils::PtInRectF(x, y, m_treemapHits[i].rect)) {
                m_hoverTreemapHitIndex = i;
                break;
            }
        }
        m_hoverIndex = (m_hoverTreemapHitIndex >= 0) ? m_treemapHits[m_hoverTreemapHitIndex].topItemIndex : -1;
    } else if (m_viewMode == ViewMode::PieChart) {
        m_hoverPieHitIndex = FindHoveredPieSectorIndex(x, y, m_pieHits, m_pieCenterPt);
        m_hoverIndex = (m_hoverPieHitIndex >= 0) ? m_pieHits[m_hoverPieHitIndex].topItemIndex : -1;
    } else if (m_viewMode == ViewMode::Hardware) {
        for (int i = static_cast<int>(m_hwCardHits.size()) - 1; i >= 0; --i) {
            if (PathUtils::PtInRectF(x, y, m_hwCardHits[i].rect)) {
                m_hoverHwCardIndex = i;
                break;
            }
        }
        m_hoverIndex = -1;
    } else {
        m_hoverIndex = (m_viewMode == ViewMode::FullViewer) ? -1 : HitTestItem(x, y, contentRect, nullptr);
    }

    int prevRowAction = m_hoverRowActionKind;
    m_hoverRowActionKind = 0;
    float hoverColW[5] = {};
    if (m_viewMode == ViewMode::Details && m_hoverIndex >= 0) GetDetailsColumnWidths(hoverColW);
    if (m_viewMode == ViewMode::Details && m_hoverIndex >= 0 && hoverColW[4] > 0.5f) {
        D2D1_RECT_F rowR = GetItemRect(m_hoverIndex, contentRect);
        float opColX = contentRect.left + 6.0f + hoverColW[0] + hoverColW[1] + hoverColW[2] + hoverColW[3];
        const bool inBin = (m_currentPath == L"RECYCLE_BIN");
        D2D1_RECT_F trashBtn = D2D1::RectF(opColX + (inBin ? 4.0f : 6.0f), rowR.top + 2.0f, opColX + (inBin ? 68.0f : 62.0f), rowR.bottom - 2.0f);
        D2D1_RECT_F permBtn  = D2D1::RectF(opColX + (inBin ? 71.0f : 66.0f), rowR.top + 2.0f, opColX + 124.0f, rowR.bottom - 2.0f);
        if (PathUtils::PtInRectF(x, y, trashBtn)) m_hoverRowActionKind = 1;
        else if (PathUtils::PtInRectF(x, y, permBtn)) m_hoverRowActionKind = 2;
    }

    int prevOtherHover = m_otherPane.hoverIndex;
    int prevOtherRowAction = m_otherPane.hoverRowActionKind;
    if (IsSplitViewActive()) {
        int otherIdx = 1 - m_activePane;
        D2D1_RECT_F otherMain = GetSplitPaneContentMainRect(otherIdx);
        if (PathUtils::PtInRectF(x, y, otherMain)) {
            SwapWithOtherPane();
            m_overrideMainRect = true;
            m_customMainRect = otherMain;
            D2D1_RECT_F otherContent = GetContentItemsRect();
            m_hoverIndex = (m_viewMode == ViewMode::FullViewer || m_viewMode == ViewMode::Hardware) ? -1 : HitTestItem(x, y, otherContent, nullptr);
            m_hoverRowActionKind = 0;
            float otherColW[5] = {};
            if (m_viewMode == ViewMode::Details && m_hoverIndex >= 0) GetDetailsColumnWidths(otherColW);
            if (m_viewMode == ViewMode::Details && m_hoverIndex >= 0 && otherColW[4] > 0.5f) {
                D2D1_RECT_F rowR = GetItemRect(m_hoverIndex, otherContent);
                float opColX = otherContent.left + 6.0f + otherColW[0] + otherColW[1] + otherColW[2] + otherColW[3];
                const bool inBin = (m_currentPath == L"RECYCLE_BIN");
                D2D1_RECT_F trashBtn = D2D1::RectF(opColX + (inBin ? 4.0f : 6.0f), rowR.top + 2.0f, opColX + (inBin ? 68.0f : 62.0f), rowR.bottom - 2.0f);
                D2D1_RECT_F permBtn  = D2D1::RectF(opColX + (inBin ? 71.0f : 66.0f), rowR.top + 2.0f, opColX + 124.0f, rowR.bottom - 2.0f);
                if (PathUtils::PtInRectF(x, y, trashBtn)) m_hoverRowActionKind = 1;
                else if (PathUtils::PtInRectF(x, y, permBtn)) m_hoverRowActionKind = 2;
            }
            m_overrideMainRect = false;
            SwapWithOtherPane();
        } else {
            m_otherPane.hoverIndex = -1;
            m_otherPane.hoverRowActionKind = 0;
        }
    }

    int prevRibbonHover = m_hoverRibbonBtn;
    m_hoverRibbonBtn = 0;
    for (const auto& btn : m_ribbonHits) {
        if (PathUtils::PtInRectF(x, y, btn.rect)) {
            m_hoverRibbonBtn = btn.id;
            break;
        }
    }

    int prevBcPane = m_hoverBreadcrumbPane;
    int prevBcHover = m_hoverBreadcrumbIndex;
    int prevBcArrowHover = m_hoverBreadcrumbArrowIndex;
    m_hoverBreadcrumbPane = -1;
    m_hoverBreadcrumbIndex = -1;
    m_hoverBreadcrumbArrowIndex = -1;
    if (IsSplitViewActive()) {
        for (int paneIdx = 0; paneIdx < 2 && m_hoverBreadcrumbPane < 0; ++paneIdx) {
            const auto& bcs = (paneIdx == m_activePane) ? m_breadcrumbs : m_otherPane.breadcrumbs;
            for (int i = 0; i < static_cast<int>(bcs.size()); ++i) {
                if (PathUtils::PtInRectF(x, y, bcs[i].arrowRect)) {
                    m_hoverBreadcrumbPane = paneIdx;
                    m_hoverBreadcrumbArrowIndex = i;
                    break;
                }
                if (PathUtils::PtInRectF(x, y, bcs[i].hitRect)) {
                    m_hoverBreadcrumbPane = paneIdx;
                    m_hoverBreadcrumbIndex = i;
                    break;
                }
            }
        }
    } else {
        for (int i = 0; i < static_cast<int>(m_breadcrumbs.size()); ++i) {
            if (PathUtils::PtInRectF(x, y, m_breadcrumbs[i].arrowRect)) {
                m_hoverBreadcrumbPane = m_activePane;
                m_hoverBreadcrumbArrowIndex = i;
                break;
            }
            if (PathUtils::PtInRectF(x, y, m_breadcrumbs[i].hitRect)) {
                m_hoverBreadcrumbPane = m_activePane;
                m_hoverBreadcrumbIndex = i;
                break;
            }
        }
    }

    int prevTreeHover = m_hoverTreeIndex;
    m_hoverTreeIndex = -1;
    if (m_showNavPane && x < m_treePaneWidth) {
        for (int i = 0; i < static_cast<int>(m_treeNodes.size()); ++i) {
            if (PathUtils::PtInRectF(x, y, m_treeNodes[i].hitRect)) {
                m_hoverTreeIndex = i;
                break;
            }
        }
    }

    int prevTabHover = m_hoverTabIndex;
    int prevTabCloseHover = m_hoverTabCloseIndex;
    bool prevNewTabHover = m_hoverNewTabBtn;
    m_hoverTabIndex = -1;
    m_hoverTabCloseIndex = -1;
    m_hoverNewTabBtn = false;
    if (IsTabBarVisible()) {
        for (const auto& th : m_tabHits) {
            if (th.isNewTabBtn && PathUtils::PtInRectF(x, y, th.tabRect)) {
                m_hoverNewTabBtn = true;
                break;
            }
            if (!th.isNewTabBtn && PathUtils::PtInRectF(x, y, th.closeRect)) {
                m_hoverTabCloseIndex = th.tabIndex;
                m_hoverTabIndex = th.tabIndex;
                break;
            }
            if (!th.isNewTabBtn && PathUtils::PtInRectF(x, y, th.tabRect)) {
                m_hoverTabIndex = th.tabIndex;
                break;
            }
        }
    }

    if (prevHover != m_hoverIndex ||
        prevOtherHover != m_otherPane.hoverIndex ||
        prevOtherRowAction != m_otherPane.hoverRowActionKind ||
        prevTreemapHover != m_hoverTreemapHitIndex ||
        prevPieHover != m_hoverPieHitIndex ||
        prevHwHover != m_hoverHwCardIndex ||
        prevRowAction != m_hoverRowActionKind ||
        prevRibbonHover != m_hoverRibbonBtn ||
        prevTreeHover != m_hoverTreeIndex ||
        prevBcPane != m_hoverBreadcrumbPane ||
        prevBcHover != m_hoverBreadcrumbIndex ||
        prevBcArrowHover != m_hoverBreadcrumbArrowIndex ||
        prevTabHover != m_hoverTabIndex ||
        prevTabCloseHover != m_hoverTabCloseIndex ||
        prevNewTabHover != m_hoverNewTabBtn ||
        (m_viewMode == ViewMode::Hardware) ||
        (GitDockVisible() && PathUtils::PtInRectF(x, y, GetGitDockRect())) ||
        (m_viewMode == ViewMode::Proportions && m_hoverTreemapHitIndex >= 0) ||
        (m_viewMode == ViewMode::PieChart && (m_hoverPieHitIndex >= 0 || m_pieCenterRadius > 0.0f))) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ExplorerApp::OnMouseUp(float x, float y, bool rightButton, WPARAM keyFlags) {
    // A right-button press on an item that did not become a drag: the item's menu, which the press left for now
    if (rightButton && m_dragCandidate && m_dragWithRightButton) {
        // (the folder may have been read again in between: no item any more gives the folder's own menu)
        const int idx = (m_dragSourceItemIdx < static_cast<int>(m_items.size())) ? m_dragSourceItemIdx : -1;
        m_dragCandidate = false;
        m_dragWithRightButton = false;
        m_dragSourceItemIdx = -1;
        const POINT pt = ClientDipToScreen(x, y);
        ShowContextMenu(pt.x, pt.y, idx);
        return;
    }
    if (m_isDraggingItems && rightButton != m_dragWithRightButton) return;    // the other button: the drag goes on

    if (m_dragDeferSingleSelect && !m_isDraggingItems && m_dragSourceItemIdx >= 0 && m_dragSourceItemIdx < static_cast<int>(m_items.size())) {
        SelectSingle(m_dragSourceItemIdx, true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    m_dragCandidate = false;
    m_dragDeferSingleSelect = false;
    m_dragSourceItemIdx = -1;

    if (m_isDraggingItems) {
        const std::vector<std::wstring> dropPaths = m_dragPaths;
        const std::wstring dropTarget = ResolveDropTargetFolder(x, y, nullptr);
        const bool withRightButton = m_dragWithRightButton;
        EndItemDrag();
        if (!dropPaths.empty() && !dropTarget.empty()) {
            if (withRightButton) {
                ShowDropMenu(dropPaths, dropTarget, ClientDipToScreen(x, y));
            } else {
                bool forceCopy = (keyFlags & MK_CONTROL) != 0 || (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool forceMove = (keyFlags & MK_SHIFT) != 0 || (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                ExecuteDropFiles(dropPaths, dropTarget, forceCopy, forceMove);
            }
        }
        return;
    }

    if (m_draggingMediaVolume) {
        m_draggingMediaVolume = false;
        ReleaseCapture();
        SaveUiSettings();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_viewerCropDrag != kCropGripNone) {
        m_viewerCropDrag = kCropGripNone;
        ReleaseCapture();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    bool contentUp = m_contentPane.OnMouseUp();
    if (m_draggingTreeSplitter || m_draggingGitSplitter || m_draggingSplitSplitter || m_draggingPreviewSplitter || m_resizingCol >= 0 || m_draggingScrollbar || m_viewerDraggingPan || m_isBoxSelecting || contentUp) {
        if (m_draggingTreeSplitter || m_draggingGitSplitter || m_draggingSplitSplitter || m_draggingPreviewSplitter || m_resizingCol >= 0) SaveUiSettings();
        // A press on a side of the viewer's picture that did not move: the previous / next file
        const int sideStep = (m_viewerDraggingPan && !rightButton) ? m_viewerSidePress : 0;
        const bool boxSelectEnded = m_isBoxSelecting;
        m_draggingTreeSplitter = false;
        m_draggingGitSplitter = false;
        m_draggingSplitSplitter = false;
        m_draggingPreviewSplitter = false;
        m_resizingCol = -1;
        m_draggingScrollbar = false;
        m_viewerDraggingPan = false;
        m_viewerSidePress = 0;
        m_isBoxSelecting = false;
        ReleaseCapture();
        if (boxSelectEnded) SyncMediaPlayerToSelection();   // the pane follows what the frame selected
        InvalidateRect(m_hwnd, nullptr, FALSE);
        if (sideStep != 0) StepViewerImage(sideStep);
    } else if (GetCapture() == m_hwnd) {
        ReleaseCapture();
    }
}

void ExplorerApp::OnMouseDoubleClick(float x, float y, WPARAM keyFlags) {
    // Forward double-clicks inside the Right-Side Preview Pane directly to OnMouseDown
    // so ArchiveExplorer and Folder Sub-Explorer receive the 2nd click of WM_LBUTTONDBLCLK!
    if (PreviewPaneVisible() && PathUtils::PtInRectF(x, y, GetPreviewPaneRect())) {
        OnMouseDown(x, y, false, keyFlags);
        return;
    }

    // Double-clicking a node in the Left Navigation Tree expands/collapses its subfolders!
    D2D1_RECT_F fullRect = GetFullWorkspaceRect();
    if (!m_isFullScreen && m_showNavPane && x < m_treePaneWidth && y >= fullRect.top && y <= fullRect.bottom) {
        for (int i = 0; i < static_cast<int>(m_treeNodes.size()); ++i) {
            if (PathUtils::PtInRectF(x, y, m_treeNodes[i].hitRect)) {
                ToggleTreeNodeExpand(i);
                return;
            }
        }
    }

    if (IsSplitViewActive()) {
        int otherIdx = 1 - m_activePane;
        if (PathUtils::PtInRectF(x, y, GetSplitPaneOuterRect(otherIdx))) {
            SetActivePane(otherIdx);
        }
    }

    D2D1_RECT_F mainRect = GetMainViewRect();

    if (m_viewMode == ViewMode::FullViewer) {
        // The second click on a transport control (volume, mute, seek bar, play) is a click like the first one
        if (m_mediaPlayer.HasMedia()) {
            bool onControl = PathUtils::PtInRectF(x, y, m_mediaVolumeBarRect) || PathUtils::PtInRectF(x, y, m_mediaSeekBarRect);
            for (const auto& btn : m_ribbonHits) {
                if ((btn.id == CMD_MEDIA_MUTE || btn.id == CMD_MEDIA_PLAY_PAUSE || btn.id == CMD_MEDIA_OPEN_EXTERNAL ||
                     btn.id == CMD_MEDIA_CONVERT || btn.id == CMD_MEDIA_CONVERT_CANCEL) &&
                    PathUtils::PtInRectF(x, y, btn.rect)) onControl = true;
            }
            if (onControl) {
                OnMouseDown(x, y, false, keyFlags);
                return;
            }
        }
        float canvasBottom = m_isFullScreen ? mainRect.bottom : (mainRect.bottom - kFilmstripHeight);
        if (x >= mainRect.left && x <= mainRect.right && y >= mainRect.top && y < canvasBottom) {
            if (IsViewerCropping()) {
                OnMouseDown(x, y, false, keyFlags);     // the second press of a double click is a press on the crop frame
                return;
            }
            if (ViewerSideForClick(x, y) != 0) {
                OnMouseDown(x, y, false, keyFlags);     // quick clicks on a side step once more each, no full screen
                return;
            }
            ToggleFullScreen();
            return;
        }
    }

    if (m_viewMode == ViewMode::Proportions) {
        for (int i = static_cast<int>(m_treemapHits.size()) - 1; i >= 0; --i) {
            if (PathUtils::PtInRectF(x, y, m_treemapHits[i].rect)) {
                const TreemapHitNode hitCopy = m_treemapHits[i];
                if (hitCopy.isDirectory && !hitCopy.fullPath.empty()) {
                    NavigateTo(hitCopy.fullPath, true);
                    return;
                }
                if (hitCopy.depth > 0 && !hitCopy.isDirectory && !hitCopy.fullPath.empty()) {
                    std::wstring parentDir = PathUtils::GetParentPath(hitCopy.fullPath);
                    if (!parentDir.empty()) {
                        NavigateTo(parentDir, true, PathUtils::GetFileName(hitCopy.fullPath));
                        return;
                    }
                }
                if (hitCopy.topItemIndex >= 0 && hitCopy.topItemIndex < static_cast<int>(m_items.size())) {
                    SelectSingle(hitCopy.topItemIndex, true);
                    ActivateFocusedOrSelectedItem();
                    return;
                }
            }
        }
        return;
    }

    if (m_viewMode == ViewMode::PieChart) {
        int sIdx = FindHoveredPieSectorIndex(x, y, m_pieHits, m_pieCenterPt);
        if (sIdx >= 0 && sIdx < static_cast<int>(m_pieHits.size())) {
            const PieSectorHitNode hitCopy = m_pieHits[sIdx];
            if (hitCopy.isDirectory && !hitCopy.fullPath.empty()) {
                NavigateTo(hitCopy.fullPath, true);
                return;
            }
            if (hitCopy.depth > 0 && !hitCopy.isDirectory && !hitCopy.fullPath.empty()) {
                std::wstring parentDir = PathUtils::GetParentPath(hitCopy.fullPath);
                if (!parentDir.empty()) {
                    NavigateTo(parentDir, true, PathUtils::GetFileName(hitCopy.fullPath));
                    return;
                }
            }
            if (hitCopy.topItemIndex >= 0 && hitCopy.topItemIndex < static_cast<int>(m_items.size())) {
                SelectSingle(hitCopy.topItemIndex, true);
                ActivateFocusedOrSelectedItem();
                return;
            }
        }
        return;
    }

    D2D1_RECT_F contentRect = GetContentItemsRect();
    bool onItem = false;
    int hitIdx = HitTestItem(x, y, contentRect, &onItem);
    if (hitIdx >= 0 && onItem) {
        SelectSingle(hitIdx, true);
        ActivateFocusedOrSelectedItem();
    }
}

void ExplorerApp::OnMouseWheel(short delta, float x, float y, WPARAM keyFlags) {
    bool ctrlHeld = (keyFlags & MK_CONTROL) != 0;
    int steps = delta / WHEEL_DELTA;
    if (steps == 0) steps = (delta > 0) ? 1 : -1;

    // Over a ribbon that is wider than the window, the wheel scrolls it sideways
    if (!m_isFullScreen && !m_ribbonCollapsed && y >= kRibbonTabsHeight && y < kRibbonTabsHeight + kRibbonBodyHeight) {
        const float maxScroll = std::max(0.0f, m_ribbonContentW - ClientSizeDip().width);
        if (maxScroll > 0.0f) {
            m_ribbonScrollX = std::clamp(m_ribbonScrollX - steps * 80.0f, 0.0f, maxScroll);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    // Over the volume control of a transport bar (full viewer or preview pane) the wheel changes the volume
    if (m_mediaPlayer.HasMedia() && (m_viewMode == ViewMode::FullViewer || PreviewPaneVisible()) &&
        m_mediaVolumeBarRect.right > m_mediaVolumeBarRect.left &&
        x >= m_mediaVolumeBarRect.left - 30.0f && x <= m_mediaVolumeBarRect.right + 6.0f &&
        y >= m_mediaVolumeBarRect.top - 8.0f && y <= m_mediaVolumeBarRect.bottom + 8.0f) {
        NudgeMediaVolume(steps);
        return;
    }

    // If cursor is over the Right-Side File Content Pane (Hex / 3D), scroll or zoom it!
    if (PreviewPaneVisible() && m_contentPane.OnMouseWheel(delta, x, y)) {
        EnsureWorkAnimTimerState();     // a PDF page turned by the wheel is drawn in the background
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // Over a video or a sound file playing in the preview pane the wheel moves through it, as in the full viewer
    // (it used to scroll the file list next to the pane)
    if (PreviewPaneVisible() && m_mediaPlayer.HasMedia() && PathUtils::PtInRectF(x, y, GetPreviewPaneRect())) {
        SeekMediaBy(steps * 5.0);
        return;
    }

    // If cursor is over the Left Navigation Tree, scroll the tree pane!
    D2D1_RECT_F fullRect = GetFullWorkspaceRect();
    D2D1_RECT_F mainRect = GetMainViewRect();
    if (GitDockVisible() && PathUtils::PtInRectF(x, y, GetGitDockRect())) {
        m_gitScrollY = std::clamp(m_gitScrollY - steps * 66.0f, 0.0f, m_gitMaxScrollY);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!m_isFullScreen && m_showNavPane && x < m_treePaneWidth && y >= fullRect.top && y <= fullRect.bottom) {
        float maxTreeScroll = std::max(0.0f, static_cast<float>(m_treeNodes.size()) * 26.0f - (fullRect.bottom - fullRect.top) + 16.0f);
        m_treeScrollY = std::clamp(m_treeScrollY - steps * 52.0f, 0.0f, maxTreeScroll);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (m_viewMode == ViewMode::Hardware && !ctrlHeld) {
        m_hwScrollY = std::clamp(m_hwScrollY - steps * 88.0f, 0.0f, m_hwMaxScrollY);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // Ctrl + MouseWheel ALWAYS cycles between View Modes!
    if (ctrlHeld) {
        int cur = static_cast<int>(m_viewMode);
        int next = std::clamp(cur + (steps > 0 ? 1 : -1), 0, static_cast<int>(ViewMode::FullViewer));
        if (next != cur) {
            m_viewMode = static_cast<ViewMode>(next);
            if (m_viewMode != ViewMode::FullViewer && m_viewMode != ViewMode::Hardware) {
                m_lastNonViewerMode = m_viewMode;
            } else if (m_viewMode == ViewMode::FullViewer && m_focusedIndex < 0 && !m_items.empty()) {
                SelectSingle(0, true);
            } else if (m_viewMode == ViewMode::Hardware) {
                m_hwInspector.InitializeStaticInventory();
                EnsureWorkAnimTimerState();
            }
            if ((m_viewMode == ViewMode::Proportions || m_viewMode == ViewMode::PieChart) && m_currentPath != L"THIS_PC") {
                m_fileEngine.RequestFolderSizes(m_items, false);
                EnsureWorkAnimTimerState();
            }
            ClampScrollOffset();
            EnsureItemVisible(m_focusedIndex);
            m_imageCache.BumpViewportGeneration();
            SyncMediaPlayerToSelection();

            const Strings& s = GetStrings(m_lang);
            const wchar_t* modeNames[] = {
                s.viewDetails, s.viewList, s.viewSmall, s.viewMedium,
                s.viewLarge, s.viewExtraLarge, s.viewJumbo, s.viewProportions,
                s.viewPieChart, s.tabHardware, s.viewFullViewer
            };
            m_statusToast = std::wstring(m_lang == Lang::PL ? L"Widok: " : L"View: ") + modeNames[next];
            m_statusToastExpireTick = GetTickCount64() + 2200;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    if (m_viewMode == ViewMode::FullViewer) {
        if (!m_isFullScreen && y >= mainRect.bottom - kFilmstripHeight) {
            m_filmstripScrollX -= steps * 140.0f;
            float maxScrollX = std::max(0.0f, static_cast<float>(m_items.size()) * 74.0f - (mainRect.right - mainRect.left) + 20.0f);
            m_filmstripScrollX = std::clamp(m_filmstripScrollX, 0.0f, maxScrollX);
        } else if (m_mediaPlayer.HasMedia() && (keyFlags & MK_SHIFT) == 0) {
            // A video or a sound file: the wheel moves through it, 5 seconds a notch (towards the end when the wheel
            // is turned away from the user, as in most players). Shift + wheel still zooms the picture.
            SeekMediaBy(steps * 5.0);
            return;
        } else if (IsViewerCropping()) {
            return;     // the picture stays fitted to the window while the crop frame is on it
        } else {
            m_viewerActualPixels = false;
            float factor = (steps > 0) ? 1.2f : (1.0f / 1.2f);
            m_viewerZoom = std::clamp(m_viewerZoom * factor, 0.15f, 16.0f);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    float scrollStep = (m_viewMode == ViewMode::Details || m_viewMode == ViewMode::List) ? (kDetailsRowHeight * 3.0f) : 96.0f;
    if (IsSplitViewActive() && PathUtils::PtInRectF(x, y, GetSplitPaneOuterRect(1 - m_activePane))) {
        int otherIdx = 1 - m_activePane;
        SwapWithOtherPane();
        m_overrideMainRect = true;
        m_customMainRect = GetSplitPaneContentMainRect(otherIdx);
        m_scrollY -= steps * scrollStep;
        ClampScrollOffset();
        m_overrideMainRect = false;
        SwapWithOtherPane();
        m_imageCache.BumpViewportGeneration();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_scrollY -= steps * scrollStep;
    ClampScrollOffset();
    m_imageCache.BumpViewportGeneration();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::OnKeyDown(WPARAM vk) {
    bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;

    if (vk == VK_TAB && ctrl && !alt) {
        if (!m_tabs.empty()) {
            int n = static_cast<int>(m_tabs.size());
            int nextTab = shift ? ((m_activeTab - 1 + n) % n) : ((m_activeTab + 1) % n);
            SwitchToTab(nextTab);
        }
        return;
    }

    if (vk == VK_TAB && !ctrl && !alt && IsSplitViewActive()) {
        SetActivePane(1 - m_activePane);
        return;
    }

    if (vk == VK_F11) {
        ToggleFullScreen();
        return;
    }
    if (vk == VK_ESCAPE) {
        if (m_isDraggingItems) {
            EndItemDrag();
            return;
        }
        if (IsViewerCropping()) {
            EndViewerCrop(false, false);        // Esc gives up the crop frame first; the viewer stays
            return;
        }
        if (m_isFullScreen) {
            ToggleFullScreen();
            return;
        }
        if (m_viewMode == ViewMode::FullViewer) {
            m_mediaPlayer.CloseMedia();
            KillTimer(m_hwnd, ID_TIMER_MEDIA);
            m_viewMode = m_lastNonViewerMode;
            EnsureItemVisible(m_focusedIndex);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        CancelInlineEdits();
        return;
    }

    if (alt) {
        if (vk == VK_LEFT) { NavigateBack(); return; }
        if (vk == VK_RIGHT) { NavigateForward(); return; }
        if (vk == VK_UP) { NavigateUp(); return; }
        if (vk == VK_RETURN) {
            auto paths = GetSelectedPaths();
            if (!paths.empty()) ShowSelectionProperties(paths);
            return;
        }
        if (vk == 'D') {
            BeginPaneAddressEdit(m_activePane);
            return;
        }
    }

    if (ctrl) {
        if (vk == 'A') { SelectAll(); return; }
        if (vk == 'Z') { PerformUndoDelete(); return; }
        if (vk == 'C') {
            if (shift) CopySelectedPaths();
            else CopySelected(false);
            return;
        }
        if (vk == 'X') { CopySelected(true); return; }
        if (vk == 'V') { PasteIntoCurrent(); return; }
        if (vk == 'N' && shift) { CreateNewFolderAction(); return; }
        if (vk == 'L') {
            BeginPaneAddressEdit(m_activePane);
            return;
        }
        if (vk == 'F') {
            OnMouseDown(m_searchBarRect.left + 10.0f, m_searchBarRect.top + 5.0f, false, 0);
            return;
        }
        if (vk == 'R') { RefreshFromUser(); return; }
        if (vk == 'T') { CreateNewTab(L"", true); return; }
        if (vk == 'W') { CloseTab(m_activeTab); return; }
        if (vk == 'M') { ExecuteRibbonCommand(CMD_BATCH_RENAME); return; }
        // The player in the full viewer: Ctrl + Left / Right move 5 seconds, Ctrl + Up / Down change the volume
        if (m_viewMode == ViewMode::FullViewer && m_mediaPlayer.HasMedia()) {
            if (vk == VK_LEFT)  { SeekMediaBy(-5.0); return; }
            if (vk == VK_RIGHT) { SeekMediaBy(5.0); return; }
            if (vk == VK_UP)    { NudgeMediaVolume(1); return; }
            if (vk == VK_DOWN)  { NudgeMediaVolume(-1); return; }
        }
        // UI scale: Ctrl + Plus / Minus one step, Ctrl + 0 back to 100%
        if (vk == VK_OEM_PLUS || vk == VK_ADD)       { ExecuteRibbonCommand(CMD_UI_SCALE_UP); return; }
        if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) { ExecuteRibbonCommand(CMD_UI_SCALE_DOWN); return; }
        if (vk == '0' || vk == VK_NUMPAD0)           { SetUiScale(100); return; }
    }

    if (vk == VK_F2) { StartInlineRename(); return; }
    if (vk == VK_F3) { OnMouseDown(m_searchBarRect.left + 10.0f, m_searchBarRect.top + 5.0f, false, 0); return; }
    if (vk == VK_F4) { BeginPaneAddressEdit(m_activePane); return; }
    if (vk == VK_F5) { RefreshFromUser(); return; }
    if (vk == VK_BACK) { NavigateBack(); return; }
    if (vk == VK_DELETE) { DeleteSelectedItems(shift); return; }
    if (vk == VK_RETURN && IsViewerCropping()) { EndViewerCrop(true, false); return; }      // Enter saves the crop
    if (vk == VK_SPACE) { ToggleFullViewerMode(); return; }
    if (vk == VK_RETURN) { ActivateFocusedOrSelectedItem(); return; }

    if (m_viewMode == ViewMode::FullViewer) {
        if (vk == 'K' || vk == 'P') {
            if (m_mediaPlayer.HasMedia()) {
                m_mediaPlayer.TogglePlayPause();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        if (vk == 'M' && m_mediaPlayer.HasMedia()) { ExecuteRibbonCommand(CMD_MEDIA_MUTE); return; }
        if (vk == '0' || vk == VK_NUMPAD0) { ResetViewerZoom(); return; }
        if (vk == '1' || vk == VK_NUMPAD1) { SetViewerZoom100(); return; }
        // Page Up and Page Down turn the pages of a picture file that has several, then go on to the next file
        if (vk == VK_PRIOR && StepViewerPage(-1)) return;
        if (vk == VK_NEXT && StepViewerPage(1)) return;
        if (vk == VK_LEFT || vk == VK_UP || vk == VK_PRIOR) { StepViewerImage(-1); return; }
        if (vk == VK_RIGHT || vk == VK_DOWN || vk == VK_NEXT) { StepViewerImage(1); return; }
        if (vk == VK_HOME && !m_items.empty()) { SelectSingle(0, true); ResetViewerZoom(); EnsureItemVisible(0); InvalidateRect(m_hwnd, nullptr, FALSE); return; }
        if (vk == VK_END && !m_items.empty()) { int last = static_cast<int>(m_items.size()) - 1; SelectSingle(last, true); ResetViewerZoom(); EnsureItemVisible(last); InvalidateRect(m_hwnd, nullptr, FALSE); return; }
        return;
    }

    if (m_items.empty()) return;

    D2D1_RECT_F contentRect = GetContentItemsRect();
    float cellW = 0, cellH = 0, iconSize = 0;
    int cols = 1;
    if (m_viewMode != ViewMode::Details) {
        GetGridMetrics(contentRect, cellW, cellH, iconSize, cols);
    }

    int cur = (m_focusedIndex >= 0) ? m_focusedIndex : 0;
    int target = cur;

    switch (vk) {
    case VK_UP:    target = cur - cols; break;
    case VK_DOWN:  target = cur + cols; break;
    case VK_LEFT:  target = cur - 1; break;
    case VK_RIGHT: target = cur + 1; break;
    case VK_HOME:  target = 0; break;
    case VK_END:   target = static_cast<int>(m_items.size()) - 1; break;
    case VK_PRIOR: {
        int pageRows = std::max(1, static_cast<int>((contentRect.bottom - contentRect.top) / (m_viewMode == ViewMode::Details ? kDetailsRowHeight : cellH)));
        target = cur - pageRows * cols;
        break;
    }
    case VK_NEXT: {
        int pageRows = std::max(1, static_cast<int>((contentRect.bottom - contentRect.top) / (m_viewMode == ViewMode::Details ? kDetailsRowHeight : cellH)));
        target = cur + pageRows * cols;
        break;
    }
    default:
        return;
    }

    target = std::clamp(target, 0, static_cast<int>(m_items.size()) - 1);
    if (shift) {
        if (m_anchorIndex < 0) m_anchorIndex = cur;
        SelectRange(m_anchorIndex, target, false);
    } else if (ctrl) {
        m_focusedIndex = target;
    } else {
        SelectSingle(target, true);
    }
    EnsureItemVisible(target);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::OnChar(wchar_t ch) {
    if (ch < 32 || m_viewMode == ViewMode::FullViewer) return;
    if ((GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)) return;

    ULONGLONG now = GetTickCount64();
    if (now - m_lastTypeAheadTick > 900) {
        m_typeAheadBuf.clear();
    }
    m_lastTypeAheadTick = now;
    m_typeAheadBuf.push_back(static_cast<wchar_t>(towlower(ch)));

    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        std::wstring lowName = PathUtils::ToLower(m_items[i].name);
        if (lowName.rfind(m_typeAheadBuf, 0) == 0) {
            SelectSingle(i, true);
            EnsureItemVisible(i);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            break;
        }
    }
}

static bool PromptCustomInputDialog(
    HWND owner,
    HINSTANCE hInst,
    HFONT hFont,
    const wchar_t* title,
    const wchar_t* promptText,
    const wchar_t* initialVal,
    bool pl,
    std::wstring& outVal);

void ExplorerApp::ExecuteRibbonCommand(int cmdId) {
    switch (cmdId) {
    case CMD_TAB_FILE:
        m_activeRibbonTab = RibbonTab::File;
        m_ribbonCollapsed = false;
        // As Home, Share, View and Search do: coming from a tool tab (Log, Monitoring, LAN...) the files are shown
        // again. Without this the window fell back to the hardware view, which no click had asked for.
        if (m_viewMode == ViewMode::Hardware) m_viewMode = m_lastNonViewerMode;
        break;
    case CMD_TAB_HOME:
        m_activeRibbonTab = RibbonTab::Home;
        m_ribbonCollapsed = false;
        if (m_viewMode == ViewMode::Hardware) m_viewMode = m_lastNonViewerMode;
        break;
    case CMD_TAB_SHARE:
        m_activeRibbonTab = RibbonTab::Share;
        m_ribbonCollapsed = false;
        if (m_viewMode == ViewMode::Hardware) m_viewMode = m_lastNonViewerMode;
        break;
    case CMD_TAB_VIEW:
        m_activeRibbonTab = RibbonTab::View;
        m_ribbonCollapsed = false;
        if (m_viewMode == ViewMode::Hardware) m_viewMode = m_lastNonViewerMode;
        break;
    case CMD_TAB_SEARCH:
        m_activeRibbonTab = RibbonTab::Search;
        m_ribbonCollapsed = false;
        if (m_viewMode == ViewMode::Hardware) m_viewMode = m_lastNonViewerMode;
        break;
    case CMD_TAB_HARDWARE:
        m_activeRibbonTab = RibbonTab::Hardware;
        m_ribbonCollapsed = false;
        m_hwInspector.InitializeStaticInventory();
        m_viewMode = ViewMode::Hardware;
        EnsureWorkAnimTimerState();
        break;
    case CMD_TAB_SETTINGS:
        m_activeRibbonTab = RibbonTab::Settings;
        m_ribbonCollapsed = false;
        if (m_viewMode == ViewMode::Hardware) m_viewMode = m_lastNonViewerMode;
        break;
    case CMD_TOGGLE_LANG:
        SetLanguage(m_lang == Lang::PL ? Lang::EN : Lang::PL);
        break;
    case CMD_LANG_SET_PL:
        SetLanguage(Lang::PL);
        break;
    case CMD_LANG_SET_EN:
        SetLanguage(Lang::EN);
        break;
    case CMD_TOGGLE_IMAGES_EXTERNAL:
        m_openImagesExternally = !m_openImagesExternally;
        m_statusToast = m_openImagesExternally
            ? (m_lang == Lang::PL ? L"\x2713 Obrazy otwierają się w domyślnym programie systemu (wbudowany podgląd: menu kontekstowe lub Spacja)"
                                  : L"\x2713 Pictures open in the system's default program (built-in viewer: context menu or Space)")
            : (m_lang == Lang::PL ? L"\x2713 Obrazy otwierają się we wbudowanym podglądzie"
                                  : L"\x2713 Pictures open in the built-in viewer");
        m_statusToastExpireTick = GetTickCount64() + 4500;
        SaveUiSettings();
        break;
    case CMD_TOGGLE_CONFIRM_DELETE:
        m_confirmDelete = !m_confirmDelete;
        m_statusToast = m_confirmDelete
            ? (m_lang == Lang::PL ? L"\x2713 Przed usunięciem Explorer2 zapyta o potwierdzenie"
                                  : L"\x2713 Explorer2 will ask before it deletes")
            : (m_lang == Lang::PL ? L"\x2713 Usuwanie bez pytania o potwierdzenie"
                                  : L"\x2713 Deleting without asking for confirmation");
        m_statusToastExpireTick = GetTickCount64() + 4000;
        SaveUiSettings();
        break;
    case CMD_RIBBON_TABS_MENU:
        ShowRibbonTabsMenu();
        return;
    case CMD_TOGGLE_RIBBON:
        m_ribbonCollapsed = !m_ribbonCollapsed;
        SaveUiSettings();
        ClampScrollOffset();
        break;
    case CMD_RIBBON_SCROLL_LEFT:
    case CMD_RIBBON_SCROLL_RIGHT: {
        // The arrows at the ends of a ribbon wider than the window move it by most of the window's width
        const float bodyW = ClientSizeDip().width;
        const float step = std::max(120.0f, bodyW * 0.6f);
        const float maxScroll = std::max(0.0f, m_ribbonContentW - bodyW);
        m_ribbonScrollX = std::clamp(m_ribbonScrollX + (cmdId == CMD_RIBBON_SCROLL_LEFT ? -step : step), 0.0f, maxScroll);
        break;
    }
    case CMD_TAB_NEW:
        CreateNewTab(L"", true);
        break;
    case CMD_TAB_CLOSE:
        CloseTab(m_activeTab);
        break;
    case CMD_TAB_NEXT:
        if (!m_tabs.empty()) SwitchToTab((m_activeTab + 1) % static_cast<int>(m_tabs.size()));
        break;
    case CMD_TAB_PREV:
        if (!m_tabs.empty()) {
            int n = static_cast<int>(m_tabs.size());
            SwitchToTab((m_activeTab - 1 + n) % n);
        }
        break;
    case CMD_VIEWER_COMPARE:
        m_viewerCompareMode = !m_viewerCompareMode;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;
    case CMD_VIEWER_HISTOGRAM:
        m_viewerShowHistogram = !m_viewerShowHistogram;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;
    case CMD_VIEWER_SLIDESHOW:
        m_viewerSlideshow = !m_viewerSlideshow;
        if (m_viewerSlideshow) {
            SetTimer(m_hwnd, ID_TIMER_SLIDESHOW, 3500, nullptr);
        } else {
            KillTimer(m_hwnd, ID_TIMER_SLIDESHOW);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        break;

    case CMD_PIN_QUICK: {
        auto paths = GetSelectedPaths();
        if (!paths.empty() && !IsVirtualFolder(m_currentPath) && (GetFileAttributesW(paths[0].c_str()) & FILE_ATTRIBUTE_DIRECTORY)) {
            PinFolderToQuickAccess(paths[0]);
        } else if (!m_currentPath.empty() && !IsVirtualFolder(m_currentPath)) {
            PinFolderToQuickAccess(m_currentPath);
        }
        break;
    }
    case CMD_COPY:          CopySelected(false); break;
    case CMD_CUT:           CopySelected(true); break;
    case CMD_PASTE:         PasteIntoCurrent(); break;
    case CMD_COPY_PATH:     CopySelectedPaths(); break;
    case CMD_PASTE_SHORTCUT: {
        if (m_currentPath.empty() || IsVirtualFolder(m_currentPath)) break;
        if (OpenClipboard(m_hwnd)) {
            HDROP hDrop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
            if (hDrop) {
                UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                for (UINT i = 0; i < count; ++i) {
                    UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                    std::wstring src(len, L'\0');
                    DragQueryFileW(hDrop, i, src.data(), len + 1);
                    CreateShortcutIn(m_currentPath, src);
                }
            }
            CloseClipboard();
            RefreshCurrentFolder();
        }
        break;
    }
    case CMD_MOVE_TO:
    case CMD_COPY_TO: {
        auto paths = GetSelectedPaths();
        if (paths.empty()) break;
        wchar_t displayName[MAX_PATH] = {};
        BROWSEINFOW bi = {};
        bi.hwndOwner = m_hwnd;
        bi.pszDisplayName = displayName;
        bi.lpszTitle = (cmdId == CMD_MOVE_TO)
            ? (m_lang == Lang::PL ? L"Wybierz folder docelowy (Przenieś do):" : L"Select destination folder (Move to):")
            : (m_lang == Lang::PL ? L"Wybierz folder docelowy (Kopiuj do):" : L"Select destination folder (Copy to):");
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t destFolder[MAX_PATH] = {};
            if (SHGetPathFromIDListW(pidl, destFolder) && destFolder[0]) {
                StartManagedTransfer(paths, destFolder, cmdId == CMD_MOVE_TO, false);
            }
            CoTaskMemFree(pidl);
        }
        break;
    }
    case CMD_DELETE_MAIN:   DeleteSelectedItems(false); break; // Kosz
    case CMD_DELETE_PERM:   DeleteSelectedItems(true);  break; // Usuń (trwale)
    case CMD_DELETE_DROPDOWN: {
        for (const auto& btn : m_ribbonHits) {
            if (btn.id == CMD_DELETE_DROPDOWN) {
                POINT pt = ClientDipToScreen(btn.rect.left, btn.rect.bottom);
                ShowDeleteDropdownMenu(pt.x, pt.y);
                return;
            }
        }
        break;
    }
    case CMD_RENAME:        StartInlineRename(); break;
    case CMD_NEW_FOLDER:    CreateNewFolderAction(); break;
    case CMD_NEW_ITEM: {
        if (m_currentPath.empty() || IsVirtualFolder(m_currentPath) || RefuseReadOnlyFolder(m_currentPath)) break;
        std::wstring created;
        std::wstring base = (m_lang == Lang::PL) ? L"Nowy dokument tekstowy" : L"New Text Document";
        if (ShellMenuEmulator::CreateNewEmptyFile(m_currentPath, base, L".txt", created)) {
            RefreshCurrentFolder(created);
            StartInlineRename();
        }
        break;
    }
    case CMD_PROPERTIES: {
        auto paths = GetSelectedPaths();
        if (!paths.empty()) ShowSelectionProperties(paths);
        else if (!m_currentPath.empty()) ShowItemProperties(m_hwnd, m_currentPath, m_lang);
        break;
    }
    case CMD_OPEN:          ActivateFocusedOrSelectedItem(); break;
    case CMD_EDIT: {
        auto paths = GetSelectedPaths();
        if (!paths.empty()) {
            std::wstring qArg = L"\"" + paths[0] + L"\"";
            ShellExecuteW(m_hwnd, L"open", L"notepad.exe", qArg.c_str(), nullptr, SW_SHOWNORMAL);
        }
        break;
    }
    case CMD_SELECT_ALL:    SelectAll(); break;
    case CMD_SELECT_NONE:   SelectNone(); break;
    case CMD_INVERT_SEL:    InvertSelection(); break;

    case CMD_TOGGLE_NAVPANE:     m_showNavPane = !m_showNavPane; SaveUiSettings(); break;
    case CMD_TOGGLE_PREVIEWPANE: {
        m_showPreviewPane = !m_showPreviewPane;
        if (m_showPreviewPane && (m_viewMode == ViewMode::Hardware || m_viewMode == ViewMode::FullViewer)) {
            m_viewMode = m_lastNonViewerMode;
        }
        SyncMediaPlayerToSelection();
        ClampScrollOffset();
        SaveUiSettings();
        const bool pl = (m_lang == Lang::PL);
        m_statusToast = m_showPreviewPane
            ? (pl ? L"\x25E8 Włączono prawy panel zawartości pliku (Notatnik / Hex / 3D / Podgląd)" : L"\x25E8 Enabled Right File Content Pane (Notepad / Hex / 3D / Preview)")
            : (pl ? L"\x25A1 Ukryto prawy panel zawartości pliku" : L"\x25A1 Hidden Right File Content Pane");
        m_statusToastExpireTick = GetTickCount64() + 3200;
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_TOGGLE_SPLIT_VIEW:  ToggleSplitView(); break;
    case CMD_SPLIT_SWAP_PANES:
        if (!IsSplitViewActive()) {
            ToggleSplitView();
        } else {
            SwapWithOtherPane();
            RebuildBreadcrumbs();
            SyncGitRepo();
            SyncMediaPlayerToSelection();
            ClampScrollOffset();
        }
        break;
    case CMD_SPLIT_COPY_OTHER:   CopyOrMoveToOtherPane(false); break;
    case CMD_SPLIT_MOVE_OTHER:   CopyOrMoveToOtherPane(true);  break;
    case CMD_SPLIT_SYNC_OTHER:
        if (IsSplitViewActive() && !m_currentPath.empty()) {
            std::wstring targetPath = m_currentPath;
            int prevActive = m_activePane;
            SwapWithOtherPane();
            m_activePane = 1 - prevActive;
            NavigateTo(targetPath, true);
            SwapWithOtherPane();
            m_activePane = prevActive;
            RebuildBreadcrumbs();
            SyncGitRepo();
        }
        break;
    case CMD_PANE0_BACK:        SetActivePane(0); NavigateBack(); break;
    case CMD_PANE0_FWD:         SetActivePane(0); NavigateForward(); break;
    case CMD_PANE0_UP:          SetActivePane(0); NavigateUp(); break;
    case CMD_PANE0_REFRESH:     SetActivePane(0); RefreshCurrentFolder(); break;
    case CMD_PANE0_RECENT_DIRS: ShowRecentDirsDropdown(CMD_PANE0_RECENT_DIRS); return;
    case CMD_PANE0_ADDR:        BeginPaneAddressEdit(0); return;
    case CMD_PANE0_COPY_OTHER:  SetActivePane(0); CopyOrMoveToOtherPane(false); break;
    case CMD_PANE0_MOVE_OTHER:  SetActivePane(0); CopyOrMoveToOtherPane(true);  break;
    case CMD_PANE1_BACK:        SetActivePane(1); NavigateBack(); break;
    case CMD_PANE1_FWD:         SetActivePane(1); NavigateForward(); break;
    case CMD_PANE1_UP:          SetActivePane(1); NavigateUp(); break;
    case CMD_PANE1_REFRESH:     SetActivePane(1); RefreshCurrentFolder(); break;
    case CMD_PANE1_RECENT_DIRS: ShowRecentDirsDropdown(CMD_PANE1_RECENT_DIRS); return;
    case CMD_PANE1_ADDR:        BeginPaneAddressEdit(1); return;
    case CMD_PANE1_COPY_OTHER:  SetActivePane(1); CopyOrMoveToOtherPane(false); break;
    case CMD_PANE1_MOVE_OTHER:  SetActivePane(1); CopyOrMoveToOtherPane(true);  break;
    case CMD_VIEW_JUMBO:         m_viewMode = m_lastNonViewerMode = ViewMode::JumboIcons; ClampScrollOffset(); SyncMediaPlayerToSelection(); break;
    case CMD_VIEW_EXTRALARGE:    m_viewMode = m_lastNonViewerMode = ViewMode::ExtraLargeIcons; ClampScrollOffset(); SyncMediaPlayerToSelection(); break;
    case CMD_VIEW_LARGE:         m_viewMode = m_lastNonViewerMode = ViewMode::LargeIcons; ClampScrollOffset(); SyncMediaPlayerToSelection(); break;
    case CMD_VIEW_MEDIUM:        m_viewMode = m_lastNonViewerMode = ViewMode::MediumIcons; ClampScrollOffset(); SyncMediaPlayerToSelection(); break;
    case CMD_VIEW_SMALL:         m_viewMode = m_lastNonViewerMode = ViewMode::SmallIcons; ClampScrollOffset(); SyncMediaPlayerToSelection(); break;
    case CMD_VIEW_LIST:          m_viewMode = m_lastNonViewerMode = ViewMode::List; ClampScrollOffset(); SyncMediaPlayerToSelection(); break;
    case CMD_VIEW_DETAILS:       m_viewMode = m_lastNonViewerMode = ViewMode::Details; ClampScrollOffset(); SyncMediaPlayerToSelection(); break;
    case CMD_VIEW_PROPORTIONS:
        m_viewMode = m_lastNonViewerMode = ViewMode::Proportions;
        m_scrollY = 0.0f;
        if (m_currentPath != L"THIS_PC") {
            m_fileEngine.RequestFolderSizes(m_items, false);
            EnsureWorkAnimTimerState();
        }
        SyncMediaPlayerToSelection();
        break;
    case CMD_VIEW_PIECHART:
        m_viewMode = m_lastNonViewerMode = ViewMode::PieChart;
        m_scrollY = 0.0f;
        if (m_currentPath != L"THIS_PC") {
            m_fileEngine.RequestFolderSizes(m_items, false);
            EnsureWorkAnimTimerState();
        }
        SyncMediaPlayerToSelection();
        break;
    case CMD_VIEW_FULLVIEWER:    ToggleFullViewerMode(); break;
    case CMD_VIEW_FULLSCREEN:    ToggleFullScreen(); break;
    case CMD_TOGGLE_EXT:         m_showExtensions = !m_showExtensions; RefreshCurrentFolder(); break;
    case CMD_TOGGLE_HIDDEN:      m_showHidden = !m_showHidden; RefreshCurrentFolder(); break;
    case CMD_TOGGLE_GIT:
        m_gitEnabled = !m_gitEnabled;
        SaveUiSettings();
        SyncGitRepo(true);
        ClampScrollOffset();
        break;

    case CMD_NAV_BACK:          NavigateBack(); break;
    case CMD_NAV_FORWARD:       NavigateForward(); break;
    case CMD_NAV_UP:            NavigateUp(); break;
    case CMD_NAV_REFRESH:       RefreshFromUser(); break;
    case CMD_NAV_RECENT_DIRS:   ShowRecentDirsDropdown(CMD_NAV_RECENT_DIRS); return;
    case CMD_CALC_FOLDER_SIZES: TriggerFolderSizeCalculation(); break;
    case CMD_CLEAR_SEARCH:      ClearSearchAndRestoreFolder(); break;
    case CMD_SEARCH_TRIGGER_BTN: TriggerAsyncSearch(); break;
    case CMD_SEARCH_ADVANCED_GEAR:
        m_activeRibbonTab = RibbonTab::Search;
        m_ribbonCollapsed = false;
        break;

    // Advanced Search ("Wyszukiwanie") Ribbon Commands
    case CMD_SEARCH_START:
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_STOP:
        m_fileEngine.CancelAsyncSearch();
        m_searchProgress.isRunning = false;
        m_searchProgress.isFinished = true;
        EnsureWorkAnimTimerState();
        break;
    case CMD_SEARCH_RESET_FILTERS:
        m_searchOpts = SearchOptions{};
        if (m_filterText.empty()) {
            ClearSearchAndRestoreFolder();
        } else {
            TriggerAsyncSearch();
        }
        break;
    case CMD_SEARCH_CHK_RECURSIVE:
        m_searchOpts.recursive = !m_searchOpts.recursive;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CHK_FILES:
        m_searchOpts.includeFiles = !m_searchOpts.includeFiles;
        if (!m_searchOpts.includeFiles && !m_searchOpts.includeFolders) m_searchOpts.includeFolders = true;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CHK_FOLDERS:
        m_searchOpts.includeFolders = !m_searchOpts.includeFolders;
        if (!m_searchOpts.includeFiles && !m_searchOpts.includeFolders) m_searchOpts.includeFiles = true;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CHK_CASESENS:
        m_searchOpts.caseSensitive = !m_searchOpts.caseSensitive;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CHK_CONTENT:
        m_searchOpts.searchContent = !m_searchOpts.searchContent;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CHK_REGEX:
        m_searchOpts.useRegex = !m_searchOpts.useRegex;
        TriggerAsyncSearch();
        break;

    case CMD_SEARCH_CHK_DATE:
        m_searchOpts.useDateFilter = !m_searchOpts.useDateFilter;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_EDIT_DATE_FROM:
    case CMD_SEARCH_EDIT_DATE_TO:
    case CMD_SEARCH_EDIT_SIZE_MIN:
    case CMD_SEARCH_EDIT_SIZE_MAX:
    case CMD_SEARCH_EDIT_CUSTOM_EXT:
        for (const auto& btn : m_ribbonHits) {
            if (btn.id == cmdId) {
                BeginSearchFieldEdit(cmdId, btn.rect);
                return;
            }
        }
        break;
    case CMD_SEARCH_PRESET_TODAY:
    case CMD_SEARCH_PRESET_7DAYS:
    case CMD_SEARCH_PRESET_30DAYS:
    case CMD_SEARCH_PRESET_YEAR: {
        SYSTEMTIME stNow = {};
        GetLocalTime(&stNow);
        wchar_t toBuf[32] = {};
        swprintf_s(toBuf, L"%04d-%02d-%02d", stNow.wYear, stNow.wMonth, stNow.wDay);
        m_searchOpts.dateToStr = toBuf;

        if (cmdId == CMD_SEARCH_PRESET_TODAY) {
            m_searchOpts.dateFromStr = toBuf;
        } else if (cmdId == CMD_SEARCH_PRESET_YEAR) {
            wchar_t yrBuf[32] = {};
            swprintf_s(yrBuf, L"%04d-01-01", stNow.wYear);
            m_searchOpts.dateFromStr = yrBuf;
        } else {
            FILETIME ft = {};
            SystemTimeToFileTime(&stNow, &ft);
            ULARGE_INTEGER ui = {};
            ui.LowPart = ft.dwLowDateTime;
            ui.HighPart = ft.dwHighDateTime;
            uint64_t days = (cmdId == CMD_SEARCH_PRESET_7DAYS) ? 7ULL : 30ULL;
            ui.QuadPart -= days * 24ULL * 3600ULL * 10000000ULL;
            ft.dwLowDateTime = ui.LowPart;
            ft.dwHighDateTime = ui.HighPart;
            SYSTEMTIME stFrom = {};
            FileTimeToSystemTime(&ft, &stFrom);
            wchar_t frBuf[32] = {};
            swprintf_s(frBuf, L"%04d-%02d-%02d", stFrom.wYear, stFrom.wMonth, stFrom.wDay);
            m_searchOpts.dateFromStr = frBuf;
        }
        m_searchOpts.useDateFilter = true;
        TriggerAsyncSearch();
        break;
    }

    case CMD_SEARCH_CHK_SIZE:
        m_searchOpts.useSizeFilter = !m_searchOpts.useSizeFilter;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CYCLE_SIZE_UNIT: {
        int u = (static_cast<int>(m_searchOpts.sizeUnit) + 1) % 4;
        m_searchOpts.sizeUnit = static_cast<SearchSizeUnit>(u);
        if (m_searchOpts.useSizeFilter) TriggerAsyncSearch();
        break;
    }
    case CMD_SEARCH_PRESET_SMALL:
        m_searchOpts.useSizeFilter = true;
        m_searchOpts.sizeUnit = SearchSizeUnit::MB;
        m_searchOpts.sizeMinStr = L"0";
        m_searchOpts.sizeMaxStr = L"1";
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_PRESET_GT10MB:
        m_searchOpts.useSizeFilter = true;
        m_searchOpts.sizeUnit = SearchSizeUnit::MB;
        m_searchOpts.sizeMinStr = L"10";
        m_searchOpts.sizeMaxStr = L"";
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_PRESET_GT100MB:
        m_searchOpts.useSizeFilter = true;
        m_searchOpts.sizeUnit = SearchSizeUnit::MB;
        m_searchOpts.sizeMinStr = L"100";
        m_searchOpts.sizeMaxStr = L"";
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_PRESET_GT1GB:
        m_searchOpts.useSizeFilter = true;
        m_searchOpts.sizeUnit = SearchSizeUnit::GB;
        m_searchOpts.sizeMinStr = L"1";
        m_searchOpts.sizeMaxStr = L"";
        TriggerAsyncSearch();
        break;

    case CMD_SEARCH_CHK_TYPE:
        m_searchOpts.useTypeFilter = !m_searchOpts.useTypeFilter;
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CAT_IMAGES:
        m_searchOpts.categoryMask ^= SEARCH_CAT_IMAGES;
        m_searchOpts.useTypeFilter = (m_searchOpts.categoryMask != 0 || !m_searchOpts.customExtList.empty());
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CAT_MEDIA:
        m_searchOpts.categoryMask ^= SEARCH_CAT_MEDIA;
        m_searchOpts.useTypeFilter = (m_searchOpts.categoryMask != 0 || !m_searchOpts.customExtList.empty());
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CAT_CODE:
        m_searchOpts.categoryMask ^= SEARCH_CAT_CODE;
        m_searchOpts.useTypeFilter = (m_searchOpts.categoryMask != 0 || !m_searchOpts.customExtList.empty());
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CAT_ARCHIVES:
        m_searchOpts.categoryMask ^= SEARCH_CAT_ARCHIVES;
        m_searchOpts.useTypeFilter = (m_searchOpts.categoryMask != 0 || !m_searchOpts.customExtList.empty());
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CAT_MODELS:
        m_searchOpts.categoryMask ^= SEARCH_CAT_MODELS;
        m_searchOpts.useTypeFilter = (m_searchOpts.categoryMask != 0 || !m_searchOpts.customExtList.empty());
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CAT_APPS:
        m_searchOpts.categoryMask ^= SEARCH_CAT_APPS;
        m_searchOpts.useTypeFilter = (m_searchOpts.categoryMask != 0 || !m_searchOpts.customExtList.empty());
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_CAT_DOCS:
        m_searchOpts.categoryMask ^= SEARCH_CAT_DOCS;
        m_searchOpts.useTypeFilter = (m_searchOpts.categoryMask != 0 || !m_searchOpts.customExtList.empty());
        TriggerAsyncSearch();
        break;
    case CMD_SEARCH_TYPE_LIST_MENU:
        for (const auto& btn : m_ribbonHits) {
            if (btn.id == CMD_SEARCH_TYPE_LIST_MENU) {
                POINT pt = ClientDipToScreen(btn.rect.left, btn.rect.bottom);
                ShowSearchTypeListMenu(pt.x, pt.y);
                return;
            }
        }
        break;

    case CMD_VIEWER_PREV:        StepViewerImage(-1); break;
    case CMD_VIEWER_NEXT:        StepViewerImage(1); break;
    case CMD_VIEWER_PAGE_PREV:   StepViewerPage(-1); break;
    case CMD_VIEWER_PAGE_NEXT:   StepViewerPage(1); break;
    case CMD_VIEWER_DELETE:      DeleteSelectedItems(false); break;
    case CMD_VIEWER_PERM_DELETE: DeleteSelectedItems(true); break;
    case CMD_VIEWER_ZOOM_FIT:    ResetViewerZoom(); break;
    case CMD_VIEWER_ZOOM_100:    SetViewerZoom100(); break;
    case CMD_VIEWER_FULLSCREEN:  ToggleFullScreen(); break;
    case CMD_VIEWER_ROTATE_LEFT:    RotateViewerPicture(false); break;
    case CMD_VIEWER_ROTATE_RIGHT:   RotateViewerPicture(true); break;
    case CMD_VIEWER_CROP:           BeginViewerCrop(); break;
    case CMD_VIEWER_CROP_SAVE:      EndViewerCrop(true, false); break;
    case CMD_VIEWER_CROP_SAVE_COPY: EndViewerCrop(true, true); break;
    case CMD_VIEWER_CROP_CANCEL:    EndViewerCrop(false, false); break;
    case CMD_VIEWER_CLOSE:
        m_viewerCropMode = false;
        if (m_isFullScreen) ToggleFullScreen();
        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
        m_viewMode = m_lastNonViewerMode;
        EnsureItemVisible(m_focusedIndex);
        break;
    case CMD_MEDIA_PLAY_PAUSE:
        m_mediaPlayer.TogglePlayPause();
        break;
    case CMD_MEDIA_OPEN_EXTERNAL:
        // (the card of a film the built-in player cannot play offers this)
        if (m_mediaPlayer.HasMedia()) FileEngine::OpenFileOrProperties(m_hwnd, m_mediaPlayer.GetCurrentPath(), false);
        break;
    case CMD_MEDIA_CONVERT:
        m_mediaPlayer.StartConversion();
        break;
    case CMD_MEDIA_CONVERT_CANCEL:
        m_mediaPlayer.CancelConversion();
        break;
    case CMD_MEDIA_MUTE:
        m_mediaPlayer.SetMuted(!m_mediaPlayer.IsMuted());
        SaveUiSettings();
        break;
    case CMD_TOGGLE_MEDIA_EXTERNAL:
        m_openMediaExternally = !m_openMediaExternally;
        m_statusToast = m_openMediaExternally
            ? (m_lang == Lang::PL ? L"\x2713 Wideo i audio otwierają się w domyślnym programie systemu (wbudowany podgląd: menu kontekstowe lub Spacja)"
                                  : L"\x2713 Video and audio open in the system's default program (built-in viewer: context menu or Space)")
            : (m_lang == Lang::PL ? L"\x2713 Wideo i audio otwierają się we wbudowanym podglądzie"
                                  : L"\x2713 Video and audio open in the built-in viewer");
        m_statusToastExpireTick = GetTickCount64() + 4500;
        SaveUiSettings();
        break;
    case CMD_UI_SCALE_MENU:
        ShowUiScaleMenu();
        return;
    case CMD_NAV_SECTIONS_MENU:
        ShowNavSectionsMenu();
        return;
    case CMD_UI_SCALE_UP:
    case CMD_UI_SCALE_DOWN: {
        static const int kSteps[] = { 75, 90, 100, 110, 125, 150, 175, 200, 250 };
        int next = m_uiScalePct;
        if (cmdId == CMD_UI_SCALE_UP) {
            for (int v : kSteps) { if (v > m_uiScalePct) { next = v; break; } }
        } else {
            for (int i = static_cast<int>(std::size(kSteps)) - 1; i >= 0; --i) { if (kSteps[i] < m_uiScalePct) { next = kSteps[i]; break; } }
        }
        SetUiScale(next);
        return;
    }
    case CMD_TOGGLE_WIN_E:
        ToggleWinEOverride();
        break;
    case CMD_TOGGLE_UPDATE_CHECK:
        m_updateCheckEnabled = !m_updateCheckEnabled;
        SaveUiSettings();
        if (m_updateCheckEnabled) {
            m_statusToast = m_lang == Lang::PL ? L"\x2713 Explorer2 raz dziennie sprawdzi, czy jest nowsza wersja (tylko pyta GitHub o numer wydania)"
                                               : L"\x2713 Explorer2 will look for a newer version once a day (it only asks GitHub for the release number)";
            m_statusToastExpireTick = GetTickCount64() + 4500;
            StartUpdateCheckIfDue(true);
        } else {
            m_updateAvailable = false;
            m_statusToast = m_lang == Lang::PL ? L"\x2713 Explorer2 nie będzie sprawdzać, czy jest nowsza wersja"
                                               : L"\x2713 Explorer2 will not look for newer versions";
            m_statusToastExpireTick = GetTickCount64() + 3500;
        }
        break;
    case CMD_OPEN_RELEASES_PAGE:
        ShellExecuteW(m_hwnd, L"open", UpdateCheck::kReleasesPageUrl, nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_MEMORY_MENU:
        ShowMemoryMenu();
        break;

    // Share ("Udostępnianie") & File ("Plik") Ribbon Commands
    case CMD_SHARE_ZIP: {
        auto paths = GetSelectedPaths();
        if (paths.empty()) {
            m_statusToast = m_lang == Lang::PL ? L"Zaznacz plik lub folder, aby skompresować do .zip" : L"Select a file or folder to compress to .zip";
            m_statusToastExpireTick = GetTickCount64() + 2600;
            break;
        }
        CompressToZip(paths);
        break;
    }
    case CMD_SHARE_EXTRACT_ZIP: {
        auto paths = GetSelectedPaths();
        if (paths.empty()) break;
        if (m_shellEmulator.Has7Zip()) {
            m_shellEmulator.Execute7ZipAction(SZ_EXTRACT_SUBFOLDER, paths, m_currentPath);
        } else {
            // Explorer2's own unpacking, into a folder named after each archive as 7-Zip does above; it never
            // replaces a file (tar.exe did, and Windows 7 / 8.1 have no tar.exe)
            for (const auto& archive : paths) {
                const std::wstring target = PathUtils::EnsureTrailingSlash(PathUtils::GetParentPath(archive)) +
                                            PathUtils::GetStem(PathUtils::GetFileName(archive), false);
                StartExtractJob(archive, target, true);
            }
        }
        break;
    }
    case CMD_SHARE_EMAIL:
        EmailItems(GetSelectedPaths());
        break;
    case CMD_SHARE_PRINT: {
        auto paths = GetSelectedPaths();
        if (!paths.empty()) {
            ShellExecuteW(m_hwnd, L"print", paths[0].c_str(), nullptr, m_currentPath.c_str(), SW_SHOWNORMAL);
        }
        break;
    }
    case CMD_SHARE_COPY_NAME: {
        auto paths = GetSelectedPaths();
        std::wstring names;
        for (const auto& p : paths) {
            if (!names.empty()) names += L"\r\n";
            names += PathUtils::GetFileName(p);
        }
        if (names.empty() && !m_currentPath.empty()) names = PathUtils::GetFileName(m_currentPath);
        if (!names.empty() && OpenClipboard(m_hwnd)) {
            EmptyClipboard();
            size_t bytes = (names.size() + 1) * sizeof(wchar_t);
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (hMem) {
                void* ptr = GlobalLock(hMem);
                if (ptr) {
                    std::memcpy(ptr, names.c_str(), bytes);
                    GlobalUnlock(hMem);
                    SetClipboardData(CF_UNICODETEXT, hMem);
                }
            }
            CloseClipboard();
            m_statusToast = (m_lang == Lang::PL ? L"\x2713 Skopiowano nazwę: " : L"\x2713 Copied name: ") + names;
            m_statusToastExpireTick = GetTickCount64() + 2500;
        }
        break;
    }
    case CMD_SHARE_WIN_EXPLORER: {
        auto paths = GetSelectedPaths();
        if (!paths.empty()) FileEngine::OpenInClassicExplorer(paths[0], true);
        else FileEngine::OpenInClassicExplorer(m_currentPath, false);
        break;
    }
    case CMD_SHARE_POWERSHELL:
        FileEngine::OpenTerminalInFolder(m_currentPath);
        break;
    case CMD_SHARE_CMD: {
        std::wstring dir = (m_currentPath.empty() || IsVirtualFolder(m_currentPath)) ? L"C:\\" : m_currentPath;
        ShellExecuteW(m_hwnd, L"open", L"cmd.exe", nullptr, dir.c_str(), SW_SHOWNORMAL);
        break;
    }
    case CMD_SHARE_MAP_DRIVE:
        WNetConnectionDialog(m_hwnd, RESOURCETYPE_DISK);
        RebuildTreeNodes();
        RefreshCurrentFolder();
        break;
    case CMD_SHARE_DISCONNECT_DRIVE:
        WNetDisconnectDialog(m_hwnd, RESOURCETYPE_DISK);
        RebuildTreeNodes();
        RefreshCurrentFolder();
        break;
    case CMD_FILE_NEW_WINDOW: {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring arg = (m_currentPath.empty() || m_currentPath == L"THIS_PC") ? L"" : (L"\"" + m_currentPath + L"\"");
        ShellExecuteW(m_hwnd, L"open", exePath, arg.empty() ? nullptr : arg.c_str(), nullptr, SW_SHOWNORMAL);
        break;
    }
    case CMD_FILE_EXIT:
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        return;

    // Hardware Pro Mode ("Sprzęt") Ribbon & Dashboard Commands
    case CMD_HW_SUB_ALL:
    case CMD_HW_SUB_CPU:
    case CMD_HW_SUB_GPU:
    case CMD_HW_SUB_RAM:
    case CMD_HW_SUB_MOBO:
    case CMD_HW_SUB_DISKS:
    case CMD_HW_SUB_NET:
    case CMD_HW_SUB_SYSTEM:
    case CMD_HW_SUB_THERMAL:
    case CMD_HW_SUB_USB_COM:
        if (cmdId == CMD_HW_SUB_THERMAL) m_hwSubTab = HardwareSubTab::Thermal;
        else if (cmdId == CMD_HW_SUB_USB_COM) m_hwSubTab = HardwareSubTab::UsbCom;
        else m_hwSubTab = static_cast<HardwareSubTab>(cmdId - CMD_HW_SUB_ALL);
        m_hwScrollY = 0.0f;
        m_viewMode = ViewMode::Hardware;
        m_hwInspector.InitializeStaticInventory();
        EnsureWorkAnimTimerState();
        break;
    case CMD_HW_SELECT_USB_NODE:
        m_hwSelectedUsbId = m_hwActionArg;
        m_hwInspectComMode = false;
        for (const auto& u : m_hwInspector.GetUsbTree()) {
            if (u.deviceInstanceId == m_hwSelectedUsbId && !u.comPortName.empty()) {
                m_hwSelectedComPort = u.comPortName;
                break;
            }
        }
        break;
    case CMD_HW_SELECT_COM_PORT:
        m_hwSelectedComPort = m_hwActionArg;
        m_hwInspectComMode = true;
        for (const auto& u : m_hwInspector.GetUsbTree()) {
            if (u.comPortName == m_hwSelectedComPort) {
                m_hwSelectedUsbId = u.deviceInstanceId;
                break;
            }
        }
        break;
    case CMD_HW_TOGGLE_USB_NODE:
        if (!m_hwActionArg.empty()) {
            if (m_hwCollapsedUsbNodes.count(m_hwActionArg)) {
                m_hwCollapsedUsbNodes.erase(m_hwActionArg);
            } else {
                m_hwCollapsedUsbNodes.insert(m_hwActionArg);
            }
        }
        break;
    case CMD_HW_TOGGLE_USB_INTERFACES:
        m_hwShowUsbInterfaces = !m_hwShowUsbInterfaces;
        break;
    case CMD_HW_REFRESH_USB_COM:
        m_hwInspector.RequestUsbComRefresh(false);
        EnsureWorkAnimTimerState();
        m_statusToast = m_lang == Lang::PL ? L"\x21BB Odświeżanie drzewa USB i portów COM..." : L"\x21BB Refreshing USB tree & COM ports...";
        m_statusToastExpireTick = GetTickCount64() + 2400;
        break;
    case CMD_HW_COPY_TEXT:
        if (!m_hwActionArg.empty()) {
            FileEngine::CopyTextToClipboard(m_hwnd, m_hwActionArg);
            std::wstring shortPreview = m_hwActionArg.size() > 64 ? (m_hwActionArg.substr(0, 61) + L"...") : m_hwActionArg;
            for (wchar_t& c : shortPreview) if (c == L'\r' || c == L'\n') c = L' ';
            m_statusToast = (m_lang == Lang::PL ? L"\x2713 Skopiowano: " : L"\x2713 Copied: ") + shortPreview;
            m_statusToastExpireTick = GetTickCount64() + 2600;
        }
        break;
    case CMD_HW_REFRESH:
        m_hwInspector.RefreshFullInventory(false);
        EnsureWorkAnimTimerState();
        m_statusToast = m_lang == Lang::PL ? L"\x21BB Odświeżanie diagnostyki sprzętowej PC w tle..." : L"\x21BB Refreshing PC hardware diagnostics in background...";
        m_statusToastExpireTick = GetTickCount64() + 2500;
        break;
    case CMD_HW_REFRESH_SMART:
        if (m_hwSelectedDisk >= 0) {
            m_hwInspector.RequestAsyncRefresh(false, false, m_hwSelectedDisk);
            EnsureWorkAnimTimerState();
        }
        break;
    case CMD_HW_SELECT_DISK:
        m_hwSelectedDisk = m_hwActionIndex;
        m_hwInspector.RequestAsyncRefresh(false, false, m_hwActionIndex);
        EnsureWorkAnimTimerState();
        break;
    case CMD_HW_NET_SETTINGS:
        HardwareInspector::OpenNetworkAdapterProperties(m_hwnd, m_hwActionArg);
        break;

    // "Monitoring" tab: background recorder (single shared process) + history view
    case CMD_TAB_MONITORING:
        m_activeRibbonTab = RibbonTab::Monitoring;
        m_ribbonCollapsed = false;
        m_viewMode = ViewMode::Hardware;   // hosted by the card-hit dashboard view
        m_hwScrollY = 0.0f;
        if (m_monLoadTick == 0 || GetTickCount64() - m_monLoadTick > 3000) {
            m_monForceReload = true;
        }
        m_monZoomChart = -1;
        m_hwInspector.EnsureDiskModelsLoaded();   // fast kernel-cached drive names / types for per-drive graphs (< 0.2 ms)
        SetTimer(m_hwnd, ID_TIMER_MONITOR, 5000, nullptr);
        EnsureWorkAnimTimerState();
        break;
    case CMD_MON_TOGGLE: {
        MonitorSettings ms = MonitorStore::LoadSettings();
        if (ms.enabled || MonitorDaemon::IsRunning()) {
            ms.enabled = false;
            MonitorStore::SaveSettings(ms);
            MonitorDaemon::RequestStop();
            AppLog::Info(L"Monitoring", L"Background recording stopped by the user");
            m_statusToast = m_lang == Lang::PL ? L"\x23F9 Zatrzymano nagrywanie w tle" : L"\x23F9 Background recording stopped";
        } else {
            ms.enabled = true;
            MonitorStore::SaveSettings(ms);
            const bool started = MonitorDaemon::Start(ms.elevated);
            if (started) AppLog::Ok(L"Monitoring", std::wstring(L"Background recording started") + (ms.elevated ? L" (administrator)" : L""));
            else AppLog::Error(L"Monitoring", L"Could not start the background recorder (UAC cancelled?)");
            if (!started) {
                m_statusToast = m_lang == Lang::PL ? L"Nie udało się uruchomić rejestratora (anulowano UAC?)" : L"Could not start the recorder (UAC cancelled?)";
            } else {
                m_statusToast = m_lang == Lang::PL ? L"\x23FA Uruchomiono nagrywanie w tle (jeden proces dla wszystkich okien)"
                                                   : L"\x23FA Background recording started (one process for all windows)";
            }
        }
        m_statusToastExpireTick = GetTickCount64() + 3500;
        m_monForceReload = true;
        break;
    }
    case CMD_MON_AUTOSTART: {
        MonitorSettings ms = MonitorStore::LoadSettings();
        if (MonitorDaemon::AutostartMode() != 0) MonitorDaemon::SetAutostart(false, false);
        else MonitorDaemon::SetAutostart(true, ms.elevated);   // elevated => scheduled task through a UAC prompt
        AppLog::Info(L"Monitoring", L"Recorder autostart changed (elevated: " + std::wstring(ms.elevated ? L"yes" : L"no") + L")");
        m_monAutostartMode = -1;
        break;
    }
    case CMD_MON_ELEVATED: {
        MonitorSettings ms = MonitorStore::LoadSettings();
        ms.elevated = !ms.elevated;
        MonitorStore::SaveSettings(ms);
        if (MonitorDaemon::IsRunning()) {
            // Restart the recorder with the other privilege level
            MonitorDaemon::RequestStop();
            for (int i = 0; i < 40 && MonitorDaemon::IsRunning(); ++i) Sleep(100);
            if (ms.enabled) MonitorDaemon::Start(ms.elevated);
        }
        if (MonitorDaemon::AutostartMode() != 0) MonitorDaemon::SetAutostart(true, ms.elevated);
        m_monAutostartMode = -1;
        m_monForceReload = true;
        m_statusToast = ms.elevated ? (m_lang == Lang::PL ? L"Rejestrator będzie działał jako administrator (SMART dysków SATA)" : L"Recorder will run as administrator (SATA SMART)")
                                    : (m_lang == Lang::PL ? L"Rejestrator działa jako zwykły proces" : L"Recorder runs as a standard process");
        m_statusToastExpireTick = GetTickCount64() + 3500;
        break;
    }
    case CMD_MON_ZOOM:
        m_monZoomChart = m_hwActionIndex;   // chart id, or -1 to return to the overview
        m_hwScrollY = 0.0f;
        break;

    // "LAN" tab: network scanner. Opening the tab only lists the adapters; a scan starts on "Skanuj sieć" (CMD_LAN_SCAN)
    case CMD_TAB_LAN:
        m_activeRibbonTab = RibbonTab::Lan;
        m_ribbonCollapsed = false;
        m_viewMode = ViewMode::Hardware;   // hosted by the card-hit dashboard view
        m_hwScrollY = 0.0f;
        EnsureWorkAnimTimerState();
        break;
    case CMD_LAN_SCAN:
        if (m_lan.IsScanning()) {
            m_lan.CancelScan();
        } else {
            m_lanAdapters = LanScanner::EnumerateAdapters();
            m_lanInit = true;
            StartLanScan();
        }
        EnsureWorkAnimTimerState();
        break;
    case CMD_LAN_SSDP:
        m_lan.StartSsdp();
        EnsureWorkAnimTimerState();
        break;
    case CMD_LAN_ADAPTER:
        if (!m_lanAdapters.empty()) {
            m_lanAdapterIdx = (m_lanAdapterIdx + 1) % static_cast<int>(m_lanAdapters.size());
            m_lanSelectedIp.clear();
            // Once the user has scanned, the next adapter is scanned at once; before that this only picks the
            // adapter that "Skanuj sieć" will scan
            if (m_lanScanStarted) StartLanScan();
        }
        EnsureWorkAnimTimerState();
        break;
    case CMD_LAN_SELECT:
        m_lanSelectedIp = m_hwActionArg;
        break;
    case CMD_LAN_PORTSCAN:
        AppLog::Info(L"LAN", L"Port scan started: " + (m_hwActionArg.empty() ? m_lanSelectedIp : m_hwActionArg));
        m_lan.StartPortScan(m_hwActionArg.empty() ? m_lanSelectedIp : m_hwActionArg);
        EnsureWorkAnimTimerState();
        break;
    case CMD_LAN_OPEN_WEB:
        // The URL may come from a device on the network (SSDP LOCATION): only ever hand http(s) links to the shell
        if (m_hwActionArg.rfind(L"http://", 0) == 0 || m_hwActionArg.rfind(L"https://", 0) == 0) {
            ShellExecuteW(m_hwnd, L"open", m_hwActionArg.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    case CMD_LAN_OPEN_SMB:
        // \\<ip>: the host's shared folders, listed here (in the background) like a folder
        NavigateTo(L"\\\\" + m_hwActionArg, true);
        break;
    case CMD_LAN_COPY:
        FileEngine::CopyTextToClipboard(m_hwnd, m_hwActionArg);
        m_statusToast = (m_lang == Lang::PL ? L"\x2713 Skopiowano: " : L"\x2713 Copied: ") + m_hwActionArg;
        m_statusToastExpireTick = GetTickCount64() + 2600;
        break;
    case CMD_LAN_PING_AUTOREFRESH: {
        m_lan.TogglePingAutoRefresh();
        const bool on = m_lan.IsPingAutoRefreshEnabled();
        const int sec = std::max(1, m_lan.GetPingAutoRefreshIntervalMs() / 1000);
        m_statusToast = on
            ? (m_lang == Lang::PL ? (L"\xD83D\xDD04 Auto-odświeżanie Ping WŁĄCZONE (co " + std::to_wstring(sec) + L" s)")
                                  : (L"\xD83D\xDD04 Ping Auto-Refresh ENABLED (every " + std::to_wstring(sec) + L" s)"))
            : (m_lang == Lang::PL ? L"\x23F8 Auto-odświeżanie Ping WYŁĄCZONE" : L"\x23F8 Ping Auto-Refresh DISABLED");
        m_statusToastExpireTick = GetTickCount64() + 3000;
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_LAN_PING_INTERVAL: {
        int nextMs = m_lan.CyclePingAutoRefreshInterval();
        int sec = std::max(1, nextMs / 1000);
        m_statusToast = (m_lang == Lang::PL ? L"\x23F1 Interwał Auto-Ping: co " : L"\x23F1 Auto-Ping interval: every ") + std::to_wstring(sec) + L" s";
        m_statusToastExpireTick = GetTickCount64() + 2600;
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_LAN_PING_ONCE: {
        std::wstring targetIp = m_hwActionArg.empty() ? m_lanSelectedIp : m_hwActionArg;
        if (!targetIp.empty()) {
            int rtt = m_lan.PingSingleHost(targetIp);
            m_statusToast = (rtt >= 0)
                ? ((m_lang == Lang::PL ? L"\x2713 Ping " : L"\x2713 Ping ") + targetIp + L": " + std::to_wstring(rtt) + L" ms")
                : ((m_lang == Lang::PL ? L"\x26A0 Brak odpowiedzi ICMP od: " : L"\x26A0 No ICMP reply from: ") + targetIp);
        } else {
            m_lan.PingAllHostsOnce();
            m_statusToast = m_lang == Lang::PL ? L"\x2713 Odświeżono ping dla wszystkich wykrytych hostów" : L"\x2713 Refreshed ping for all discovered hosts";
        }
        m_statusToastExpireTick = GetTickCount64() + 2600;
        EnsureWorkAnimTimerState();
        break;
    }
    // "Log" tab: this run's operation log
    case CMD_TAB_LOG:
        m_activeRibbonTab = RibbonTab::Log;
        m_ribbonCollapsed = false;
        m_viewMode = ViewMode::Hardware;   // hosted by the card-hit dashboard view
        m_hwScrollY = 0.0f;
        break;
    case CMD_LOG_LEVEL:
        m_logFilter = (m_logFilter + 1) % 3;
        m_hwScrollY = 0.0f;
        break;
    case CMD_LOG_CLEAR:
        AppLog::ClearView();
        m_hwScrollY = 0.0f;
        break;
    case CMD_LOG_OPEN_FOLDER:
        ShellExecuteW(m_hwnd, L"open", AppLog::Directory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_LOG_OPEN_FILE: {
        std::wstring quoted = L"\"" + AppLog::FilePath() + L"\"";
        ShellExecuteW(m_hwnd, L"open", L"notepad.exe", quoted.c_str(), nullptr, SW_SHOWNORMAL);
        break;
    }
    case CMD_LOG_COPY: {
        std::wstring all;
        for (const LogEntry& e : AppLog::Snapshot()) {
            if (m_logFilter == 1 && e.level < LogLevel::Warn) continue;
            if (m_logFilter == 2 && e.level < LogLevel::Error) continue;
            all += AppLog::FormatLine(e) + L"\r\n";
        }
        FileEngine::CopyTextToClipboard(m_hwnd, all);
        m_statusToast = m_lang == Lang::PL ? L"\x2713 Skopiowano log do schowka" : L"\x2713 Log copied to the clipboard";
        m_statusToastExpireTick = GetTickCount64() + 2600;
        break;
    }
    // "Schowek" (Clipboard) tab: the history of what was copied
    case CMD_TAB_CLIPBOARD:
        m_activeRibbonTab = RibbonTab::Clipboard;
        m_ribbonCollapsed = false;
        m_viewMode = ViewMode::Hardware;   // hosted by the card-hit dashboard view
        m_hwScrollY = 0.0f;
        break;
    case CMD_CLIP_SELECT:
        m_clipSelectedId = ClipEntryForCommand();
        m_hwActionArg.clear();
        break;
    case CMD_CLIP_COPY: {
        const bool pl = (m_lang == Lang::PL);
        const ClipboardEntry* e = m_clipHistory.Find(ClipEntryForCommand());
        m_hwActionArg.clear();
        if (!e) break;
        m_clipSelectedId = e->id;
        const bool ok = ClipboardIo::Restore(m_hwnd, *e);
        m_statusToast = ok ? (pl ? L"\x2713 Wpis jest znowu w schowku (Ctrl + V wkleja go)" : L"\x2713 The entry is on the clipboard again (Ctrl + V pastes it)")
                           : (pl ? L"\x26A0 Nie udało się umieścić wpisu w schowku" : L"\x26A0 Could not put the entry on the clipboard");
        m_statusToastExpireTick = GetTickCount64() + 3500;
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_CLIP_SAVE_FILE: {
        const bool pl = (m_lang == Lang::PL);
        const ClipboardEntry* e = m_clipHistory.Find(ClipEntryForCommand());
        m_hwActionArg.clear();
        if (!e) break;
        m_clipSelectedId = e->id;
        if (e->kind == ClipboardEntry::Kind::Files) {
            m_statusToast = pl ? L"To lista plików: wklej ją do folderu zwykłym Wklej (Ctrl + V)" : L"This is a list of files: paste it into a folder with Paste (Ctrl + V)";
        } else {
            // Into the folder that is open: a real one on a disk (not This PC, the Recycle Bin, an archive or a server)
            const DWORD attrs = GetFileAttributesW(m_currentPath.c_str());
            const bool folderOk = !m_currentPath.empty() && !IsVirtualFolder(m_currentPath) && !FtpClient::IsFtpPath(m_currentPath) &&
                                  !RepoBrowser::IsRepoUrl(m_currentPath) && attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
            std::wstring saved;
            if (!folderOk) {
                m_statusToast = pl ? L"\x26A0 Otwórz najpierw folder na dysku, do którego ma trafić plik" : L"\x26A0 Open a folder on a disk first: the file is saved there";
            } else if (ClipboardIo::SaveAsFile(*e, m_currentPath, m_lang, saved)) {
                m_statusToast = (pl ? L"\x2713 Zapisano w bieżącym folderze: " : L"\x2713 Saved in the current folder: ") + PathUtils::GetFileName(saved);
                RefreshCurrentFolder(saved);
            } else {
                m_statusToast = pl ? L"\x26A0 Nie udało się zapisać pliku w tym folderze" : L"\x26A0 Could not save the file in this folder";
            }
        }
        m_statusToastExpireTick = GetTickCount64() + 4000;
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_CLIP_PIN:
        if (const uint64_t id = ClipEntryForCommand()) {
            m_clipHistory.TogglePin(id);
            m_clipSelectedId = id;
        }
        m_hwActionArg.clear();
        break;
    case CMD_CLIP_DELETE:
        if (const uint64_t id = ClipEntryForCommand()) {
            m_clipHistory.Remove(id);
            if (m_clipSelectedId == id) m_clipSelectedId = 0;
            ReleaseClipThumbs();        // made again for the entries that are left
        }
        m_hwActionArg.clear();
        break;
    case CMD_CLIP_CLEAR: {
        const size_t removed = m_clipHistory.ClearUnpinned();
        if (!m_clipHistory.Find(m_clipSelectedId)) m_clipSelectedId = 0;
        ReleaseClipThumbs();
        m_statusToast = (m_lang == Lang::PL ? L"Usunięto wpisów: " : L"Entries removed: ") + std::to_wstring(removed) +
                        (m_lang == Lang::PL ? L" (przypięte zostają)" : L" (pinned ones stay)");
        m_statusToastExpireTick = GetTickCount64() + 3000;
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_CLIP_TOGGLE_HISTORY:
        m_clipHistoryEnabled = !m_clipHistoryEnabled;
        SaveUiSettings();
        m_statusToast = m_clipHistoryEnabled
            ? (m_lang == Lang::PL ? L"\x2713 Historia schowka jest zapisywana (tylko w pamięci, do zamknięcia programu)"
                                  : L"\x2713 The clipboard history is kept (in memory only, until the program closes)")
            : (m_lang == Lang::PL ? L"\x2713 Historia schowka nie jest zapisywana" : L"\x2713 The clipboard history is not kept");
        m_statusToastExpireTick = GetTickCount64() + 4000;
        EnsureWorkAnimTimerState();
        break;
    // "Kopie zapasowe" (Backups & Rclone Sync) tab
    case CMD_TAB_BACKUPS:
        m_activeRibbonTab = RibbonTab::Backups;
        m_ribbonCollapsed = false;
        m_viewMode = ViewMode::Hardware;
        m_hwScrollY = 0.0f;
        EnsureWorkAnimTimerState();
        break;
    case CMD_BACKUP_SELECT_JOB:
        if (!m_hwActionArg.empty()) {
            m_backupSelectedJobId = std::max(1, _wtoi(m_hwActionArg.c_str()));
        } else if (m_hwActionIndex > 0) {
            m_backupSelectedJobId = m_hwActionIndex;
        }
        break;
    case CMD_BACKUP_ADD_JOB: {
        const bool pl = (m_lang == Lang::PL);
        std::wstring defaultSrc = (!m_currentPath.empty() && m_currentPath != L"THIS_PC") ? m_currentPath : L"C:\\Projects\\MyProject";
        std::wstring defaultDst = (!m_otherPane.currentPath.empty() && m_otherPane.currentPath != L"THIS_PC")
            ? m_otherPane.currentPath
            : L"D:\\Backups\\NowaKopia";
        std::wstring initStr = L"Moja kopia|" + defaultSrc + L"|" + defaultDst;
        std::wstring input;
        if (PromptCustomInputDialog(
                m_hwnd, m_hInstance, m_editFont,
                pl ? L"Nowe zadanie kopii zapasowej" : L"New Backup Job",
                pl ? L"Podaj: Nazwa|Folder źródłowy|Folder docelowy (lub rclone remote:ścieżka):"
                   : L"Enter: Name|Source folder|Target folder (or rclone remote:path):",
                initStr.c_str(), pl, input)) {
            size_t p1 = input.find(L'|');
            size_t p2 = (p1 != std::wstring::npos) ? input.find(L'|', p1 + 1) : std::wstring::npos;
            BackupJob nj;
            if (p1 != std::wstring::npos && p2 != std::wstring::npos) {
                nj.name = input.substr(0, p1);
                nj.sourcePath = input.substr(p1 + 1, p2 - p1 - 1);
                nj.targetPath = input.substr(p2 + 1);
            } else {
                nj.name = input;
                nj.sourcePath = defaultSrc;
                nj.targetPath = defaultDst;
            }
            nj.scheduleMinutes = 60;
            nj.whenTargetAvailable = true;
            nj.useRclone = BackupManager::IsRcloneRemoteSyntax(nj.targetPath);
            nj.enabled = true;
            m_backupSelectedJobId = m_backups.AddJob(nj);
            m_statusToast = (pl ? L"\x2713 Dodano zadanie kopii: " : L"\x2713 Added backup job: ") + nj.name;
            m_statusToastExpireTick = GetTickCount64() + 3200;
        }
        break;
    }
    case CMD_BACKUP_EDIT_JOB: {
        const bool pl = (m_lang == Lang::PL);
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        BackupJob job;
        if (m_backups.GetJobById(jid, job)) {
            std::wstring initStr = job.name + L"|" + job.sourcePath + L"|" + job.targetPath;
            std::wstring input;
            if (PromptCustomInputDialog(
                    m_hwnd, m_hInstance, m_editFont,
                    pl ? L"Edytuj zadanie kopii zapasowej" : L"Edit Backup Job",
                    pl ? L"Edytuj: Nazwa|Folder źródłowy|Folder docelowy (lub rclone remote:ścieżka):"
                       : L"Edit: Name|Source folder|Target folder (or rclone remote:path):",
                    initStr.c_str(), pl, input)) {
                size_t p1 = input.find(L'|');
                size_t p2 = (p1 != std::wstring::npos) ? input.find(L'|', p1 + 1) : std::wstring::npos;
                if (p1 != std::wstring::npos && p2 != std::wstring::npos) {
                    job.name = input.substr(0, p1);
                    job.sourcePath = input.substr(p1 + 1, p2 - p1 - 1);
                    job.targetPath = input.substr(p2 + 1);
                } else {
                    job.targetPath = input;
                }
                if (BackupManager::IsRcloneRemoteSyntax(job.targetPath)) job.useRclone = true;
                m_backups.UpdateJob(job);
                m_statusToast = (pl ? L"\x2713 Zaktualizowano zadanie: " : L"\x2713 Updated job: ") + job.name;
                m_statusToastExpireTick = GetTickCount64() + 3000;
            }
        }
        break;
    }
    case CMD_BACKUP_EDIT_FILTERS: {
        const bool pl = (m_lang == Lang::PL);
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        BackupJob job;
        if (m_backups.GetJobById(jid, job)) {
            std::wstring initStr = job.includeFilter + L"|" + job.excludeFilter;
            std::wstring input;
            if (PromptCustomInputDialog(
                    m_hwnd, m_hInstance, m_editFont,
                    pl ? L"Filtry Włącz (Include) / Wyklucz (Exclude)" : L"Include / Exclude Filters",
                    pl ? L"Format: Include|Exclude  (np. *.cpp;*.h;*.docx|*.tmp;*.bak;.git/*;node_modules/*):"
                       : L"Format: Include|Exclude  (e.g. *.cpp;*.h;*.docx|*.tmp;*.bak;.git/*;node_modules/*):",
                    initStr.c_str(), pl, input)) {
                size_t bar = input.find(L'|');
                if (bar != std::wstring::npos) {
                    job.includeFilter = input.substr(0, bar);
                    job.excludeFilter = input.substr(bar + 1);
                } else {
                    job.excludeFilter = input;
                }
                m_backups.UpdateJob(job);
                m_statusToast = pl ? L"\x2713 Zapisano filtry Include / Exclude" : L"\x2713 Saved Include / Exclude filters";
                m_statusToastExpireTick = GetTickCount64() + 3000;
            }
        }
        break;
    }
    case CMD_BACKUP_DELETE_JOB: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        if (m_backups.DeleteJob(jid)) {
            auto rem = m_backups.SnapshotJobs();
            m_backupSelectedJobId = rem.empty() ? 0 : rem.front().id;
            m_statusToast = m_lang == Lang::PL ? L"\x2713 Usunięto zadanie kopii zapasowej" : L"\x2713 Deleted backup job";
            m_statusToastExpireTick = GetTickCount64() + 2800;
        }
        break;
    }
    case CMD_BACKUP_TOGGLE_ENABLE: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        BackupJob job;
        if (m_backups.GetJobById(jid, job)) {
            job.enabled = !job.enabled;
            m_backups.UpdateJob(job);
        }
        break;
    }
    case CMD_BACKUP_TOGGLE_AVAIL: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        BackupJob job;
        if (m_backups.GetJobById(jid, job)) {
            job.whenTargetAvailable = !job.whenTargetAvailable;
            m_backups.UpdateJob(job);
        }
        break;
    }
    case CMD_BACKUP_TOGGLE_RCLONE: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        BackupJob job;
        if (m_backups.GetJobById(jid, job)) {
            job.useRclone = !job.useRclone;
            m_backups.UpdateJob(job);
        }
        break;
    }
    case CMD_BACKUP_CYCLE_SCHED: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        BackupJob job;
        if (m_backups.GetJobById(jid, job)) {
            job.scheduleMinutes = BackupManager::CycleScheduleMinutes(job.scheduleMinutes);
            m_backups.UpdateJob(job);
        }
        break;
    }
    case CMD_BACKUP_RUN_NOW:
    case CMD_BACKUP_DRY_RUN: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_backupSelectedJobId;
        bool dry = (cmdId == CMD_BACKUP_DRY_RUN);
        m_backups.StartJobAsync(jid, dry);
        m_statusToast = dry
            ? (m_lang == Lang::PL ? L"\xD83D\xDD0D Uruchomiono symulację (Dry-Run) w tle..." : L"\xD83D\xDD0D Started Dry-Run simulation in background...")
            : (m_lang == Lang::PL ? L"\x25B6 Uruchomiono synchronizację kopii zapasowej w tle..." : L"\x25B6 Started backup synchronization in background...");
        m_statusToastExpireTick = GetTickCount64() + 3600;
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_BACKUP_RUN_ALL_DUE:
        m_backups.TickScheduler();
        EnsureWorkAnimTimerState();
        break;

    // CopyHandler-grade Transfer Engine & Queue ("Transfery")
    case CMD_TAB_TRANSFERS:
        m_activeRibbonTab = RibbonTab::Transfers;
        m_ribbonCollapsed = false;
        m_viewMode = ViewMode::Hardware;
        m_hwScrollY = 0.0f;
        EnsureWorkAnimTimerState();
        break;
    case CMD_XFER_PAUSE_RESUME_ACTIVE: {
        bool nowPaused = m_transfers.TogglePauseActive();
        const bool pl = (m_lang == Lang::PL);
        m_statusToast = nowPaused
            ? (pl ? L"\x23F8 Wstrzymano aktywne transfery (kliknij Wznów aby kontynuować)" : L"\x23F8 Paused active transfers (click Resume to continue)")
            : (pl ? L"\x25B6 Wznowiono transfery" : L"\x25B6 Resumed transfers");
        m_statusToastExpireTick = GetTickCount64() + 3000;
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_XFER_CANCEL_ACTIVE:
        m_transfers.CancelActive();
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    case CMD_XFER_PAUSE_ALL:
        m_transfers.PauseAll();
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    case CMD_XFER_RESUME_ALL:
        m_transfers.ResumeAll();
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    case CMD_XFER_RETRY_ALL_FAILED: {
        int n = m_transfers.RetryAllFailed();
        const bool pl = (m_lang == Lang::PL);
        m_statusToast = (n > 0)
            ? ((pl ? L"\x21BB Ponowiono zadania z błędami (" : L"\x21BB Retrying jobs with errors (") + std::to_wstring(n) + L")")
            : (pl ? L"\x2713 Brak błędnych zadań do ponowienia" : L"\x2713 No failed jobs to retry");
        m_statusToastExpireTick = GetTickCount64() + 3000;
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_XFER_CLEAR_FINISHED:
        m_transfers.ClearFinishedJobs();
        UpdateTaskbarProgress();
        break;
    case CMD_XFER_CYCLE_QUEUE_MODE: {
        TransferConfig c = m_transfers.GetConfig();
        c.queueMode = static_cast<TransferQueueMode>((static_cast<int>(c.queueMode) + 1) % 3);
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_CYCLE_CONFLICT: {
        TransferConfig c = m_transfers.GetConfig();
        c.conflictPolicy = static_cast<TransferConflictPolicy>((static_cast<int>(c.conflictPolicy) + 1) % 5);
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_CYCLE_VERIFY: {
        TransferConfig c = m_transfers.GetConfig();
        c.verifyMode = static_cast<TransferVerifyMode>((static_cast<int>(c.verifyMode) + 1) % 3);
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_CYCLE_BUFFER: {
        static const uint32_t kBufs[] = { 0, 1024, 4096, 8192, 16384, 32768 };
        TransferConfig c = m_transfers.GetConfig();
        size_t next = 0;
        for (size_t i = 0; i < std::size(kBufs); ++i) {
            if (kBufs[i] == c.bufferSizeKB) { next = (i + 1) % std::size(kBufs); break; }
        }
        c.bufferSizeKB = kBufs[next];
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_CYCLE_WORKERS: {
        static const uint32_t kWrk[] = { 0, 1, 2, 4, 8, 16 };
        TransferConfig c = m_transfers.GetConfig();
        size_t next = 0;
        for (size_t i = 0; i < std::size(kWrk); ++i) {
            if (kWrk[i] == c.workerThreads) { next = (i + 1) % std::size(kWrk); break; }
        }
        c.workerThreads = kWrk[next];
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_TOGGLE_PARTFILE: {
        TransferConfig c = m_transfers.GetConfig();
        c.usePartFiles = !c.usePartFiles;
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_TOGGLE_UNBUFFERED: {
        TransferConfig c = m_transfers.GetConfig();
        c.unbufferedLargeFiles = !c.unbufferedLargeFiles;
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_CYCLE_SPEED_LIMIT: {
        static const uint32_t kLims[] = { 0, 500, 100, 50, 10 };
        TransferConfig c = m_transfers.GetConfig();
        size_t next = 0;
        for (size_t i = 0; i < std::size(kLims); ++i) {
            if (kLims[i] == c.speedLimitMBps) { next = (i + 1) % std::size(kLims); break; }
        }
        c.speedLimitMBps = kLims[next];
        m_transfers.SetConfig(c);
        SaveUiSettings();
        break;
    }
    case CMD_XFER_SELECT_JOB:
        m_xferSelectedJobId = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_hwActionIndex;
        break;
    case CMD_XFER_JOB_PAUSE_RESUME: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_xferSelectedJobId;
        m_transfers.TogglePauseJob(jid);
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_XFER_JOB_FORCE_START: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_xferSelectedJobId;
        m_transfers.ForceStartJob(jid);
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_XFER_JOB_BUMP_TOP: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_xferSelectedJobId;
        m_transfers.BumpJobToTop(jid);
        break;
    }
    case CMD_XFER_JOB_RETRY_FAILED: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_xferSelectedJobId;
        m_transfers.RetryFailedInJob(jid);
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_XFER_JOB_CANCEL_REMOVE: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_xferSelectedJobId;
        m_transfers.CancelOrRemoveJob(jid);
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        break;
    }
    case CMD_XFER_JOB_CYCLE_CONFLICT: {
        int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_xferSelectedJobId;
        auto snaps = m_transfers.SnapshotJobs();
        for (const auto& s : snaps) {
            if (s.id == jid) {
                auto nextPol = static_cast<TransferConflictPolicy>((static_cast<int>(s.conflictPolicy) + 1) % 5);
                m_transfers.SetJobConflictPolicy(jid, nextPol);
                break;
            }
        }
        break;
    }
    case CMD_XFER_JOB_OPEN_DST: {
        if (!m_hwActionArg.empty()) {
            NavigateTo(m_hwActionArg, true);
            return;
        }
        break;
    }
    case CMD_CTX_CHECK_LOCKS: {
        if (IsTransfersView()) {
            const int jid = !m_hwActionArg.empty() ? _wtoi(m_hwActionArg.c_str()) : m_xferSelectedJobId;
            if (jid > 0) OpenLockInspectorForTransferJob(jid);
            break;
        }
        auto paths = GetSelectedPaths();
        if (paths.empty() && !m_currentPath.empty()) paths.push_back(m_currentPath);
        OpenLockInspectorForPaths(paths);
        break;
    }
    case CMD_XFER_NEW_TRANSFER_DLG: {
        const bool pl = (m_lang == Lang::PL);
        std::wstring defaultSrc = (!m_currentPath.empty() && m_currentPath != L"THIS_PC") ? m_currentPath : L"";
        auto sel = GetSelectedPaths();
        if (!sel.empty()) defaultSrc = sel[0];
        std::wstring defaultDst = (!m_otherPane.currentPath.empty() && m_otherPane.currentPath != L"THIS_PC")
            ? m_otherPane.currentPath : L"";
        std::wstring initStr = defaultSrc + L"|" + defaultDst;
        std::wstring input;
        if (PromptCustomInputDialog(
                m_hwnd, m_hInstance, m_editFont,
                pl ? L"Nowe zadanie transferu (CopyHandler Engine)" : L"New Transfer Job (CopyHandler Engine)",
                pl ? L"Podaj: Ścieżka źródłowa|Folder docelowy:" : L"Enter: Source path|Destination folder:",
                initStr.c_str(), pl, input)) {
            size_t bar = input.find(L'|');
            if (bar != std::wstring::npos) {
                std::wstring sPath = PathUtils::Trim(input.substr(0, bar));
                std::wstring dPath = PathUtils::Trim(input.substr(bar + 1));
                if (!sPath.empty() && !dPath.empty()) {
                    StartManagedTransfer({ sPath }, dPath, false, false);
                }
            }
        }
        break;
    }
    case CMD_CTX_PASTE_VERIFIED:
        PasteIntoCurrent(true);
        break;
    case CMD_MON_RANGE:
        m_monRangeIdx = std::clamp(m_hwActionIndex, 0, 4);
        m_monForceReload = true;
        break;
    case CMD_MON_INTERVAL: {
        static const int kIntervals[] = { 15, 30, 60, 300 };
        MonitorSettings ms = MonitorStore::LoadSettings();
        size_t next = 0;
        for (size_t i = 0; i < std::size(kIntervals); ++i) {
            if (kIntervals[i] == ms.intervalSec) { next = (i + 1) % std::size(kIntervals); break; }
        }
        ms.intervalSec = kIntervals[next];
        MonitorStore::SaveSettings(ms);
        m_monForceReload = true;
        break;
    }
    case CMD_MON_RETENTION: {
        static const int kRetention[] = { 7, 30, 90, 365 };
        MonitorSettings ms = MonitorStore::LoadSettings();
        size_t next = 0;
        for (size_t i = 0; i < std::size(kRetention); ++i) {
            if (kRetention[i] == ms.retentionDays) { next = (i + 1) % std::size(kRetention); break; }
        }
        ms.retentionDays = kRetention[next];
        MonitorStore::SaveSettings(ms);
        m_monForceReload = true;
        break;
    }
    case CMD_MON_OPENDIR:
        ShellExecuteW(m_hwnd, L"open", MonitorStore::DataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_MON_REFRESH:
        m_monForceReload = true;
        break;

    // "Programy" tab: installed programs, add / remove
    case CMD_TAB_PROGRAMS:
        m_activeRibbonTab = RibbonTab::Programs;
        m_ribbonCollapsed = false;
        m_viewMode = ViewMode::Hardware;   // hosted by the card-hit dashboard view
        m_hwScrollY = 0.0f;
        m_progLoaded = false;              // always show a fresh list when the tab is opened
        EnsureWorkAnimTimerState();
        break;
    case CMD_PROG_REFRESH:
        m_progLoaded = false;
        break;
    case CMD_PROG_SELECT:
        m_progSelectedKey = m_hwActionArg;
        break;
    case CMD_PROG_SORT:
        if (m_progSortCol == m_hwActionIndex) {
            m_progSortAsc = !m_progSortAsc;
        } else {
            m_progSortCol = m_hwActionIndex;
            m_progSortAsc = (m_progSortCol != 3);   // size: biggest first
        }
        m_programs.Sort(m_progSortCol, m_progSortAsc);
        break;
    case CMD_PROG_ADD: {
        wchar_t fileBuf[MAX_PATH * 2] = {};
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = m_hwnd;
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        const wchar_t* filterPl = L"Instalatory (*.exe;*.msi;*.msix;*.appx)\0*.exe;*.msi;*.msix;*.appx\0Wszystkie pliki (*.*)\0*.*\0";
        const wchar_t* filterEn = L"Installers (*.exe;*.msi;*.msix;*.appx)\0*.exe;*.msi;*.msix;*.appx\0All files (*.*)\0*.*\0";
        ofn.lpstrFilter = (m_lang == Lang::PL) ? filterPl : filterEn;
        ofn.lpstrTitle = (m_lang == Lang::PL) ? L"Wybierz instalator programu" : L"Choose a program installer";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
        if (GetOpenFileNameW(&ofn)) {
            const bool installStarted = ProgramInventory::InstallFromFile(m_hwnd, fileBuf);
            if (installStarted) AppLog::Ok(L"Programs", std::wstring(L"Installer started: ") + fileBuf);
            else AppLog::Error(L"Programs", std::wstring(L"Could not start the installer: ") + fileBuf);
            if (installStarted) {
                m_statusToast = (m_lang == Lang::PL ? L"\x2795 Uruchomiono instalator: " : L"\x2795 Installer started: ") + PathUtils::GetFileName(fileBuf);
                ScheduleProgramsRefresh(15);
            } else {
                m_statusToast = m_lang == Lang::PL ? L"Nie udało się uruchomić instalatora" : L"Could not start the installer";
            }
            m_statusToastExpireTick = GetTickCount64() + 4000;
        }
        break;
    }
    case CMD_PROG_UNINSTALL:
    case CMD_PROG_UNINSTALL_ROW: {
        if (cmdId == CMD_PROG_UNINSTALL_ROW) m_progSelectedKey = m_hwActionArg;
        const InstalledProgram* prog = m_programs.Find(m_progSelectedKey);
        if (!prog) {
            m_statusToast = m_lang == Lang::PL ? L"Zaznacz program na liście, aby go odinstalować" : L"Select a program in the list first";
            m_statusToastExpireTick = GetTickCount64() + 2800;
            break;
        }
        if (!prog->canUninstall) {
            m_statusToast = m_lang == Lang::PL ? L"Ten program nie udostępnia dezinstalatora" : L"This program does not provide an uninstaller";
            m_statusToastExpireTick = GetTickCount64() + 2800;
            break;
        }
        std::wstring q = (m_lang == Lang::PL ? L"Czy odinstalować program:\n\n" : L"Uninstall this program?\n\n") + prog->name +
                         (prog->version.empty() ? L"" : (L"  (" + prog->version + L")")) + L"?";
        if (MessageBoxW(m_hwnd, q.c_str(), m_lang == Lang::PL ? L"Odinstaluj program" : L"Uninstall program", MB_YESNO | MB_ICONQUESTION) != IDYES) break;
        const bool uninstallStarted = ProgramInventory::Uninstall(m_hwnd, *prog);
        if (uninstallStarted) AppLog::Ok(L"Programs", L"Uninstaller started: " + prog->name);
        else AppLog::Error(L"Programs", L"Could not start the uninstaller of: " + prog->name);
        if (uninstallStarted) {
            m_statusToast = (m_lang == Lang::PL ? L"\xD83D\xDDD1 Uruchomiono dezinstalator: " : L"\xD83D\xDDD1 Uninstaller started: ") + prog->name;
            ScheduleProgramsRefresh(15);
        } else {
            m_statusToast = m_lang == Lang::PL ? L"Nie udało się uruchomić dezinstalatora" : L"Could not start the uninstaller";
        }
        m_statusToastExpireTick = GetTickCount64() + 4000;
        break;
    }
    case CMD_PROG_APPWIZ:
        ShellExecuteW(m_hwnd, L"open", L"appwiz.cpl", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_PROG_SETTINGS:
        ShellExecuteW(m_hwnd, L"open", L"ms-settings:appsfeatures", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_PROG_OPENLOC: {
        const InstalledProgram* prog = m_programs.Find(m_progSelectedKey);
        if (prog && !prog->installLocation.empty()) {
            ShellExecuteW(m_hwnd, L"open", prog->installLocation.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            m_statusToast = m_lang == Lang::PL ? L"Brak zapisanego folderu instalacji dla tego programu" : L"No install folder recorded for this program";
            m_statusToastExpireTick = GetTickCount64() + 2800;
        }
        break;
    }
    case CMD_HW_RELAUNCH_ADMIN: {
        wchar_t selfExe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, selfExe, MAX_PATH);
        // Standard UAC elevation prompt; the current (non-elevated) window closes once the new one starts.
        HINSTANCE r = ShellExecuteW(m_hwnd, L"runas", selfExe, nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(r) > 32) {
            PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        }
        break;
    }
    case CMD_HW_TOGGLE_LIVE:
        m_hwLiveRefresh = !m_hwLiveRefresh;
        EnsureWorkAnimTimerState();
        break;
    case CMD_HW_BENCH_CPU: {
        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        m_hwInspector.RunCpuBenchmark();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        wchar_t bmsg[256] = {};
        swprintf_s(bmsg, m_lang == Lang::PL
            ? L"\x26A1 Benchmark CPU: Single %.2f GOPS  \x2022  Multi %.2f GOPS  (MP x%.1f)"
            : L"\x26A1 CPU Benchmark: Single %.2f GOPS  \x2022  Multi %.2f GOPS  (MP x%.1f)",
            m_hwInspector.GetCpu().benchSingleCoreGops,
            m_hwInspector.GetCpu().benchMultiCoreGops,
            m_hwInspector.GetCpu().benchMpRatio);
        m_statusToast = bmsg;
        m_statusToastExpireTick = GetTickCount64() + 4500;
        break;
    }
    case CMD_HW_BENCH_RAM: {
        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        m_hwInspector.RunRamBenchmark();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        wchar_t rmsg[256] = {};
        swprintf_s(rmsg, m_lang == Lang::PL
            ? L"\x26A1 Benchmark RAM: Odczyt %.1f GB/s  \x2022  Zapis %.1f GB/s  \x2022  Kopia %.1f GB/s"
            : L"\x26A1 RAM Benchmark: Read %.1f GB/s  \x2022  Write %.1f GB/s  \x2022  Copy %.1f GB/s",
            m_hwInspector.GetRam().benchReadGBps,
            m_hwInspector.GetRam().benchWriteGBps,
            m_hwInspector.GetRam().benchCopyGBps);
        m_statusToast = rmsg;
        m_statusToastExpireTick = GetTickCount64() + 4500;
        break;
    }
    case CMD_HW_COPY_REPORT: {
        std::wstring rep = m_hwInspector.BuildFullTextReport(m_lang);
        if (!rep.empty() && OpenClipboard(m_hwnd)) {
            EmptyClipboard();
            size_t bytes = (rep.size() + 1) * sizeof(wchar_t);
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (hMem) {
                void* ptr = GlobalLock(hMem);
                if (ptr) {
                    std::memcpy(ptr, rep.c_str(), bytes);
                    GlobalUnlock(hMem);
                    SetClipboardData(CF_UNICODETEXT, hMem);
                }
            }
            CloseClipboard();
            m_statusToast = m_lang == Lang::PL ? L"\x2713 Skopiowano pełny raport sprzętowy PRO do schowka!" : L"\x2713 Copied full PRO hardware report to clipboard!";
            m_statusToastExpireTick = GetTickCount64() + 3200;
        }
        break;
    }
    case CMD_HW_SAVE_REPORT: {
        std::wstring rep = m_hwInspector.BuildFullTextReport(m_lang);
        std::wstring folder = (m_currentPath.empty() || m_currentPath == L"THIS_PC" || FtpClient::IsFtpPath(m_currentPath)) ? L"C:\\" : m_currentPath;
        wchar_t fileBuf[MAX_PATH] = {};
        std::wstring defaultFile = PathUtils::EnsureTrailingSlash(folder) + (m_lang == Lang::PL ? L"Raport_Sprzetowy_PRO.html" : L"Hardware_Report_PRO.html");
        wcsncpy_s(fileBuf, defaultFile.c_str(), _TRUNCATE);

        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = m_hwnd;
        ofn.lpstrFilter = m_lang == Lang::PL
            ? L"Raport HTML (*.html)\0*.html\0Raport tekstowy (*.txt)\0*.txt\0Wszystkie pliki (*.*)\0*.*\0"
            : L"HTML Report (*.html)\0*.html\0Text Report (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        ofn.lpstrDefExt = L"html";

        std::wstring outPath = defaultFile;
        if (GetSaveFileNameW(&ofn)) {
            outPath = fileBuf;
        } else if (CommDlgExtendedError() != 0) {
            outPath = defaultFile;
        } else {
            break;
        }

        std::wstring ext = PathUtils::GetExtensionLower(outPath);
        bool asHtml = (ext == L".html" || ext == L".htm");

        std::wstring finalDoc;
        if (asHtml) {
            std::wstring escaped;
            escaped.reserve(rep.size() + 512);
            for (wchar_t ch : rep) {
                if (ch == L'&') escaped += L"&amp;";
                else if (ch == L'<') escaped += L"&lt;";
                else if (ch == L'>') escaped += L"&gt;";
                else escaped.push_back(ch);
            }
            finalDoc =
                L"<!DOCTYPE html>\r\n<html lang=\"en\"><head><meta charset=\"utf-8\">\r\n"
                L"<title>Explorer2 PRO \x2014 Hardware Workstation Report</title>\r\n"
                L"<style>\r\n"
                L"  body { background:#0D131F; color:#E2E8F0; font-family:'Cascadia Mono','Consolas',monospace; margin:0; padding:32px; }\r\n"
                L"  .card { max-width:1120px; margin:0 auto; background:#131C2E; border:1px solid #26354D; border-radius:12px; padding:28px 34px; box-shadow:0 16px 40px rgba(0,0,0,0.45); }\r\n"
                L"  h1 { margin:0 0 8px 0; font-family:'Segoe UI',sans-serif; font-size:22px; color:#38BDF8; letter-spacing:0.4px; }\r\n"
                L"  .sub { font-family:'Segoe UI',sans-serif; font-size:13px; color:#94A3B8; margin-bottom:20px; }\r\n"
                L"  pre { margin:0; font-size:13px; line-height:1.55; color:#F1F5F9; white-space:pre-wrap; word-break:break-word; }\r\n"
                L"</style></head><body>\r\n"
                L"<div class=\"card\">\r\n"
                L"  <h1>\x26A1 Explorer2 PRO \x2014 Hardware &amp; Sensor Workstation Report</h1>\r\n"
                L"  <div class=\"sub\">Generated by Explorer2 Hardware Inspector</div>\r\n"
                L"  <pre>" + escaped + L"</pre>\r\n"
                L"</div></body></html>\r\n";
        } else {
            finalDoc = rep;
        }

        int utf8Len = WideCharToMultiByte(CP_UTF8, 0, finalDoc.c_str(), static_cast<int>(finalDoc.size()), nullptr, 0, nullptr, nullptr);
        if (utf8Len > 0) {
            std::string utf8(utf8Len, '\0');
            WideCharToMultiByte(CP_UTF8, 0, finalDoc.c_str(), static_cast<int>(finalDoc.size()), utf8.data(), utf8Len, nullptr, nullptr);
#ifdef _WIN32
            std::ofstream ofs(outPath, std::ios::binary);
#else
            std::ofstream ofs(PathUtils::WideToUtf8(outPath), std::ios::binary);
#endif
            if (ofs) {
                ofs.write(utf8.data(), utf8.size());
                ofs.close();
                m_statusToast = (m_lang == Lang::PL ? L"\xD83D\xDCBE Zapisano: " : L"\xD83D\xDCBE Saved: ") + outPath;
                m_statusToastExpireTick = GetTickCount64() + 3800;
                if (asHtml) {
                    ShellExecuteW(m_hwnd, L"open", outPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                } else {
                    ShellExecuteW(m_hwnd, L"open", L"notepad.exe", (L"\"" + outPath + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
                }
            }
        }
        break;
    }
    case CMD_HW_OPEN_DEVMGR:
        ShellExecuteW(m_hwnd, L"open", L"devmgmt.msc", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_HW_OPEN_TASKMGR:
        ShellExecuteW(m_hwnd, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_HW_OPEN_MSINFO:
        ShellExecuteW(m_hwnd, L"open", L"msinfo32.exe", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_HW_OPEN_DXDIAG:
        ShellExecuteW(m_hwnd, L"open", L"dxdiag.exe", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case CMD_HW_BACK_TO_FILES:
        m_viewMode = m_lastNonViewerMode;
        m_activeRibbonTab = RibbonTab::Home;
        EnsureWorkAnimTimerState();
        break;
    case CMD_IMG_TOOL_MENU: {
        POINT pt = {};
        GetCursorPos(&pt);
        for (const auto& hit : m_ribbonHits) {
            if (hit.id == CMD_IMG_TOOL_MENU) {
                POINT bpt = ClientDipToScreen(hit.rect.left, hit.rect.bottom);
                pt = bpt;
                break;
            }
        }
        ShowImageToolsMenu(pt.x, pt.y, m_focusedIndex);
        break;
    }
    case CMD_CTX_ROTATE_CW:
    case CMD_CTX_ROTATE_CCW:
    case CMD_IMG_TOGGLE_OVERWRITE:
    case CMD_IMG_SCALE_75:
    case CMD_IMG_SCALE_50:
    case CMD_IMG_SCALE_33:
    case CMD_IMG_SCALE_25:
    case CMD_IMG_SCALE_CUSTOM:
    case CMD_IMG_MAXDIM_3840:
    case CMD_IMG_MAXDIM_2560:
    case CMD_IMG_MAXDIM_1920:
    case CMD_IMG_MAXDIM_1280:
    case CMD_IMG_MAXDIM_1024:
    case CMD_IMG_MAXDIM_512:
    case CMD_IMG_TARGET_5MB:
    case CMD_IMG_TARGET_2MB:
    case CMD_IMG_TARGET_1MB:
    case CMD_IMG_TARGET_500KB:
    case CMD_IMG_TARGET_250KB:
    case CMD_IMG_TARGET_100KB:
    case CMD_IMG_TARGET_CUSTOM:
    case CMD_IMG_FLIP_H:
    case CMD_IMG_FLIP_V:
    case CMD_IMG_ROTATE_180:
    case CMD_IMG_CONVERT_JPG_92:
    case CMD_IMG_CONVERT_JPG_80:
    case CMD_IMG_CONVERT_PNG:
    case CMD_IMG_CONVERT_BMP:
        HandleImageToolCommand(cmdId, m_focusedIndex);
        break;
    case CMD_FTP_CONNECT_DLG: {
        const bool pl = (m_lang == Lang::PL);
        std::wstring initialUrl = FtpClient::IsFtpPath(m_currentPath) ? m_currentPath : L"ftp://anonymous@ftp.gnu.org/";
        auto bookmarks = FtpClient::LoadBookmarks();
        if (!FtpClient::IsFtpPath(m_currentPath) && !bookmarks.empty()) {
            initialUrl = bookmarks.front().url;
        }
        std::wstring inputUrl;
        if (PromptCustomInputDialog(
                m_hwnd, m_hInstance, m_editFont,
                pl ? L"Połącz z serwerem FTP (główny lub podzielony panel)" : L"Connect to FTP Server (Main or Split Pane)",
                pl ? L"Podaj adres FTP (np. ftp://user:haslo@host:21/sciezka):" : L"Enter FTP URL (e.g. ftp://user:pass@host:21/path):",
                initialUrl.c_str(), pl, inputUrl))
        {
            while (!inputUrl.empty() && (inputUrl.front() == L' ' || inputUrl.front() == L'\t')) inputUrl.erase(inputUrl.begin());
            while (!inputUrl.empty() && (inputUrl.back() == L' ' || inputUrl.back() == L'\t')) inputUrl.pop_back();
            if (!inputUrl.empty() && !FtpClient::IsFtpPath(inputUrl)) {
                inputUrl = L"ftp://" + inputUrl;
            }
            FtpUrlInfo parsed;
            if (FtpClient::ParseFtpUrl(inputUrl, parsed)) {
                bool exists = false;
                for (const auto& bm : bookmarks) {
                    if (_wcsicmp(bm.url.c_str(), inputUrl.c_str()) == 0) {
                        exists = true;
                        break;
                    }
                }
                if (!exists) {
                    FtpBookmark bm;
                    bm.name = parsed.host + (parsed.remotePath != L"/" ? (L" (" + parsed.remotePath + L")") : L"");
                    bm.url = inputUrl;
                    bookmarks.insert(bookmarks.begin(), bm);
                    if (bookmarks.size() > 25) bookmarks.resize(25);
                    FtpClient::SaveBookmarks(bookmarks);
                }
                NavigateTo(inputUrl, true);
                m_statusToast = (pl ? L"\xD83C\xDF10 Połączono FTP: " : L"\xD83C\xDF10 Connected FTP: ") + parsed.host;
                m_statusToastExpireTick = GetTickCount64() + 3500;
            }
        }
        break;
    }
    case CMD_FTP_BOOKMARKS_MENU: {
        auto bookmarks = FtpClient::LoadBookmarks();
        HMENU hMenu = CreatePopupMenu();
        AppendMenuW(hMenu, MF_STRING, CMD_FTP_CONNECT_DLG,
            m_lang == Lang::PL ? L"\x2795 Nowe połączenie FTP..." : L"\x2795 New FTP Connection...");
        if (!bookmarks.empty()) {
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            for (size_t i = 0; i < bookmarks.size() && i < 35; ++i) {
                std::wstring label = L"\xD83C\xDF10 " + bookmarks[i].name + L"  —  " + bookmarks[i].url;
                AppendMenuW(hMenu, MF_STRING, CMD_BASE_FTP_BOOKMARKS + static_cast<UINT>(i), label.c_str());
            }
        }
        if (FtpClient::IsFtpPath(m_currentPath)) {
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hMenu, MF_STRING, CMD_FTP_DISCONNECT,
                m_lang == Lang::PL ? L"\x23CF Rozłącz FTP (wróć do Ten komputer)" : L"\x23CF Disconnect FTP (return to This PC)");
        }
        POINT pt = {};
        GetCursorPos(&pt);
        int sel = static_cast<int>(TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr));
        DestroyMenu(hMenu);
        if (sel == CMD_FTP_CONNECT_DLG || sel == CMD_FTP_DISCONNECT) {
            ExecuteRibbonCommand(sel);
        } else if (sel >= CMD_BASE_FTP_BOOKMARKS && sel < CMD_BASE_FTP_BOOKMARKS + static_cast<int>(bookmarks.size())) {
            const auto& bm = bookmarks[sel - CMD_BASE_FTP_BOOKMARKS];
            NavigateTo(bm.url, true);
        }
        break;
    }
    case CMD_FTP_DISCONNECT:
        NavigateTo(L"THIS_PC", true);
        break;
    case CMD_OPEN_SETTINGS_INI: {
        SaveUiSettings(true);        // the editor must find the current settings in the file
        std::wstring ini = UiSettingsPath();
        ShellExecuteW(m_hwnd, L"open", L"notepad.exe", (L"\"" + ini + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        break;
    }
    case CMD_HOME_EASY_ACCESS: {
        const bool pl = (m_lang == Lang::PL);
        HMENU hMenu = CreatePopupMenu();
        if (IsFolderPinnedToQuickAccess(m_currentPath)) {
            AppendMenuW(hMenu, MF_STRING, CMD_PIN_QUICK, pl ? L"\xD83D\xDCCC Odepnij bieżący folder z Szybkiego dostępu" : L"\xD83D\xDCCC Unpin current folder from Quick Access");
        } else {
            AppendMenuW(hMenu, MF_STRING, CMD_PIN_QUICK, pl ? L"\xD83D\xDCCC Przypnij bieżący folder do Szybkiego dostępu" : L"\xD83D\xDCCC Pin current folder to Quick Access");
        }
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_SHARE_MAP_DRIVE, pl ? L"\xD83D\xDDA7 Mapuj dysk sieciowy..." : L"\xD83D\xDDA7 Map network drive...");
        AppendMenuW(hMenu, MF_STRING, CMD_SHARE_DISCONNECT_DRIVE, pl ? L"\x23CF Odłącz dysk sieciowy..." : L"\x23CF Disconnect network drive...");
        AppendMenuW(hMenu, MF_STRING, CMD_FTP_CONNECT_DLG, pl ? L"\xD83C\xDF10 Połącz z serwerem FTP..." : L"\xD83C\xDF10 Connect to FTP server...");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_OPEN_SETTINGS_INI, pl ? L"\x2699 Otwórz plik konfiguracyjny (settings.ini)" : L"\x2699 Open configuration file (settings.ini)");
        AppendMenuW(hMenu, MF_STRING, CMD_LOG_OPEN_FOLDER, pl ? L"\xD83D\xDCC2 Otwórz folder logów aplikacji" : L"\xD83D\xDCC2 Open application logs folder");
        POINT pt = {};
        GetCursorPos(&pt);
        for (const auto& hit : m_ribbonHits) {
            if (hit.id == CMD_HOME_EASY_ACCESS) {
                POINT bpt = ClientDipToScreen(hit.rect.left, hit.rect.bottom);
                pt = bpt;
                break;
            }
        }
        int sel = static_cast<int>(TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr));
        DestroyMenu(hMenu);
        if (sel > 0 && sel != CMD_HOME_EASY_ACCESS) {
            ExecuteRibbonCommand(sel);
        }
        break;
    }
    case CMD_HELP_SHORTCUTS: {
        const bool pl = (m_lang == Lang::PL);
        const std::wstring titleStr = std::wstring(L"Explorer2 v") + E2_VERSION_FULL_WSTR +
                                      (pl ? L" — Skróty klawiszowe i funkcje" : L" — Keyboard Shortcuts & Features");
        const wchar_t* title = titleStr.c_str();
        const wchar_t* body = pl
            ? L"NAWIGACJA I KARTY:\n"
              L"  \x2022 Ctrl + T / Środkowy przycisk myszy  — Nowa karta folderu\n"
              L"  \x2022 Ctrl + W / Ctrl + Tab              — Zamknij kartę / Następna karta\n"
              L"  \x2022 Tab (w podwójnym widoku)           — Przełącz aktywny panel (L \x2194 P)\n"
              L"  \x2022 Alt + Strzałka w lewo / prawo / górę — Wstecz / Dalej / W górę\n"
              L"  \x2022 F4 / Ctrl + L                      — Edytuj pasek adresu\n"
              L"  \x2022 Ctrl + F                           — Szukaj w folderze i podfolderach\n"
              L"  \x2022 F5                                 — Odśwież widok (automatyczny watcher jest aktywny)\n\n"
              L"OPERACJE NA PLIKACH:\n"
              L"  \x2022 Ctrl + Z                           — Natychmiastowe cofnięcie usunięcia (Hardlink Undo) / zmiany nazwy\n"
              L"  \x2022 F2 / Ctrl + M                      — Zmień nazwę / Masowa zmiana nazw (Batch Rename)\n"
              L"  \x2022 Delete / Shift + Delete            — Przenieś do Kosza / Usuń trwale\n"
              L"  \x2022 Przeciągnij i upuść (Drag & Drop)  — Przenoś pliki do folderów, drzewa, kart i innych okien\n\n"
              L"PODGLĄD I MULTIMEDIA:\n"
              L"  \x2022 Alt + P                            — Przełącz prawy panel podglądu (Kod, Hex, 3D, PCB, PDF, AI/EXIF)\n"
              L"  \x2022 F11 / Spacja                       — Pełny ekran / Odtwarzaj-Pauza wideo\n"
              L"  \x2022 Kółko myszy (w Pełnym podglądzie)  - Obraz: powiększenie do 16\xD7. Wideo i audio: przewijanie co 5 s (Shift + kółko: powiększenie)\n"
              L"  \x2022 Ctrl + strzałki, M (wideo i audio) - W lewo / w prawo: 5 s wstecz / dalej. W górę / w dół: głośność. M: wycisz"
              L"\n\nUSTAWIENIA (karta Ustawienia):\n"
#ifdef _WIN32
              L"  \x2022 Ctrl i +, Ctrl i -, Ctrl i 0       - Skala interfejsu (wielkość napisów): większa, mniejsza, 100%\n"
#endif
              L"  \x2022 Otwieranie plików                  - Obrazy, wideo i audio we wbudowanym podglądzie albo w domyślnych programach systemu\n"
              L"  \x2022 Karty wstążki, Sekcje panelu nawigacji - Co widać na wstążce i w panelu po lewej; język: Polski / English"
            : L"NAVIGATION & TABS:\n"
              L"  \x2022 Ctrl + T / Middle-Click            — Open folder in new tab\n"
              L"  \x2022 Ctrl + W / Ctrl + Tab              — Close tab / Switch to next tab\n"
              L"  \x2022 Tab (in Split View)                — Switch active pane (Left \x2194 Right)\n"
              L"  \x2022 Alt + Left / Right / Up            — Back / Forward / Up directory\n"
              L"  \x2022 F4 / Ctrl + L                      — Focus address bar\n"
              L"  \x2022 Ctrl + F                           — Focus recursive search box\n"
              L"  \x2022 F5                                 — Refresh (live ReadDirectoryChangesW watcher is active)\n\n"
              L"FILE OPERATIONS:\n"
              L"  \x2022 Ctrl + Z                           — Instant Hardlink Undo for Recycle Bin delete / Batch Rename\n"
              L"  \x2022 F2 / Ctrl + M                      — Inline Rename / Multi-File Batch Rename\n"
              L"  \x2022 Delete / Shift + Delete            — Recycle Bin / Permanent delete\n"
              L"  \x2022 Drag & Drop                        — Drag items to folders, tree nodes, tabs, or external apps\n\n"
              L"PREVIEW & MEDIA:\n"
              L"  \x2022 Alt + P                            — Toggle right Preview Pane (Code, Hex, 3D, PCB, PDF, AI/EXIF)\n"
              L"  \x2022 F11 / Space                        — Fullscreen / Play-Pause media\n"
              L"  \x2022 Mouse Wheel (in FullViewer)        - Image: zoom up to 16\xD7. Video and audio: seek 5 s a notch (Shift + wheel: zoom)\n"
              L"  \x2022 Ctrl + arrows, M (video and audio) - Left / Right: 5 s back / forward. Up / Down: volume. M: mute"
              L"\n\nSETTINGS (Settings tab):\n"
#ifdef _WIN32
              L"  \x2022 Ctrl and +, Ctrl and -, Ctrl and 0 - UI scale (text size): larger, smaller, 100%\n"
#endif
              L"  \x2022 Opening files                      - Pictures, video and audio in the built-in viewer or in the system's default programs\n"
              L"  \x2022 Ribbon tabs, Navigation pane sections - What the ribbon and the pane on the left show; language: Polski / English"
              ;
        MessageBoxW(m_hwnd, body, title, MB_OK | MB_ICONINFORMATION);
        break;
    }
    case CMD_TOGGLE_THEME: {
        m_darkMode = !m_darkMode;
        SaveUiSettings();
        HMODULE hDwm = GetModuleHandleW(L"dwmapi.dll");
        if (!hDwm) hDwm = LoadLibraryW(L"dwmapi.dll");
        if (hDwm) {
            using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
            auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(hDwm, "DwmSetWindowAttribute"));
            if (fn) {
                BOOL useDark = m_darkMode ? TRUE : FALSE;
                fn(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &useDark, sizeof(useDark));
            }
        }
        m_statusToast = m_darkMode
            ? (m_lang == Lang::PL ? L"\xD83C\xDF19 Motyw ciemny (Dark Mode) WŁĄCZONY" : L"\xD83C\xDF19 Dark Mode ENABLED")
            : (m_lang == Lang::PL ? L"\x2600 Motyw jasny (Light Mode) WŁĄCZONY" : L"\x2600 Light Mode ENABLED");
        m_statusToastExpireTick = GetTickCount64() + 2800;
        break;
    }
    case CMD_BATCH_RENAME: {
        const bool pl = (m_lang == Lang::PL);
        if (m_currentPath.empty() || IsVirtualFolder(m_currentPath) || FtpClient::IsFtpPath(m_currentPath) ||
            RepoBrowser::IsRepoUrl(m_currentPath) || ArchiveExplorer::IsVirtualArchivePath(m_currentPath)) {
            m_statusToast = pl ? L"\x26A0 Wybierz pliki w lokalnym folderze do masowej zmiany nazwy" : L"\x26A0 Select files in a local folder to batch rename";
            m_statusToastExpireTick = GetTickCount64() + 3000;
            break;
        }
        std::vector<std::wstring> selected = GetSelectedPaths();
        if (selected.empty()) {
            m_statusToast = pl ? L"\x26A0 Zaznacz co najmniej 1 plik do masowej zmiany nazw (Ctrl+M)" : L"\x26A0 Select at least 1 item to batch rename (Ctrl+M)";
            m_statusToastExpireTick = GetTickCount64() + 3000;
            break;
        }
        std::wstring patternInput;
        wchar_t promptMsg[384] = {};
        swprintf_s(promptMsg, pl
            ? L"Zaznaczono %zu elementów. Szablon: [name] [ext] [###] [#] [date]  LUB  znajdź|zamień:"
            : L"%zu items selected. Template: [name] [ext] [###] [#] [date]  OR  find|replace:",
            selected.size());
        if (!PromptCustomInputDialog(
                m_hwnd, m_hInstance, m_editFont,
                pl ? L"Masowa zmiana nazw (Batch Rename — Ctrl+M)" : L"Multi-File Batch Rename (Ctrl+M)",
                promptMsg,
                L"[name]_[###][ext]", pl, patternInput))
        {
            break;
        }
        if (patternInput.empty()) break;

        SYSTEMTIME stNow = {};
        GetLocalTime(&stNow);
        wchar_t dateBuf[32] = {};
        swprintf_s(dateBuf, L"%04u-%02u-%02u", stNow.wYear, stNow.wMonth, stNow.wDay);

        auto replaceAll = [](std::wstring str, const std::wstring& from, const std::wstring& to) {
            if (from.empty()) return str;
            size_t pos = 0;
            while ((pos = str.find(from, pos)) != std::wstring::npos) {
                str.replace(pos, from.size(), to);
                pos += to.size();
            }
            return str;
        };

        size_t renamedCount = 0;
        size_t idx = 1;
        for (const auto& oldPath : selected) {
            std::wstring dir = PathUtils::GetParentPath(oldPath);
            std::wstring fullFile = PathUtils::GetFileName(oldPath);
            std::wstring ext = PathUtils::GetExtension(fullFile);
            std::wstring stem = fullFile;
            size_t dotPos = fullFile.find_last_of(L'.');
            if (dotPos != std::wstring::npos && dotPos > 0) {
                ext = fullFile.substr(dotPos);
                stem = fullFile.substr(0, dotPos);
            } else {
                ext.clear();
            }

            std::wstring newFileName;
            size_t pipePos = patternInput.find(L'|');
            if (pipePos != std::wstring::npos) {
                std::wstring findStr = patternInput.substr(0, pipePos);
                std::wstring replStr = patternInput.substr(pipePos + 1);
                newFileName = replaceAll(fullFile, findStr, replStr);
            } else {
                wchar_t num3[16] = {};
                swprintf_s(num3, L"%03zu", idx);
                wchar_t num1[16] = {};
                swprintf_s(num1, L"%zu", idx);
                newFileName = patternInput;
                newFileName = replaceAll(newFileName, L"[name]", stem);
                newFileName = replaceAll(newFileName, L"[ext]", ext);
                newFileName = replaceAll(newFileName, L"[###]", num3);
                newFileName = replaceAll(newFileName, L"[#]", num1);
                newFileName = replaceAll(newFileName, L"[date]", dateBuf);
            }

            ++idx;
            if (newFileName.empty() || newFileName == fullFile) continue;
            if (!ValidateFileName(newFileName, pl).empty()) continue;

            std::wstring newPath = PathUtils::EnsureTrailingSlash(dir) + newFileName;
            if (MoveFileExW(oldPath.c_str(), newPath.c_str(), 0)) {
                ++renamedCount;
                AppLog::Ok(L"BATCH-RENAME", oldPath + L" -> " + newPath);
            }
        }

        RefreshCurrentFolder();
        wchar_t doneMsg[192] = {};
        swprintf_s(doneMsg, pl
            ? L"\x2713 Masowa zmiana nazw: zmieniono %zu z %zu plików"
            : L"\x2713 Batch Rename complete: renamed %zu of %zu items",
            renamedCount, selected.size());
        m_statusToast = doneMsg;
        m_statusToastExpireTick = GetTickCount64() + 3800;
        break;
    }
    case CMD_SEARCH_DUPLICATES: {
        const bool pl = (m_lang == Lang::PL);
        if (m_currentPath.empty() || IsVirtualFolder(m_currentPath) || FtpClient::IsFtpPath(m_currentPath) ||
            RepoBrowser::IsRepoUrl(m_currentPath) || ArchiveExplorer::IsVirtualArchivePath(m_currentPath)) {
            m_statusToast = pl ? L"\x26A0 Otwórz lokalny folder, aby wyszukać duplikaty plików" : L"\x26A0 Open a local folder to scan for duplicate files";
            m_statusToastExpireTick = GetTickCount64() + 3200;
            break;
        }
        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        std::map<uint64_t, std::vector<FileEntry>> bySize;
        std::vector<std::wstring> dirQueue = { m_currentPath };
        size_t scannedFiles = 0;
        size_t scannedFolders = 0;

        while (!dirQueue.empty() && scannedFiles < 35000) {
            std::wstring curDir = dirQueue.back();
            dirQueue.pop_back();
            ++scannedFolders;
            auto entries = m_fileEngine.EnumerateDirectory(curDir, m_showHidden, m_showExtensions, m_lang);
            for (auto& e : entries) {
                if (e.isDirectory) {
                    // A linked folder (symlink, junction) is not entered: through it the same files would be listed
                    // twice, each the "duplicate" of itself, and deleting the "extra copy" would delete the only one
                    if (m_searchOpts.recursive && !(e.attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                        dirQueue.push_back(e.fullPath);
                    }
                } else if (e.size > 0) {
                    bySize[e.size].push_back(std::move(e));
                    ++scannedFiles;
                }
            }
        }

        auto computeFastFileSignature = [](const std::wstring& path, uint64_t fileSize) -> uint64_t {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) return 0;

            uint64_t hash = 14695981039346656037ULL;
            auto hashBytes = [&](const uint8_t* buf, DWORD count) {
                for (DWORD i = 0; i < count; ++i) {
                    hash ^= static_cast<uint64_t>(buf[i]);
                    hash *= 1099511628211ULL;
                }
            };

            uint8_t buf[16384];
            DWORD read = 0;
            if (ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) {
                hashBytes(buf, read);
            }
            if (fileSize > sizeof(buf) * 2) {
                LARGE_INTEGER midPos = {};
                midPos.QuadPart = static_cast<LONGLONG>(fileSize / 2);
                if (SetFilePointerEx(h, midPos, nullptr, FILE_BEGIN) &&
                    ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) {
                    hashBytes(buf, read);
                }
            }
            if (fileSize > sizeof(buf)) {
                LARGE_INTEGER endPos = {};
                endPos.QuadPart = static_cast<LONGLONG>(fileSize - (std::min<uint64_t>)(fileSize, sizeof(buf)));
                if (SetFilePointerEx(h, endPos, nullptr, FILE_BEGIN) &&
                    ReadFile(h, buf, sizeof(buf), &read, nullptr) && read > 0) {
                    hashBytes(buf, read);
                }
            }
            CloseHandle(h);
            return hash == 0 ? 1 : hash;
        };

        std::vector<FileEntry> duplicates;
        size_t groupCounter = 0;
        uint64_t wastedBytes = 0;

        for (auto& [sz, group] : bySize) {
            if (group.size() < 2) continue;
            std::map<uint64_t, std::vector<FileEntry>> byHash;
            for (auto& item : group) {
                uint64_t sig = computeFastFileSignature(item.fullPath, sz);
                if (sig != 0) {
                    byHash[sig].push_back(std::move(item));
                }
            }
            for (auto& [sig, dupList] : byHash) {
                if (dupList.size() < 2) continue;
                ++groupCounter;
                wastedBytes += sz * (dupList.size() - 1);
                wchar_t tag[96] = {};
                swprintf_s(tag, pl ? L"[DUPLIKAT #%zu \x2022 %08llX] " : L"[DUPLICATE #%zu \x2022 %08llX] ",
                    groupCounter, static_cast<unsigned long long>(sig & 0xFFFFFFFFULL));
                for (auto& dupItem : dupList) {
                    dupItem.typeName = std::wstring(tag) + dupItem.fullPath;
                    duplicates.push_back(std::move(dupItem));
                }
            }
        }

        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        m_items = std::move(duplicates);
        m_isSearchActive = true;
        m_searchProgress.isRunning = false;
        m_searchProgress.isFinished = true;
        m_searchProgress.scannedFolders = scannedFolders;
        m_searchProgress.scannedFiles = scannedFiles;
        m_searchProgress.matchedCount = m_items.size();
        m_viewMode = ViewMode::Details;
        m_scrollY = 0.0f;
        m_focusedIndex = m_items.empty() ? -1 : 0;

        wchar_t msg[256] = {};
        swprintf_s(msg, pl
            ? L"\xD83D\xDD0D Duplikaty: %zu grup (%zu plików, nadmiar: %s)"
            : L"\xD83D\xDD0D Duplicates: %zu groups (%zu files, wasted: %s)",
            groupCounter, m_items.size(), PathUtils::FormatByteSize(wastedBytes).c_str());
        m_statusToast = msg;
        m_statusToastExpireTick = GetTickCount64() + 5000;
        break;
    }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ActivateFocusedOrSelectedItem() {
    if (m_focusedIndex < 0 || m_focusedIndex >= static_cast<int>(m_items.size())) return;
    const FileEntry& item = m_items[m_focusedIndex];
    if (m_currentPath == L"RECYCLE_BIN") {
        const bool pl = (m_lang == Lang::PL);
        std::wstring msg = pl
            ? (L"Czy chcesz przywrócić ten element z Kosza do pierwotnej lokalizacji?\n\n\"" + item.name + L"\"\n\x2192 " + item.originalPath)
            : (L"Do you want to restore this item from the Recycle Bin to its original location?\n\n\"" + item.name + L"\"\n\x2192 " + item.originalPath);
        if (MessageBoxW(m_hwnd, msg.c_str(), GetStrings(m_lang).navRecycleBin, MB_YESNO | MB_ICONQUESTION) == IDYES) {
            RestoreRecycleBinItems(false, m_focusedIndex);
        }
        return;
    }
    // ".img" is also what disk images are called, which Windows mounts: one that no reader here takes for an archive
    // (a GTA IMG, a raw disk image of a file system Explorer2 reads) goes to its program as before
    bool browseArchive = !item.isDirectory && ArchiveExplorer::IsArchiveExtension(item.ext);
    if (browseArchive && item.ext == L".img") {
        ArchiveSummaryInfo probe;
        browseArchive = ArchiveExplorer::InspectArchiveFile(item.fullPath, probe);
    }
    std::wstring comicFirstPage;
    if (browseArchive && !m_openImagesExternally && ArchiveReaders::IsComicBookExtension(item.ext) &&
        ArchiveReaders::FindComicFirstPage(item.fullPath, comicFirstPage)) {
        // A comic book opens on its first page, in the viewer. Its pages are the list one step back (Esc), and
        // the arrows turn them.
        std::replace(comicFirstPage.begin(), comicFirstPage.end(), L'/', L'\\');
        const size_t slash = comicFirstPage.find_last_of(L'\\');
        const std::wstring pageFolder = (slash == std::wstring::npos) ? item.fullPath
                                                                      : item.fullPath + L"\\" + comicFirstPage.substr(0, slash);
        const std::wstring pageName = (slash == std::wstring::npos) ? comicFirstPage : comicFirstPage.substr(slash + 1);
        NavigateTo(pageFolder, true, pageName);         // (`item` is gone from here on: the list was replaced)
        if (m_viewMode != ViewMode::FullViewer && m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size()) &&
            m_items[m_focusedIndex].isImage) {
            ToggleFullViewerMode();
        }
    } else if (item.isDirectory || browseArchive) {
        NavigateTo(item.fullPath, true);
    } else if ((m_viewMode == ViewMode::FullViewer) ? (item.isImage || item.isVideo || item.isAudio)
                                                    : OpensInBuiltInViewer(item, m_openImagesExternally, m_openMediaExternally)) {
        // (in the viewer itself Enter and a double-click go to full screen, whatever opens such files from the list)
        if (m_viewMode != ViewMode::FullViewer) {
            m_lastNonViewerMode = m_viewMode;
            m_viewMode = ViewMode::FullViewer;
            ResetViewerZoom();
            EnsureItemVisible(m_focusedIndex);
            SyncMediaPlayerToSelection();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            ToggleFullScreen();
        }
    } else {
        if (FtpClient::IsFtpPath(item.fullPath)) {
            std::wstring tempFile;
            if (FtpClient::DownloadFtpFileToTempCache(item.fullPath, tempFile)) {
                FileEngine::OpenFileOrProperties(m_hwnd, tempFile, false);
                return;
            }
        }
        if (RepoBrowser::IsRepoUrl(item.fullPath)) {
            // a repository file opens as a copy in the temp folder (changing it changes nothing in the repository)
            std::wstring tempFile, err;
            if (RepoBrowser::FetchFileToTemp(item.fullPath, tempFile, &err)) {
                FileEngine::OpenFileOrProperties(m_hwnd, tempFile, false);
            } else {
                m_statusToast = (m_lang == Lang::PL ? L"\x26A0 Nie udało się pobrać pliku z repozytorium: " : L"\x26A0 Could not download the file from the repository: ") + err;
                m_statusToastExpireTick = GetTickCount64() + 5000;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return;
        }
        std::wstring arcFile, innerPath;
        if (ArchiveExplorer::SplitVirtualArchivePath(item.fullPath, arcFile, innerPath) && !innerPath.empty()) {
            std::wstring tempFile;
            if (ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerPath, tempFile)) {
                FileEngine::OpenFileOrProperties(m_hwnd, tempFile, false);
                return;
            }
        }
        FileEngine::OpenFileOrProperties(m_hwnd, item.fullPath, false);
    }
}

void ExplorerApp::RestoreRecycleBinItems(bool restoreAll, int singleRowIndex) {
    const bool pl = (m_lang == Lang::PL);
    std::vector<FileEntry> targets;
    if (singleRowIndex >= 0 && singleRowIndex < static_cast<int>(m_items.size())) {
        targets.push_back(m_items[singleRowIndex]);
    } else if (restoreAll) {
        targets = m_allItems;
    } else {
        for (const auto& e : m_items) {
            if (e.isSelected) targets.push_back(e);
        }
        if (targets.empty() && m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) {
            targets.push_back(m_items[m_focusedIndex]);
        }
    }
    if (targets.empty()) return;

    m_mediaPlayer.CloseMedia();
    KillTimer(m_hwnd, ID_TIMER_MEDIA);

    std::unordered_set<std::wstring> restoredKeys;
    std::wstring lastRestoredPath;
    std::wstring failMsg;
    size_t restoredCount = 0;

    for (const auto& e : targets) {
        DWORD err = 0;
        std::wstring outPath;
        if (FileEngine::RestoreRecycleBinItem(e.fullPath, m_lang, outPath, &err)) {
            m_imageCache.EvictPath(e.fullPath);
            restoredKeys.insert(e.normKey);
            lastRestoredPath = outPath;
            ++restoredCount;
            AppLog::Ok(L"RecycleBin", L"Restored: " + e.name + L" -> " + outPath);
        } else {
            if (failMsg.size() < 600) {
                failMsg += e.name + L"  (" + SystemErrorText(err) + L")\n";
            }
            AppLog::Error(L"RecycleBin", L"Restore failed for " + e.fullPath + L": " + SystemErrorText(err));
        }
    }

    if (!restoredKeys.empty()) {
        auto wasRestored = [&](const FileEntry& e) { return restoredKeys.find(e.normKey) != restoredKeys.end(); };
        int nextFocus = m_focusedIndex;
        m_items.erase(std::remove_if(m_items.begin(), m_items.end(), wasRestored), m_items.end());
        m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(), wasRestored), m_allItems.end());
        if (!m_items.empty()) {
            nextFocus = std::clamp(nextFocus, 0, static_cast<int>(m_items.size()) - 1);
            SelectSingle(nextFocus, true);
        } else {
            m_focusedIndex = -1;
            m_anchorIndex = -1;
        }
        ClampScrollOffset();

        if (restoredCount == 1) {
            m_statusToast = (pl ? L"\x21A9 Przywrócono z Kosza: " : L"\x21A9 Restored from Recycle Bin: ") + lastRestoredPath;
        } else {
            m_statusToast = (pl ? L"\x21A9 Przywrócono z Kosza elementów: " : L"\x21A9 Restored items from Recycle Bin: ") +
                            std::to_wstring(restoredCount);
        }
        m_statusToastExpireTick = GetTickCount64() + 4200;
        EnsureWorkAnimTimerState();
        RefreshCurrentFolder();
    }

    if (!failMsg.empty()) {
        MessageBoxW(
            m_hwnd,
            ((pl ? L"Nie udało się przywrócić wszystkich elementów:\n\n" : L"Could not restore all items:\n\n") + failMsg).c_str(),
            GetStrings(m_lang).navRecycleBin,
            MB_OK | MB_ICONWARNING);
    }
}

void ExplorerApp::EmptyRecycleBinAction() {
    const bool pl = (m_lang == Lang::PL);
    m_mediaPlayer.CloseMedia();
    KillTimer(m_hwnd, ID_TIMER_MEDIA);

    SHQUERYRBINFO rbInfo = {};
    rbInfo.cbSize = sizeof(rbInfo);
    if (SUCCEEDED(SHQueryRecycleBinW(nullptr, &rbInfo)) && rbInfo.i64NumItems == 0) {
        m_statusToast = pl ? L"\xD83D\xDDD1 Kosz jest już pusty" : L"\xD83D\xDDD1 Recycle Bin is already empty";
        m_statusToastExpireTick = GetTickCount64() + 3000;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    HRESULT hr = SHEmptyRecycleBinW(m_hwnd, nullptr, 0);
    if (SUCCEEDED(hr)) {
        AppLog::Ok(L"RecycleBin", L"Emptied Windows Recycle Bin across drives");
        m_statusToast = pl ? L"\xD83D\xDDD1 Opróżniono Kosz" : L"\xD83D\xDDD1 Emptied Recycle Bin";
        m_statusToastExpireTick = GetTickCount64() + 3500;
        EnsureWorkAnimTimerState();
    }
    RefreshCurrentFolder();
}

void ExplorerApp::DeleteSelectedItems(bool permanent) {
    if (m_currentPath == L"THIS_PC") return;   // drives are not something to delete
    if (RefuseReadOnlyFolder(m_currentPath)) return;

    if (m_currentPath == L"RECYCLE_BIN") {
        // Items inside Kosz are already recycled: deleting them permanently purges both $R and $I!
        std::vector<FileEntry> targets;
        for (const auto& e : m_items) {
            if (e.isSelected) targets.push_back(e);
        }
        if (targets.empty() && m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) {
            targets.push_back(m_items[m_focusedIndex]);
        }
        if (targets.empty()) return;

        const Strings& s = GetStrings(m_lang);
        const bool pl = (m_lang == Lang::PL);
        std::wstring warnMsg = (targets.size() == 1)
            ? (pl ? (L"Czy na pewno chcesz TRWALE usunąć z Kosza:\n\n\"" + targets[0].name + L"\"?")
                  : (L"Are you sure you want to PERMANENTLY delete from the Recycle Bin:\n\n\"" + targets[0].name + L"\"?"))
            : std::wstring(s.dlgConfirmPermMsg);
        if (MessageBoxW(m_hwnd, warnMsg.c_str(), s.dlgConfirmDeleteTitle, MB_YESNO | MB_ICONWARNING) != IDYES) {
            return;
        }

        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);

        std::unordered_set<std::wstring> purgedKeys;
        std::vector<std::wstring> failedBinPaths;
        std::vector<TransferFileError> failedBinErrors;
        std::wstring failMsg;
        for (const auto& e : targets) {
            DWORD err = 0;
            m_imageCache.EvictPath(e.fullPath);
            if (FileEngine::DeleteRecycleBinItemPermanently(e.fullPath, &err)) {
                purgedKeys.insert(e.normKey);
                AppLog::Ok(L"RecycleBin", L"Purged permanently: " + e.name);
            } else {
                failedBinPaths.push_back(e.fullPath);
                if (failedBinErrors.size() < 8) {
                    failedBinErrors.push_back({ e.fullPath, L"", err, SystemErrorText(err), 0 });
                }
                if (failMsg.size() < 600) {
                    failMsg += e.name + L"  (" + SystemErrorText(err) + L")\n";
                }
            }
        }
        if (!purgedKeys.empty()) {
            auto wasPurged = [&](const FileEntry& e) { return purgedKeys.find(e.normKey) != purgedKeys.end(); };
            int nextFocus = m_focusedIndex;
            m_items.erase(std::remove_if(m_items.begin(), m_items.end(), wasPurged), m_items.end());
            m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(), wasPurged), m_allItems.end());
            if (!m_items.empty()) {
                nextFocus = std::clamp(nextFocus, 0, static_cast<int>(m_items.size()) - 1);
                SelectSingle(nextFocus, true);
            } else {
                m_focusedIndex = -1;
                m_anchorIndex = -1;
            }
            ClampScrollOffset();
            m_statusToast = s.statusDeletedPerm;
            m_statusToastExpireTick = GetTickCount64() + 3000;
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        if (!failedBinPaths.empty()) {
            LockDialogCallbacks cb;
            cb.isDeleteFailureMode = true;
            cb.failureOp = LockFailureOpKind::Delete;
            cb.failedDeleteCount = failedBinPaths.size();
            cb.deleteErrors = failedBinErrors;
            cb.retryDeleteJob = [this, failedBinPaths]() {
                for (const auto& fp : failedBinPaths) {
                    DWORD dummy = 0;
                    FileEngine::DeleteRecycleBinItemPermanently(fp, &dummy);
                }
                RefreshCurrentFolder();
            };
            cb.onAdminDeleteSucceeded = [this, pl]() {
                m_statusToast = pl ? L"\x2713 Usunięto z uprawnieniami Administratora"
                                   : L"\x2713 Deleted with Administrator privileges";
                m_statusToastExpireTick = GetTickCount64() + 3500;
                RefreshCurrentFolder();
            };
            FileLockInspector::ShowFileLockInspectorDialog(
                m_hwnd, m_hInstance, m_editFont, m_lang, failedBinPaths, cb);
        } else if (!failMsg.empty()) {
            MessageBoxW(m_hwnd, failMsg.c_str(), s.dlgConfirmDeleteTitle, MB_OK | MB_ICONWARNING);
        }
        return;
    }

    DeletePaths(GetSelectedPaths(), permanent);
}

// Deletes these items as one job of the transfer queue (to the Recycle Bin, or for good): the selection (Delete,
// Shift+Delete), or items dropped on "Kosz"
void ExplorerApp::DeletePaths(std::vector<std::wstring> toDelete, bool permanent) {
    // Whole drives and share roots are never deleted; the delete engine refuses them too
#ifndef _WIN32
    const size_t selectedCount = toDelete.size();
#endif
    toDelete.erase(std::remove_if(toDelete.begin(), toDelete.end(),
                                  [](const std::wstring& p) { return TransferManager::IsDeleteRefused(p); }),
                   toDelete.end());
#ifndef _WIN32
    if (toDelete.size() != selectedCount) {
        // On Linux a mount point inside a folder (a USB disk under /media, a share under /mnt) is refused as
        // well: say why nothing happened to it
        m_statusToast = (m_lang == Lang::PL) ? L"\x26A0 Punktu montowania (dysku, udzia\x0142u) nie usuwa si\x0119 w ca\x0142o\x015B" L"ci"
                                             : L"\x26A0 A mount point (a drive or a share) is never deleted as a whole";
        m_statusToastExpireTick = GetTickCount64() + 5000;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
#endif
    if (toDelete.empty()) return;

    // Network shares (\\server\share\...), mapped network drives (Z:\ with DRIVE_REMOTE), USB sticks and memory
    // cards, RAM disks and optical media have no Windows Recycle Bin: match standard Windows Explorer by switching
    // to permanent delete after an explicit Yes/No confirmation.
    bool autoUpgradedNoBin = false;
    std::wstring noBinLine;
    if (!permanent) {
        for (const auto& p : toDelete) {
            const auto reason = TransferManager::RecycleBinMissingReason(p);
            if (reason != TransferManager::NoRecycleBinReason::None) {
                autoUpgradedNoBin = true;
                permanent = true;
                noBinLine = NoRecycleBinLine(p, reason, m_lang == Lang::PL);
                break;
            }
        }
    }

    if (autoUpgradedNoBin) {
        const Strings& s = GetStrings(m_lang);
        std::wstring warnMsg;
        if (m_lang == Lang::PL) {
            warnMsg = (toDelete.size() == 1)
                ? (noBinLine + L"\n\nCzy na pewno chcesz TRWALE usunąć:\n\"" + PathUtils::GetFileName(toDelete[0]) + L"\"?")
                : (noBinLine + L"\n\nCzy na pewno chcesz TRWALE usunąć zaznaczone elementy (" + std::to_wstring(toDelete.size()) + L")?");
        } else {
            warnMsg = (toDelete.size() == 1)
                ? (noBinLine + L"\n\nAre you sure you want to PERMANENTLY delete:\n\"" + PathUtils::GetFileName(toDelete[0]) + L"\"?")
                : (noBinLine + L"\n\nAre you sure you want to PERMANENTLY delete the selected items (" + std::to_wstring(toDelete.size()) + L")?");
        }
        if (MessageBoxW(m_hwnd, warnMsg.c_str(), s.dlgConfirmDeleteTitle, MB_YESNO | MB_ICONWARNING) != IDYES) {
            return;
        }
    } else if (m_confirmDelete) {
        const Strings& s = GetStrings(m_lang);
        const wchar_t* msg = permanent ? s.dlgConfirmPermMsg : s.dlgConfirmRecycleMsg;
        if (MessageBoxW(m_hwnd, msg, s.dlgConfirmDeleteTitle, MB_YESNO | MB_ICONQUESTION) != IDYES) {
            return;
        }
    }

    // Release any active video/audio stream or preview pane hold before deleting so files are never locked!
    m_mediaPlayer.CloseMedia();
    KillTimer(m_hwnd, ID_TIMER_MEDIA);
    m_contentPane.SyncToSelection(nullptr, false);

    int nextFocusIdx = m_focusedIndex;

    // Build O(1) hash set of normalized path keys for strictly O(N) UI removal
    std::unordered_set<std::wstring> deleteKeys;
    deleteKeys.reserve(toDelete.size() * 2);
    for (const auto& p : toDelete) {
        m_imageCache.EvictPath(p);
        deleteKeys.insert(PathUtils::NormalizePathKey(p));
    }

    auto shouldRemove = [&](const FileEntry& e) {
        return deleteKeys.find(e.normKey) != deleteKeys.end();
    };

    const size_t shownBefore = m_items.size();
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(), shouldRemove), m_items.end());
    m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(), shouldRemove), m_allItems.end());

    // (items dropped on "Kosz" from another folder or program leave this folder's selection as it is)
    if (m_items.size() != shownBefore) {
        if (!m_items.empty()) {
            nextFocusIdx = std::clamp(nextFocusIdx, 0, static_cast<int>(m_items.size()) - 1);
            SelectSingle(nextFocusIdx, true);
            if (m_viewMode == ViewMode::FullViewer) {
                ResetViewerZoom();
            }
            EnsureItemVisible(nextFocusIdx);
        } else {
            m_focusedIndex = -1;
            m_anchorIndex = -1;
        }
    }

    ClampScrollOffset();
    InvalidateRect(m_hwnd, nullptr, FALSE);

    AppLog::Info(L"Delete", std::wstring(permanent ? L"Permanent delete queued: " : L"Move to Recycle Bin queued: ") + DescribePaths(toDelete));
    StartDeleteJob(toDelete, permanent);
}

// Hands a confirmed delete to the transfer queue, where it runs as a job with progress, pause, cancel and retry
void ExplorerApp::StartDeleteJob(const std::vector<std::wstring>& paths, bool permanent) {
    m_fileEngine.BeginDelete(paths, permanent);
    const int jobId = m_transfers.EnqueueDelete(paths, permanent);
    if (jobId == 0) {
        // Nothing usable was in the list, so nothing will be deleted: show the items again
        m_fileEngine.EndDelete(paths);
        RefreshCurrentFolder();
        return;
    }
    EnsureWorkAnimTimerState();
}

// Status line and log entry for a finished delete job. Returns true when it left failures to show.
bool ExplorerApp::ReportDeleteJobResult(const TransferCompletionEvent& ev) {
    const bool pl = (m_lang == Lang::PL);
    const Strings& s = GetStrings(m_lang);
    const std::wstring jobTag = L"Job #" + std::to_wstring(ev.jobId) + (ev.recycle ? L" (Recycle Bin)" : L" (permanent)");
    const std::wstring items = std::to_wstring(ev.doneFiles) + (pl ? L" el." : L" item(s)");

    if (ev.finalState == TransferJobState::Completed) {
        wchar_t secBuf[32] = {};
        swprintf_s(secBuf, L"%.2f s", static_cast<double>(ev.elapsedMs) / 1000.0);
        m_statusToast = L"\x2713 " + std::wstring(ev.recycle ? s.statusDeletedRecycle : s.statusDeletedPerm) + L"  \x2022  " + items;
        if (!ev.recycle) m_statusToast += L" (" + FileEngine::FormatSizeDetailed(ev.doneBytes) + L")";
        m_statusToast += std::wstring(L"  \x2022  ") + secBuf;
        m_statusToastExpireTick = GetTickCount64() + 3500;
        AppLog::Ok(L"Delete", jobTag + L" finished: " + std::to_wstring(ev.doneFiles) + L" item(s), " +
                              FileEngine::FormatSizeDetailed(ev.doneBytes) + L" in " + secBuf);
        return false;
    }
    if (ev.finalState == TransferJobState::Cancelled) {
        m_statusToast = (pl ? L"\x26A0 Anulowano usuwanie  \x2022  usunięto " : L"\x26A0 Delete cancelled  \x2022  removed ") + items;
        m_statusToastExpireTick = GetTickCount64() + 4500;
        AppLog::Warn(L"Delete", jobTag + L" cancelled after " + std::to_wstring(ev.doneFiles) + L" item(s)");
        return false;
    }

    m_statusToast = (pl ? L"\x26A0 Nie wszystko usunięto (" : L"\x26A0 Not everything was deleted (") + std::to_wstring(ev.errorCount) +
                    (pl ? L"): otwórz [Transfery], aby ponowić" : L"): open [Transfers] to retry");
    m_statusToastExpireTick = GetTickCount64() + 5500;
    AppLog::Warn(L"Delete", jobTag + L": " + std::to_wstring(ev.errorCount) + L" item(s) could not be deleted");
    for (const auto& e : ev.firstErrors) AppLog::Error(L"Delete", e.srcPath + L"  ->  " + e.message);
    return true;
}

// Tells the user which items a delete job left behind and why, instead of letting them silently reappear
void ExplorerApp::ShowDeleteFailures(const TransferCompletionEvent& ev) {
    const bool pl = (m_lang == Lang::PL);
    const Strings& s = GetStrings(m_lang);

    // When a Recycle Bin delete failed solely (or partly) because the Recycle Bin cannot hold the item(s)
    // (oversized folder, disabled Recycle Bin, or virtual/network filesystem reporting DRIVE_FIXED), offer
    // direct permanent deletion right away — matching Windows Explorer instead of stranding the user.
    if (ev.recycle && !ev.notRecyclablePaths.empty()) {
        // The reason is named for the drive (switched-off bin, no room, no bin at all): "too large" for 50 MB on
        // a USB stick only puzzled the user (forum #53)
        std::wstring prompt = pl
            ? (L"Kosz nie przyjął " + std::to_wstring(ev.notRecyclablePaths.size()) + L" element(ów):\n\n")
            : (L"The Recycle Bin did not take " + std::to_wstring(ev.notRecyclablePaths.size()) + L" item(s):\n\n");
        size_t listed = 0;
        for (const auto& np : ev.notRecyclablePaths) {
            if (listed++ >= 6) break;
            prompt += L"  \x2022 " + np + L"\n";
        }
        if (ev.notRecyclablePaths.size() > listed) prompt += L"  ...\n";
        prompt += L"\n" + RecycleBinRefusalLine(ev.notRecyclablePaths.front(), pl) + L"\n";
        prompt += pl
            ? L"\nCzy chcesz usunąć te elementy TRWALE (bez Kosza)?"
            : L"\nDo you want to PERMANENTLY delete these items now?";

        const bool confirmedPerm =
            (MessageBoxW(m_hwnd, prompt.c_str(), s.dlgConfirmDeleteTitle, MB_YESNO | MB_ICONWARNING) == IDYES);
        if (confirmedPerm) {
            m_transfers.CancelOrRemoveJob(ev.jobId);
            std::unordered_set<std::wstring> delKeys;
            delKeys.reserve(ev.notRecyclablePaths.size() * 2);
            for (const auto& np : ev.notRecyclablePaths) {
                m_imageCache.EvictPath(np);
                delKeys.insert(PathUtils::NormalizePathKey(np));
            }
            auto shouldRemove = [&](const FileEntry& fe) { return delKeys.find(fe.normKey) != delKeys.end(); };
            m_items.erase(std::remove_if(m_items.begin(), m_items.end(), shouldRemove), m_items.end());
            m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(), shouldRemove), m_allItems.end());
            ClampScrollOffset();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            AppLog::Info(L"Delete", L"Permanent delete confirmed after Recycle Bin refusal: " + DescribePaths(ev.notRecyclablePaths));
            StartDeleteJob(ev.notRecyclablePaths, /*permanent=*/true);
        }

        // If every failure in this job was a Recycle Bin refusal, we're done (no redundant error dialog)
        if (ev.notRecyclablePaths.size() >= ev.errorCount) {
            return;
        }
    }

    std::wstring msg = pl ? (std::to_wstring(ev.errorCount) + L" element(ów) nie udało się usunąć:\n\n")
                          : (std::to_wstring(ev.errorCount) + L" item(s) could not be deleted:\n\n");
    bool sawLockOrAccess = false;
    std::vector<std::wstring> failedLocalPaths;
    std::unordered_set<std::wstring> seenLocalKeys;
    auto pushUniqueLocal = [&](const std::wstring& p) {
        if (p.empty() || IsVirtualFolder(p) || FtpClient::IsFtpPath(p) || RepoBrowser::IsRepoUrl(p)) return;
        if (seenLocalKeys.insert(PathUtils::NormalizePathKey(p)).second) {
            failedLocalPaths.push_back(p);
        }
    };

    size_t shown = 0;
    for (const auto& e : ev.firstErrors) {
        if (ev.recycle && e.win32Error == ERROR_NOT_SUPPORTED && !ev.notRecyclablePaths.empty()) continue;
        pushUniqueLocal(e.srcPath);
        if (shown < 6) {
            msg += e.srcPath + L"\n    \x2192 " + e.message + L"\n";
        }
        ++shown;
        if (IsLockOrPermissionWin32Error(e.win32Error, /*includeAccessAndDir=*/true)) {
            sawLockOrAccess = true;
        }
    }
    if (shown == 0) return;

    // Include original top-level requested delete folders/files so CWD/handle locks on parent folders are caught too
    for (const auto& sp : ev.sources) {
        pushUniqueLocal(sp);
    }

    // Open the interactive Unlocker & Lock Inspector whenever a local delete failed due to a lock/permission block
    // OR whenever any failed local item still exists on disk (allowing 1-click handle unlock, process close/kill,
    // Admin UAC delete, reboot delete, or instant retry without hunting for the [Transfers] tab).
    bool anyLocalStillPresent = sawLockOrAccess;
    if (!anyLocalStillPresent) {
        for (const auto& fp : failedLocalPaths) {
            if (GetFileAttributesW(PathUtils::ToExtendedWinPath(fp).c_str()) != INVALID_FILE_ATTRIBUTES) {
                anyLocalStillPresent = true;
                break;
            }
        }
    }

    if (anyLocalStillPresent && !failedLocalPaths.empty()) {
        LockDialogCallbacks cb;
        cb.isDeleteFailureMode = true;
        cb.failureOp = LockFailureOpKind::Delete;
        cb.failedDeleteCount = ev.errorCount;
        cb.deleteErrors = ev.firstErrors;
        cb.querySelfHold = [this]() -> SelfHoldInfo {
            SelfHoldInfo sh;
            sh.mediaPath = m_mediaPlayer.GetCurrentPath();
            sh.previewPath = m_contentPane.GetPreviewStateForTesting().currentPath;
            if (!IsVirtualFolder(m_currentPath) && !FtpClient::IsFtpPath(m_currentPath) && !RepoBrowser::IsRepoUrl(m_currentPath)) {
                sh.activeFolderPath = m_currentPath;
            }
            return sh;
        };
        cb.releaseSelfHold = [this, failedLocalPaths]() {
            m_mediaPlayer.CloseMedia();
            KillTimer(m_hwnd, ID_TIMER_MEDIA);
            m_contentPane.SyncToSelection(nullptr, false);
            for (const auto& fp : failedLocalPaths) {
                m_imageCache.EvictPath(fp);
                const std::wstring curNorm = PathUtils::NormalizePathKey(m_currentPath);
                const std::wstring tgtNorm = PathUtils::NormalizePathKey(fp);
                if (!curNorm.empty() && !tgtNorm.empty() &&
                    (curNorm == tgtNorm ||
                     (curNorm.size() > tgtNorm.size() + 1u &&
                      curNorm[tgtNorm.size()] == L'\\' &&
                      curNorm.compare(0, tgtNorm.size(), tgtNorm) == 0)))
                {
                    const std::wstring parent = PathUtils::GetParentPath(fp);
                    if (!parent.empty() && parent != fp) NavigateTo(parent, true);
                }
            }
        };
        const int jobId = ev.jobId;
        cb.retryDeleteJob = [this, jobId]() {
            m_transfers.RetryFailedInJob(jobId);
            UpdateTaskbarProgress();
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        };
        cb.onAdminDeleteSucceeded = [this, jobId, pl]() {
            m_transfers.CancelOrRemoveJob(jobId);
            m_statusToast = pl ? L"\x2713 Usunięto z uprawnieniami Administratora"
                               : L"\x2713 Deleted with Administrator privileges";
            m_statusToastExpireTick = GetTickCount64() + 3500;
            RefreshCurrentFolder();
        };

        FileLockInspector::ShowFileLockInspectorDialog(
            m_hwnd, m_hInstance, m_editFont, m_lang, failedLocalPaths, cb);
        return;
    }

    if (ev.errorCount > 6) msg += L"...\n";
    msg += pl ? L"\n\nPo usunięciu przyczyny: karta [Transfery] \x2192 Ponów."
              : L"\n\nOnce the cause is gone: [Transfers] tab \x2192 Retry.";
    MessageBoxW(m_hwnd, msg.c_str(), pl ? L"Nie wszystko zostało usunięte" : L"Not everything was deleted", MB_OK | MB_ICONWARNING);
}

void ExplorerApp::ShowTransferLockFailures(const TransferCompletionEvent& ev) {
    std::vector<std::wstring> lockedPaths;
    auto pushLocal = [&](const std::wstring& p) {
        if (p.empty() || IsVirtualFolder(p) || FtpClient::IsFtpPath(p) || RepoBrowser::IsRepoUrl(p)) return;
        const std::wstring k = PathUtils::NormalizePathKey(p);
        for (const auto& ex : lockedPaths) {
            if (PathUtils::NormalizePathKey(ex) == k) return;
        }
        lockedPaths.push_back(p);
    };
    for (const auto& fe : ev.firstErrors) {
        pushLocal(fe.srcPath);
        if (!fe.dstPath.empty() && GetFileAttributesW(PathUtils::ToExtendedWinPath(fe.dstPath).c_str()) != INVALID_FILE_ATTRIBUTES) {
            pushLocal(fe.dstPath);
        }
    }
    if (ev.op == TransferOp::Move) {
        for (const auto& sp : ev.sources) pushLocal(sp);
    }
    if (lockedPaths.empty()) return;

    LockDialogCallbacks cb;
    cb.failureOp = (ev.op == TransferOp::Move) ? LockFailureOpKind::Move : LockFailureOpKind::Copy;
    cb.failedDeleteCount = ev.errorCount;
    cb.deleteErrors = ev.firstErrors;
    cb.querySelfHold = [this]() -> SelfHoldInfo {
        SelfHoldInfo sh;
        sh.mediaPath = m_mediaPlayer.GetCurrentPath();
        sh.previewPath = m_contentPane.GetPreviewStateForTesting().currentPath;
        if (!IsVirtualFolder(m_currentPath) && !FtpClient::IsFtpPath(m_currentPath) && !RepoBrowser::IsRepoUrl(m_currentPath)) {
            sh.activeFolderPath = m_currentPath;
        }
        return sh;
    };
    cb.releaseSelfHold = [this, lockedPaths]() {
        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
        m_contentPane.SyncToSelection(nullptr, false);
        for (const auto& lp : lockedPaths) {
            m_imageCache.EvictPath(lp);
            const std::wstring curNorm = PathUtils::NormalizePathKey(m_currentPath);
            const std::wstring tgtNorm = PathUtils::NormalizePathKey(lp);
            if (!curNorm.empty() && !tgtNorm.empty() &&
                (curNorm == tgtNorm ||
                 (curNorm.size() > tgtNorm.size() + 1u &&
                  (curNorm[tgtNorm.size()] == L'\\' || curNorm[tgtNorm.size()] == L'/') &&
                  curNorm.compare(0, tgtNorm.size(), tgtNorm) == 0)))
            {
                const std::wstring parent = PathUtils::GetParentPath(lp);
                if (!parent.empty() && parent != lp) NavigateTo(parent, true);
            }
        }
    };
    const int jobId = ev.jobId;
    cb.retryDeleteJob = [this, jobId]() {
        m_transfers.RetryFailedInJob(jobId);
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    };

    FileLockInspector::ShowFileLockInspectorDialog(
        m_hwnd, m_hInstance, m_editFont, m_lang, lockedPaths, cb);
}

void ExplorerApp::OpenLockInspectorForTransferJob(int jobId) {
    const bool pl = (m_lang == Lang::PL);
    const auto jobs = m_transfers.SnapshotJobs();
    const TransferJobSnapshot* found = nullptr;
    for (const auto& j : jobs) {
        if (j.id == jobId) { found = &j; break; }
    }
    if (!found) return;

    std::vector<std::wstring> targetPaths;
    auto pushLocal = [&](const std::wstring& p) {
        if (p.empty() || IsVirtualFolder(p) || FtpClient::IsFtpPath(p) || RepoBrowser::IsRepoUrl(p)) return;
        const std::wstring k = PathUtils::NormalizePathKey(p);
        for (const auto& ex : targetPaths) {
            if (PathUtils::NormalizePathKey(ex) == k) return;
        }
        targetPaths.push_back(p);
    };
    for (const auto& fe : found->errors) {
        pushLocal(fe.srcPath);
        if (!fe.dstPath.empty() && GetFileAttributesW(PathUtils::ToExtendedWinPath(fe.dstPath).c_str()) != INVALID_FILE_ATTRIBUTES) {
            pushLocal(fe.dstPath);
        }
    }
    if (found->op == TransferOp::Delete || found->op == TransferOp::Move || targetPaths.empty()) {
        for (const auto& sp : found->sources) pushLocal(sp);
    }
    if (targetPaths.empty()) {
        OpenLockInspectorForPaths(found->sources);
        return;
    }

    LockDialogCallbacks cb;
    cb.isDeleteFailureMode = (found->op == TransferOp::Delete);
    cb.failureOp = (found->op == TransferOp::Delete) ? LockFailureOpKind::Delete
                 : (found->op == TransferOp::Move)   ? LockFailureOpKind::Move
                                                     : LockFailureOpKind::Copy;
    cb.failedDeleteCount = found->errors.size();
    cb.deleteErrors = found->errors;
    cb.querySelfHold = [this]() -> SelfHoldInfo {
        SelfHoldInfo sh;
        sh.mediaPath = m_mediaPlayer.GetCurrentPath();
        sh.previewPath = m_contentPane.GetPreviewStateForTesting().currentPath;
        if (!IsVirtualFolder(m_currentPath) && !FtpClient::IsFtpPath(m_currentPath) && !RepoBrowser::IsRepoUrl(m_currentPath)) {
            sh.activeFolderPath = m_currentPath;
        }
        return sh;
    };
    cb.releaseSelfHold = [this, targetPaths]() {
        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
        m_contentPane.SyncToSelection(nullptr, false);
        for (const auto& lp : targetPaths) {
            m_imageCache.EvictPath(lp);
            const std::wstring curNorm = PathUtils::NormalizePathKey(m_currentPath);
            const std::wstring tgtNorm = PathUtils::NormalizePathKey(lp);
            if (!curNorm.empty() && !tgtNorm.empty() &&
                (curNorm == tgtNorm ||
                 (curNorm.size() > tgtNorm.size() + 1u &&
                  (curNorm[tgtNorm.size()] == L'\\' || curNorm[tgtNorm.size()] == L'/') &&
                  curNorm.compare(0, tgtNorm.size(), tgtNorm) == 0)))
            {
                const std::wstring parent = PathUtils::GetParentPath(lp);
                if (!parent.empty() && parent != lp) NavigateTo(parent, true);
            }
        }
    };
    cb.retryDeleteJob = [this, jobId]() {
        m_transfers.RetryFailedInJob(jobId);
        UpdateTaskbarProgress();
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    };
    if (found->op == TransferOp::Delete) {
        cb.onAdminDeleteSucceeded = [this, jobId, pl]() {
            m_transfers.CancelOrRemoveJob(jobId);
            m_statusToast = pl ? L"\x2713 Usunięto z uprawnieniami Administratora"
                               : L"\x2713 Deleted with Administrator privileges";
            m_statusToastExpireTick = GetTickCount64() + 3500;
            RefreshCurrentFolder();
        };
    }

    FileLockInspector::ShowFileLockInspectorDialog(
        m_hwnd, m_hInstance, m_editFont, m_lang, targetPaths, cb);
}

void ExplorerApp::OpenLockInspectorForPaths(const std::vector<std::wstring>& rawPaths) {
    const bool pl = (m_lang == Lang::PL);
    std::vector<std::wstring> localTargets;
    for (const auto& rp : rawPaths) {
        if (rp.empty() || IsVirtualFolder(rp) || FtpClient::IsFtpPath(rp) || RepoBrowser::IsRepoUrl(rp)) {
            continue;
        }
        std::wstring arcFile, innerPath;
        if (ArchiveExplorer::SplitVirtualArchivePath(rp, arcFile, innerPath) && !arcFile.empty()) {
            localTargets.push_back(arcFile);
        } else {
            localTargets.push_back(rp);
        }
    }

    if (localTargets.empty()) {
        m_statusToast = pl ? L"\x26A0 Inspektor blokad działa dla lokalnych plików i folderów"
                           : L"\x26A0 Lock Inspector works on local files and folders";
        m_statusToastExpireTick = GetTickCount64() + 3200;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    LockDialogCallbacks cb;
    cb.querySelfHold = [this]() -> SelfHoldInfo {
        SelfHoldInfo sh;
        sh.mediaPath = m_mediaPlayer.GetCurrentPath();
        sh.previewPath = m_contentPane.GetPreviewStateForTesting().currentPath;
        if (!IsVirtualFolder(m_currentPath) && !FtpClient::IsFtpPath(m_currentPath) && !RepoBrowser::IsRepoUrl(m_currentPath)) {
            sh.activeFolderPath = m_currentPath;
        }
        return sh;
    };
    cb.releaseSelfHold = [this, localTargets]() {
        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
        m_contentPane.SyncToSelection(nullptr, false);
        for (const auto& lp : localTargets) {
            m_imageCache.EvictPath(lp);
            // If Explorer2 itself is currently navigated inside a folder the user wants to unlock, step up to parent
            const std::wstring curNorm = PathUtils::NormalizePathKey(m_currentPath);
            const std::wstring tgtNorm = PathUtils::NormalizePathKey(lp);
            if (!curNorm.empty() && !tgtNorm.empty() &&
                (curNorm == tgtNorm ||
                 (curNorm.size() > tgtNorm.size() + 1u &&
                  curNorm[tgtNorm.size()] == L'\\' &&
                  curNorm.compare(0, tgtNorm.size(), tgtNorm) == 0)))
            {
                const std::wstring parent = PathUtils::GetParentPath(lp);
                if (!parent.empty() && parent != lp) NavigateTo(parent, true);
            }
        }
    };
    cb.onAdminDeleteSucceeded = [this, pl]() {
        m_statusToast = pl ? L"\x2713 Usunięto z uprawnieniami Administratora"
                           : L"\x2713 Deleted with Administrator privileges";
        m_statusToastExpireTick = GetTickCount64() + 3500;
        RefreshCurrentFolder();
    };

    FileLockInspector::ShowFileLockInspectorDialog(
        m_hwnd, m_hInstance, m_editFont, m_lang, localTargets, cb);
}

void ExplorerApp::ConfirmAndDeleteRowItem(int itemIndex, bool permanent) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(m_items.size())) return;
    if (m_currentPath == L"THIS_PC") return;
    if (RefuseReadOnlyFolder(m_currentPath)) return;

    const FileEntry itemCopy = m_items[itemIndex];
    const Strings& s = GetStrings(m_lang);

    if (m_currentPath == L"RECYCLE_BIN") {
        std::wstring prompt = (m_lang == Lang::PL)
            ? (L"Czy na pewno chcesz TRWALE usunąć z Kosza:\n\n\"" + itemCopy.name + L"\"?")
            : (L"Are you sure you want to PERMANENTLY delete from the Recycle Bin:\n\n\"" + itemCopy.name + L"\"?");
        if (MessageBoxW(m_hwnd, prompt.c_str(), s.dlgConfirmDeleteTitle, MB_YESNO | MB_ICONWARNING) != IDYES) {
            return;
        }
        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
        m_imageCache.EvictPath(itemCopy.fullPath);

        DWORD err = 0;
        if (!FileEngine::DeleteRecycleBinItemPermanently(itemCopy.fullPath, &err)) {
            const bool pl = (m_lang == Lang::PL);
            const std::wstring binItemPath = itemCopy.fullPath;
            LockDialogCallbacks cb;
            cb.isDeleteFailureMode = true;
            cb.failureOp = LockFailureOpKind::Delete;
            cb.failedDeleteCount = 1u;
            cb.deleteErrors = { { binItemPath, L"", err, SystemErrorText(err), 0 } };
            cb.retryDeleteJob = [this, binItemPath]() {
                DWORD dummy = 0;
                FileEngine::DeleteRecycleBinItemPermanently(binItemPath, &dummy);
                RefreshCurrentFolder();
            };
            cb.onAdminDeleteSucceeded = [this, pl]() {
                m_statusToast = pl ? L"\x2713 Usunięto z uprawnieniami Administratora"
                                   : L"\x2713 Deleted with Administrator privileges";
                m_statusToastExpireTick = GetTickCount64() + 3500;
                RefreshCurrentFolder();
            };
            FileLockInspector::ShowFileLockInspectorDialog(
                m_hwnd, m_hInstance, m_editFont, m_lang, { binItemPath }, cb);
            return;
        }

        const std::wstring delKey = itemCopy.normKey;
        auto shouldRemove = [&](const FileEntry& e) { return e.normKey == delKey; };
        m_items.erase(std::remove_if(m_items.begin(), m_items.end(), shouldRemove), m_items.end());
        m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(), shouldRemove), m_allItems.end());
        if (!m_items.empty()) {
            int nextFocusIdx = std::clamp(itemIndex, 0, static_cast<int>(m_items.size()) - 1);
            SelectSingle(nextFocusIdx, true);
        } else {
            m_focusedIndex = -1;
            m_anchorIndex = -1;
        }
        ClampScrollOffset();
        m_statusToast = s.statusDeletedPerm;
        m_statusToastExpireTick = GetTickCount64() + 3000;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    bool noRecycleBin = false;
    const auto noBinReason = permanent ? TransferManager::NoRecycleBinReason::None
                                       : TransferManager::RecycleBinMissingReason(itemCopy.fullPath);
    if (noBinReason != TransferManager::NoRecycleBinReason::None) {
        noRecycleBin = true;
        permanent = true;
    }
    const std::wstring noBinLine = noRecycleBin ? NoRecycleBinLine(itemCopy.fullPath, noBinReason, m_lang == Lang::PL) : std::wstring();

    std::wstring prompt;
    if (m_lang == Lang::PL) {
        if (noRecycleBin) {
            prompt = noBinLine + L"\n\nCzy na pewno chcesz TRWALE usunąć:\n\n\"" + itemCopy.name + L"\"?";
        } else {
            prompt = permanent
                ? (L"Czy na pewno chcesz TRWALE usunąć (bez Kosza):\n\n\"" + itemCopy.name + L"\"?")
                : (L"Czy przenieść do Kosza element:\n\n\"" + itemCopy.name + L"\"?");
        }
    } else {
        if (noRecycleBin) {
            prompt = noBinLine + L"\n\nAre you sure you want to PERMANENTLY delete:\n\n\"" + itemCopy.name + L"\"?";
        } else {
            prompt = permanent
                ? (L"Are you sure you want to PERMANENTLY delete:\n\n\"" + itemCopy.name + L"\"?")
                : (L"Move this item to the Recycle Bin?\n\n\"" + itemCopy.name + L"\"");
        }
    }

    UINT flags = MB_YESNO | (noRecycleBin ? MB_ICONWARNING : (permanent ? (MB_ICONWARNING | MB_DEFBUTTON2) : MB_ICONQUESTION));
    if (MessageBoxW(m_hwnd, prompt.c_str(), s.dlgConfirmDeleteTitle, flags) != IDYES) {
        return;
    }

    m_mediaPlayer.CloseMedia();
    KillTimer(m_hwnd, ID_TIMER_MEDIA);
    m_contentPane.SyncToSelection(nullptr, false);

    std::wstring delPath = itemCopy.fullPath;
    std::wstring delKey  = itemCopy.normKey;
    m_imageCache.EvictPath(delPath);

    auto shouldRemove = [&](const FileEntry& e) { return e.normKey == delKey; };
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(), shouldRemove), m_items.end());
    m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(), shouldRemove), m_allItems.end());

    if (!m_items.empty()) {
        int nextFocusIdx = std::clamp(itemIndex, 0, static_cast<int>(m_items.size()) - 1);
        SelectSingle(nextFocusIdx, true);
    } else {
        m_focusedIndex = -1;
        m_anchorIndex = -1;
    }

    ClampScrollOffset();
    InvalidateRect(m_hwnd, nullptr, FALSE);

    AppLog::Info(L"Delete", std::wstring(permanent ? L"Permanent delete queued: " : L"Move to Recycle Bin queued: ") + DescribePaths({ delPath }));
    StartDeleteJob({ delPath }, permanent);
}

void ExplorerApp::PerformUndoDelete() {
    std::wstring restoredDir;
    if (m_fileEngine.UndoLastDelete(restoredDir)) {
        const Strings& s = GetStrings(m_lang);
        m_statusToast = s.statusRestored;
        m_statusToastExpireTick = GetTickCount64() + 3500;
        AppLog::Ok(L"Delete", L"Undo: restored the last deleted item(s) to " + restoredDir);
        RefreshCurrentFolder();
        // UndoLastDelete forgot the known sizes above what came back
        AskAgainForForgottenSizes();
        SyncFolderSizesFromCache();
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    } else {
        AppLog::Warn(L"Delete", L"Undo: nothing to restore");
    }
}

void ExplorerApp::CopySelected(bool isCut) {
    if (m_currentPath == L"RECYCLE_BIN") {
        const bool pl = (m_lang == Lang::PL);
        m_statusToast = pl ? L"\x26A0 Użyj [Przywróć], aby odzyskać elementy z Kosza"
                           : L"\x26A0 Use [Restore] to recover items from the Recycle Bin";
        m_statusToastExpireTick = GetTickCount64() + 3200;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    auto paths = GetSelectedPaths();
    if (paths.empty()) return;

    if (FileEngine::CopyFilesToClipboard(m_hwnd, paths, isCut)) {
        AppLog::Info(L"Clipboard", std::wstring(isCut ? L"Cut: " : L"Copied: ") + DescribePaths(paths));
        for (auto& item : m_items) {
            item.isCut = isCut && item.isSelected;
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ExplorerApp::PasteIntoCurrent(bool forceVerifyXxHash) {
    PasteInto(m_currentPath, forceVerifyXxHash);
}

void ExplorerApp::PasteInto(const std::wstring& targetDir, bool forceVerifyXxHash) {
    if (targetDir.empty() || IsVirtualFolder(targetDir)) return;

    std::vector<std::wstring> srcPaths;
    bool isMove = false;
    if (!FileEngine::ReadFilesFromClipboard(m_hwnd, srcPaths, isMove) || srcPaths.empty()) {
        AppLog::Warn(L"Paste", L"Paste into " + targetDir + L" skipped (clipboard has no files)");
        return;
    }
    StartManagedTransfer(srcPaths, targetDir, isMove, forceVerifyXxHash);
    if (isMove) {
        if (OpenClipboard(m_hwnd)) {
            EmptyClipboard();
            CloseClipboard();
        }
        for (auto& it : m_items) it.isCut = false;
        for (auto& it : m_allItems) it.isCut = false;
        for (auto& it : m_otherPane.items) it.isCut = false;
        for (auto& it : m_otherPane.allItems) it.isCut = false;
    }
}

void ExplorerApp::CopySelectedPaths() {
    if (m_currentPath == L"RECYCLE_BIN") {
        std::wstring combined;
        auto appendEntryPath = [&](const FileEntry& e) {
            const std::wstring& p = e.originalPath.empty() ? e.fullPath : e.originalPath;
            if (!combined.empty()) combined += L"\r\n";
            combined += L"\"" + p + L"\"";
        };
        for (const auto& e : m_items) {
            if (e.isSelected) appendEntryPath(e);
        }
        if (combined.empty() && m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) {
            appendEntryPath(m_items[m_focusedIndex]);
        }
        if (!combined.empty()) {
            FileEngine::CopyTextToClipboard(m_hwnd, combined);
        }
        return;
    }
    auto paths = GetSelectedPaths();
    if (paths.empty()) return;
    std::wstring combined;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (i > 0) combined += L"\r\n";
        combined += L"\"" + paths[i] + L"\"";
    }
    FileEngine::CopyTextToClipboard(m_hwnd, combined);
}

void ExplorerApp::CreateNewFolderAction() {
    if (RefuseReadOnlyFolder(m_currentPath)) return;
    const Strings& s = GetStrings(m_lang);
    if (FtpClient::IsFtpPath(m_currentPath)) {
        std::wstring err;
        std::wstring newFtpDirUrl = FtpClient::JoinFtpPath(m_currentPath, s.dlgNewFolderDefault);
        if (FtpClient::CreateFtpDirectory(newFtpDirUrl, &err)) {
            RefreshCurrentFolder();
        } else {
            m_statusToast = (m_lang == Lang::PL ? L"Błąd tworzenia folderu FTP: " : L"Failed to create FTP folder: ") + err;
            m_statusToastExpireTick = GetTickCount64() + 3500;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    std::wstring created;
    if (FileEngine::CreateNewFolder(m_currentPath, s.dlgNewFolderDefault, created)) {
        AppLog::Ok(L"NewFolder", L"Created folder: " + created);
        RefreshCurrentFolder(created);
        StartInlineRename();
    } else {
        AppLog::Error(L"NewFolder", L"Could not create a folder in " + m_currentPath);
    }
}

void ExplorerApp::StartInlineRename() {
    const bool pl = (m_lang == Lang::PL);
    if (m_viewMode == ViewMode::FullViewer) return;
    if (RefuseReadOnlyFolder(m_currentPath)) return;
    if (IsVirtualFolder(m_currentPath)) {
        m_statusToast = (m_currentPath == L"RECYCLE_BIN")
            ? (pl ? L"\x26A0 Nie można zmieniać nazw elementów w Koszu (najpierw przywróć element)"
                  : L"\x26A0 Cannot rename items inside the Recycle Bin (restore first)")
            : (pl ? L"\x26A0 Nie można zmieniać nazw dysków w widoku Ten komputer"
                  : L"\x26A0 Cannot rename drives in This PC view");
        m_statusToastExpireTick = GetTickCount64() + 3500;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (m_focusedIndex < 0 || m_focusedIndex >= static_cast<int>(m_items.size())) {
        m_statusToast = pl ? L"\x26A0 Zaznacz plik lub folder, aby zmienić jego nazwę" : L"\x26A0 Select a file or folder to rename";
        m_statusToastExpireTick = GetTickCount64() + 3500;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    EnsureItemVisible(m_focusedIndex);
    D2D1_RECT_F contentRect = GetContentItemsRect();
    D2D1_RECT_F itemR = GetItemRect(m_focusedIndex, contentRect);

    m_renamingIndex = m_focusedIndex;
    m_renamingPath = m_items[m_focusedIndex].fullPath;
    m_renamingOldName = m_items[m_focusedIndex].name;
    float editLeft = itemR.left + (m_viewMode == ViewMode::Details ? 22.0f : 2.0f);
    float editTop  = (m_viewMode == ViewMode::Details) ? itemR.top : (itemR.bottom - 24.0f);
    float renameColW[5] = {};
    if (m_viewMode == ViewMode::Details) GetDetailsColumnWidths(renameColW);
    float editW    = std::max(120.0f, (m_viewMode == ViewMode::Details ? renameColW[0] - 24.0f : (itemR.right - itemR.left - 4.0f)));

    PlaceChildDip(m_renameEdit, editLeft, editTop, editW, 22.0f);
    SetWindowTextW(m_renameEdit, m_items[m_focusedIndex].name.c_str());
    SetFocus(m_renameEdit);

    const std::wstring& name = m_items[m_focusedIndex].name;
    size_t dot = m_items[m_focusedIndex].isDirectory ? std::wstring::npos : name.find_last_of(L'.');
    SendMessageW(m_renameEdit, EM_SETSEL, 0, (dot != std::wstring::npos && dot > 0) ? static_cast<LPARAM>(dot) : -1);
}

void ExplorerApp::ShowRenameFailure(const std::wstring& oldName, const std::wstring& newName, const std::wstring& reason, DWORD err) {
    (void)err;
    const bool pl = (m_lang == Lang::PL);
    const std::wstring shownNew = newName.empty() ? std::wstring(pl ? L"(pusta nazwa)" : L"(empty name)") : newName;
    m_statusToast = (pl ? L"\x2717 Nie udało się zmienić nazwy: " : L"\x2717 Rename failed: ") +
                    oldName + L"  \x2192  " + shownNew + L"   \x2014   " + reason;
    m_statusToastExpireTick = GetTickCount64() + 8500;
    AppLog::Error(L"Rename", L"FAILED  \"" + oldName + L"\"  ->  \"" + shownNew + L"\":  " + reason);
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::MergeFolderInto(const std::wstring& srcDir, const std::wstring& dstDir, const std::wstring& srcName, const std::wstring& dstName) {
    AppLog::Info(L"Merge", L"Started background merge: contents of " + srcDir + L"  ->  " + dstDir);

    // Release any active media stream or cached thumbnails inside srcDir before moving
    m_mediaPlayer.CloseMedia();
    KillTimer(m_hwnd, ID_TIMER_MEDIA);
    m_imageCache.EvictPath(srcDir);

    // Hide srcDir immediately in the UI and across refreshes until the background worker completes
    m_fileEngine.AddPendingHiddenPath(srcDir);
    const std::wstring srcKey = PathUtils::NormalizePathKey(srcDir);
    const std::wstring dstKey = PathUtils::NormalizePathKey(dstDir);
    auto isSrc = [&](const FileEntry& e) { return e.normKey == srcKey; };
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(), isSrc), m_items.end());
    m_allItems.erase(std::remove_if(m_allItems.begin(), m_allItems.end(), isSrc), m_allItems.end());
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        if (m_items[i].normKey == dstKey) {
            SelectSingle(i, true);
            break;
        }
    }
    ClampScrollOffset();

    ++m_mergePending;
    *m_mergeMovedCount = 0;
    m_mergePendingText = srcName + L"  \x2192  " + dstName;
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);

    HWND hwnd = m_hwnd;
    std::thread([hwnd, srcDir, dstDir, srcName, dstName, progress = m_mergeMovedCount]() {
        auto* r = new MergeFolderResult();
        r->srcDir = srcDir;
        r->dstDir = dstDir;
        r->srcName = srcName;
        r->dstName = dstName;
        FileEngine::MergeDirectoryContents(srcDir, dstDir, progress.get(), *r);
        if (!PostMessageW(hwnd, WM_APP_MERGE_DONE, 0, reinterpret_cast<LPARAM>(r))) delete r;
    }).detach();
}

// "ZIP" on the Share tab and "Wyślij do > Folder skompresowany (zip)": no hidden helper programs (PowerShell and
// tar.exe were used without 7-Zip; see FileEngine::CompressWithWindowsZip)
void ExplorerApp::CompressToZip(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return;
    if (m_shellEmulator.Has7Zip()) {
        m_shellEmulator.Execute7ZipAction(SZ_ADD_ZIP, paths, m_currentPath);
        return;
    }
    const bool pl = (m_lang == Lang::PL);
    if (FileEngine::CompressWithWindowsZip(paths)) {
        m_statusToast = (pl ? L"Tworzenie archiwum ZIP: " : L"Creating ZIP archive: ") + PathUtils::GetFileName(paths[0]) +
                        (paths.size() > 1 ? L" +" + std::to_wstring(paths.size() - 1) : std::wstring());
        m_statusToastExpireTick = GetTickCount64() + 3000;
    } else {
#ifdef E2_WIN32_HAL
        m_statusToast = pl ? L"\x26A0 Do tworzenia archiwów ZIP potrzebny jest program 7-Zip (7z)"
                           : L"\x26A0 Creating ZIP archives needs 7-Zip (7z)";
#else
        m_statusToast = pl ? L"\x26A0 Nie udało się uruchomić tworzenia archiwum ZIP" : L"\x26A0 Could not start creating the ZIP archive";
#endif
        m_statusToastExpireTick = GetTickCount64() + 5000;
    }
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// The files are attached by the mail program, as with Windows Explorer's "E-mail" button. It used to open an empty
// message with the paths as text (cut short at the first "&" or "#" in a name), which gave the recipient nothing.
void ExplorerApp::EmailItems(const std::vector<std::wstring>& paths) {
    const bool pl = (m_lang == Lang::PL);
    std::vector<std::wstring> files;            // attachments: files on this computer (folders are not attached)
    for (const auto& p : paths) {
        if (FtpClient::IsFtpPath(p) || RepoBrowser::IsRepoUrl(p) || IsVirtualFolder(p)) continue;
        const DWORD attrs = GetFileAttributesW(p.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(p);
    }
    if (!files.empty() && FileEngine::SendToMailRecipient(files)) return;

    // No mail program that takes attachments (Windows' own Mail app does not), or nothing to attach: a new message
    // of the default mail app listing the items, to be attached by hand
    std::wstring body;
    for (const auto& p : paths) body += (body.empty() ? L"" : L"\n") + p;
    if (body.empty()) body = m_currentPath;
    if (body.size() > 1500) {                   // mail apps refuse very long links: whole lines only
        const size_t cut = body.rfind(L'\n', 1500);
        body = body.substr(0, cut == std::wstring::npos ? 1500 : cut) + L"\n...";
    }
    ShellExecuteW(m_hwnd, L"open", MailtoUrl(pl ? L"Udostępnione pliki" : L"Shared files", body).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (!files.empty()) {
        m_statusToast = FileEngine::HasMapiMailClient()
            ? (pl ? L"\x26A0 Program pocztowy nie przyjął plików: dołącz je ręcznie" : L"\x26A0 The mail program did not take the files: attach them by hand")
            : (pl ? L"\x26A0 Brak programu pocztowego, który dołącza pliki (np. Outlook, Thunderbird): dołącz je ręcznie"
                  : L"\x26A0 No mail program that attaches files (e.g. Outlook, Thunderbird): attach them by hand");
        m_statusToastExpireTick = GetTickCount64() + 6000;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ExplorerApp::StartExtractJob(const std::wstring& archivePath, const std::wstring& targetFolder, bool toSubfolder) {
    // The same archive to the same place: once at a time, and not again right after it finished. A second
    // click would otherwise unpack everything a second time, next to the first copy.
    const std::wstring key = PathUtils::NormalizePathKey(archivePath) + L"|" + PathUtils::NormalizePathKey(targetFolder);
    const bool justFinished = key == m_extractLastDoneKey && GetTickCount64() - m_extractLastDoneTick < 1200;
    if (m_extractActive.count(key) > 0 || justFinished) {
        if (!justFinished) {
            m_statusToast = (m_lang == Lang::PL ? L"\x23F3 To archiwum jest już rozpakowywane: " : L"\x23F3 This archive is already being extracted: ") +
                            PathUtils::GetFileName(archivePath);
            m_statusToastExpireTick = GetTickCount64() + 3600;
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }
    m_extractActive.insert(key);

    ++m_extractPending;
    m_extractPendingText = PathUtils::GetFileName(archivePath);
    AppLog::Info(L"Extract", L"Started: " + archivePath + L"  ->  " + targetFolder);
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);

    // The thread takes copies of everything it needs and reports back with a message; it never touches this object
    HWND hwnd = m_hwnd;
    std::thread([hwnd, archivePath, targetFolder, toSubfolder]() {
        auto* r = new ExtractJobResult();
        r->archivePath = archivePath;
        r->targetFolder = targetFolder;
        r->toSubfolder = toSubfolder;
        try {
            r->ok = ArchiveExplorer::ExtractEntireArchiveToFolder(archivePath, targetFolder, &r->keptExisting, &r->refused);
        } catch (...) {
            r->ok = false;      // out of memory on a huge entry, for example
        }
        if (!PostMessageW(hwnd, WM_APP_EXTRACT_DONE, 0, reinterpret_cast<LPARAM>(r))) delete r;
    }).detach();
}

void ExplorerApp::StartRenameJob(const std::wstring& oldPath, const std::wstring& oldName, const std::wstring& newName) {
    const bool pl = (m_lang == Lang::PL);

    std::wstring bad = ValidateFileName(newName, pl);
    if (!bad.empty()) { ShowRenameFailure(oldName, newName, bad, 0); return; }

    const bool isFtp = FtpClient::IsFtpPath(oldPath);
    const std::wstring parent = isFtp ? FtpClient::GetParentFtpUrl(oldPath) : PathUtils::GetParentPath(oldPath);
    const std::wstring target = isFtp ? FtpClient::JoinFtpPath(parent, newName) : (PathUtils::EnsureTrailingSlash(parent) + newName);
    const bool caseOnly = (_wcsicmp(oldName.c_str(), newName.c_str()) == 0);

    const DWORD targetAttrs = isFtp ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(PathUtils::ToExtendedWinPath(target).c_str());
    if (!caseOnly && targetAttrs != INVALID_FILE_ATTRIBUTES) {
        const DWORD srcAttrs = GetFileAttributesW(PathUtils::ToExtendedWinPath(oldPath).c_str());
        const bool targetIsDir = (targetAttrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool srcIsDir = srcAttrs != INVALID_FILE_ATTRIBUTES && (srcAttrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (targetIsDir && srcIsDir) {
            // Non-blocking background merge into the existing folder (zero Windows Explorer popups, zero UI lag)
            MergeFolderInto(oldPath, target, oldName, newName);
            return;
        }
        ShowRenameFailure(oldName, newName,
            (targetIsDir != srcIsDir) ? (pl ? L"Element o tej nazwie już istnieje, ale jest innego typu (plik / folder)." : L"An item with that name already exists but is of a different kind (file / folder).")
                                      : (pl ? L"Plik o takiej nazwie już istnieje w tym folderze." : L"A file with that name already exists in this folder."),
            ERROR_ALREADY_EXISTS);
        return;
    }

    // Release any open media / thumbnail handles on the item before renaming
    m_mediaPlayer.CloseMedia();
    KillTimer(m_hwnd, ID_TIMER_MEDIA);
    m_imageCache.EvictPath(oldPath);

    // Optimistic UI update so the new name is visible immediately while the worker verifies on disk
    const std::wstring oldKey = PathUtils::NormalizePathKey(oldPath);
    const std::wstring newKey = PathUtils::NormalizePathKey(target);
    auto updateEntry = [&](FileEntry& e) {
        if (e.normKey == oldKey) {
            e.name = newName;
            if (m_showExtensions || e.isDirectory) {
                e.displayName = newName;
            } else {
                size_t dot = newName.find_last_of(L'.');
                e.displayName = (dot != std::wstring::npos && dot > 0) ? newName.substr(0, dot) : newName;
            }
            e.fullPath = target;
            e.normKey = newKey;
        }
    };
    for (auto& e : m_items) updateEntry(e);
    for (auto& e : m_allItems) updateEntry(e);

    ++m_renamePending;
    m_renamePendingText = oldName + L"  \x2192  " + newName;
    AppLog::Info(L"Rename", L"Started: " + oldPath + L"  ->  " + newName);
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);

    HWND hwnd = m_hwnd;
    std::thread([hwnd, oldPath, oldName, newName, caseOnly]() {
        auto* r = new RenameJobResult();
        r->oldPath = oldPath; r->oldName = oldName; r->newName = newName;
        DWORD err = 0;
        r->ok = FileEngine::RenameFileOrFolder(oldPath, newName, r->newPath, &err);
        r->error = err;
        if (r->ok) {
            if (FtpClient::IsFtpPath(oldPath)) {
                r->verified = true;
            } else if (caseOnly) {
                WIN32_FIND_DATAW fd = {};
                HANDLE h = FindFirstFileW(PathUtils::ToExtendedWinPath(r->newPath).c_str(), &fd);
                if (h != INVALID_HANDLE_VALUE) { r->verified = (newName == fd.cFileName); FindClose(h); }
            } else {
                r->verified = GetFileAttributesW(PathUtils::ToExtendedWinPath(r->newPath).c_str()) != INVALID_FILE_ATTRIBUTES &&
                              GetFileAttributesW(PathUtils::ToExtendedWinPath(oldPath).c_str()) == INVALID_FILE_ATTRIBUTES;
            }
        }
        if (!PostMessageW(hwnd, WM_APP_RENAME_DONE, 0, reinterpret_cast<LPARAM>(r))) delete r;
    }).detach();
}

void ExplorerApp::CommitAddressOrRenameEdit(HWND editHwnd) {
    wchar_t buf[2048] = {};
    GetWindowTextW(editHwnd, buf, 2048);
    // Hiding the focused edit sends EN_KILLFOCUS synchronously: capture and clear the editing state first
    const int renamingIdxAtCommit = m_renamingIndex;
    const std::wstring renamingPathAtCommit = std::move(m_renamingPath);
    const std::wstring renamingOldNameAtCommit = std::move(m_renamingOldName);
    const int fieldCmdAtCommit = m_editingSearchFieldCmd;
    m_renamingIndex = -1;
    m_renamingPath.clear();
    m_renamingOldName.clear();
    m_editingSearchFieldCmd = 0;

    ShowWindow(editHwnd, SW_HIDE);
    SetFocus(m_hwnd);

    if (editHwnd == m_addressEdit) {
        std::wstring newPath = FileEngine::ResolveAddressInput(buf, m_currentPath);
        FileEngine::AddressCommand console;
        if (FileEngine::ParseAddressCommand(buf, console)) {
            // "cmd", "powershell", "wt"...: that console in the open folder, unless a folder has that name. A place
            // that is no folder on disk (This PC, an archive, FTP) gives the home folder, as Windows Explorer does.
            const DWORD asFolder = newPath.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(newPath.c_str());
            if (asFolder == INVALID_FILE_ATTRIBUTES || !(asFolder & FILE_ATTRIBUTE_DIRECTORY)) {
                std::wstring dir = m_currentPath;
                const DWORD dirAttrs = (dir.empty() || IsVirtualFolder(dir)) ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(dir.c_str());
                if (dirAttrs == INVALID_FILE_ATTRIBUTES || !(dirAttrs & FILE_ATTRIBUTE_DIRECTORY)) {
                    wchar_t home[MAX_PATH] = {};
#ifdef _WIN32
                    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH);
#else
                    const DWORD n = GetEnvironmentVariableW(L"HOME", home, MAX_PATH);
#endif
                    dir = (n > 0 && n < MAX_PATH) ? std::wstring(home) : std::wstring();
                }
                const bool pl = (m_lang == Lang::PL);
                if (FileEngine::RunAddressCommand(m_hwnd, console, dir)) {
                    m_statusToast = (pl ? L"\x2713 Uruchomiono " : L"\x2713 Started ") + console.program +
                                    (pl ? L" w: " : L" in: ") + dir;
                } else {
                    m_statusToast = (pl ? L"\x26A0 Nie udało się uruchomić " : L"\x26A0 Could not start ") + console.program;
                }
                m_statusToastExpireTick = GetTickCount64() + 3000;
                EnsureWorkAnimTimerState();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
        if (!newPath.empty()) {
            NavigateTo(newPath, true);
        }
    } else if (editHwnd == m_searchEdit) {
        if (IsProgramsView()) {
            m_progFilter = buf;
        } else {
            m_filterText = buf;
            TriggerAsyncSearch();
        }
    } else if (editHwnd == m_renameEdit && fieldCmdAtCommit != 0) {
        int fcmd = fieldCmdAtCommit;
        std::wstring val = buf;
        if (fcmd == CMD_SEARCH_EDIT_DATE_FROM) {
            m_searchOpts.dateFromStr = val;
            m_searchOpts.useDateFilter = true;
        } else if (fcmd == CMD_SEARCH_EDIT_DATE_TO) {
            m_searchOpts.dateToStr = val;
            m_searchOpts.useDateFilter = true;
        } else if (fcmd == CMD_SEARCH_EDIT_SIZE_MIN) {
            m_searchOpts.sizeMinStr = val;
            m_searchOpts.useSizeFilter = true;
        } else if (fcmd == CMD_SEARCH_EDIT_SIZE_MAX) {
            m_searchOpts.sizeMaxStr = val;
            m_searchOpts.useSizeFilter = true;
        } else if (fcmd == CMD_SEARCH_EDIT_CUSTOM_EXT) {
            m_searchOpts.customExtList = val;
            m_searchOpts.useTypeFilter = (!val.empty() || m_searchOpts.categoryMask != 0);
        }
        TriggerAsyncSearch();
    } else if (editHwnd == m_renameEdit && (!renamingPathAtCommit.empty() || (renamingIdxAtCommit >= 0 && renamingIdxAtCommit < static_cast<int>(m_items.size())))) {
        std::wstring oldPath = !renamingPathAtCommit.empty() ? renamingPathAtCommit : m_items[renamingIdxAtCommit].fullPath;
        std::wstring oldName = !renamingOldNameAtCommit.empty() ? renamingOldNameAtCommit : m_items[renamingIdxAtCommit].name;
        std::wstring newName = buf;
        while (!newName.empty() && iswspace(newName.front())) newName.erase(newName.begin());
        while (!newName.empty() && iswspace(newName.back())) newName.pop_back();
        const bool pl = (m_lang == Lang::PL);
        if (newName.empty()) {
            ShowRenameFailure(oldName, newName, ValidateFileName(newName, pl), ERROR_INVALID_NAME);
        } else if (newName == oldName) {
            m_statusToast = (pl ? L"Nazwa bez zmian: " : L"Name unchanged: ") + oldName;
            m_statusToastExpireTick = GetTickCount64() + 2500;
            EnsureWorkAnimTimerState();
        } else {
            StartRenameJob(oldPath, oldName, newName);
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ShowSelectionProperties(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return;
    if (paths.size() == 1) {
        ShowItemProperties(m_hwnd, paths[0], m_lang);
        return;
    }
#ifdef _WIN32
    // Windows Explorer's own sheet for several items: their count, the size of all of them (it counts the
    // folders' contents itself, in the background) and the attributes they share
    if (IDataObject* data = FileEngine::CreateShellDataObject(paths)) {
        const HRESULT hr = SHMultiFileProperties(data, 0);
        data->Release();
        if (SUCCEEDED(hr)) return;
    }
    ShowItemProperties(m_hwnd, paths[0], m_lang);     // items the shell does not know (inside an archive, FTP)
#else
    // Linux has no such sheet: a summary from what the list knows. A folder's size is the one the folder-size
    // workers found; one they have not finished is left out and said so.
    const bool pl = (m_lang == Lang::PL);
    std::unordered_set<std::wstring> wanted;
    for (const auto& p : paths) wanted.insert(PathUtils::NormalizePathKey(p));
    size_t files = 0, folders = 0, foldersUnknown = 0;
    uint64_t bytes = 0;
    std::wstring parent;
    bool oneParent = true;
    for (const FileEntry& e : m_items) {
        if (!wanted.count(e.normKey.empty() ? PathUtils::NormalizePathKey(e.fullPath) : e.normKey)) continue;
        const std::wstring par = PathUtils::GetParentPath(e.fullPath);
        if (parent.empty() && oneParent) parent = par;
        else if (PathUtils::NormalizePathKey(par) != PathUtils::NormalizePathKey(parent)) oneParent = false;
        if (e.isDirectory) {
            ++folders;
            if (e.sizeStr.empty() || e.sizeStr == L"...") ++foldersUnknown;
            else bytes += e.size;
        } else {
            ++files;
            bytes += e.size;
        }
    }
    if (files + folders == 0) {     // not from this list (a search result that has gone): the first item alone
        ShowItemProperties(m_hwnd, paths[0], m_lang);
        return;
    }
    std::wstring text;
    text += (pl ? L"Zaznaczono:  " : L"Selected:  ") + std::to_wstring(files + folders) +
            (pl ? L" elementów (plików: " : L" items (files: ") + std::to_wstring(files) +
            (pl ? L", folderów: " : L", folders: ") + std::to_wstring(folders) + L")\n";
    text += (pl ? L"Położenie:  " : L"Location:  ") + (oneParent ? parent : std::wstring(pl ? L"różne foldery" : L"several folders")) + L"\n";
    text += (pl ? L"Rozmiar:  " : L"Size:  ") + PathUtils::FormatByteSize(bytes) + L" (" + std::to_wstring(bytes) +
            (pl ? L" B)" : L" bytes)");
    if (foldersUnknown > 0) {
        text += pl ? (L"\n(bez " + std::to_wstring(foldersUnknown) + L" folderów, których rozmiar jest jeszcze liczony)")
                   : (L"\n(without " + std::to_wstring(foldersUnknown) + L" folders whose size is still being counted)");
    }
    MessageBoxW(m_hwnd, text.c_str(), pl ? L"Właściwości" : L"Properties", MB_OK | MB_ICONINFORMATION);
#endif
}

void ExplorerApp::CancelInlineEdits(bool byEscape) {
    const bool hadRenameOpen = (!m_renamingPath.empty() || m_renamingIndex >= 0) && m_renameEdit && IsWindowVisible(m_renameEdit);
    const std::wstring cancelledName = m_renamingOldName;
    if (m_renameEdit && IsWindowVisible(m_renameEdit) && m_editingSearchFieldCmd != 0 && !byEscape) {
        CommitAddressOrRenameEdit(m_renameEdit);
        return;
    }
    m_renamingIndex = -1;
    m_renamingPath.clear();
    m_renamingOldName.clear();
    m_editingSearchFieldCmd = 0;
    if (m_addressEdit && IsWindowVisible(m_addressEdit)) ShowWindow(m_addressEdit, SW_HIDE);
    if (m_renameEdit && IsWindowVisible(m_renameEdit)) ShowWindow(m_renameEdit, SW_HIDE);
    if (m_searchEdit && IsWindowVisible(m_searchEdit) && m_filterText.empty()) ShowWindow(m_searchEdit, SW_HIDE);
    if (byEscape && hadRenameOpen) {
        m_statusToast = (m_lang == Lang::PL ? L"Anulowano zmianę nazwy: " : L"Rename cancelled: ") + cancelledName;
        m_statusToastExpireTick = GetTickCount64() + 2500;
        AppLog::Info(L"Rename", L"Cancelled by Escape: " + cancelledName);
        EnsureWorkAnimTimerState();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ShowDeleteDropdownMenu(int screenX, int screenY) {
    const Strings& s = GetStrings(m_lang);
    HMENU hMenu = CreatePopupMenu();
    if (m_currentPath == L"RECYCLE_BIN") {
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_RESTORE_RECYCLE, s.ctxRestore);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_PERM, s.menuDeletePerm);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_EMPTY_RECYCLE_BIN, s.ctxEmptyRecycleBin);
    } else {
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_RECYCLE, s.menuDeleteRecycle);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_PERM, s.menuDeletePerm);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_CHECK_LOCKS, s.ctxCheckLocks);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING | (m_confirmDelete ? MF_CHECKED : MF_UNCHECKED), CMD_CTX_TOGGLE_CONFIRM, s.menuDeleteConfirmToggle);
    }

    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenX, screenY, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);

    if (cmd == CMD_CTX_RESTORE_RECYCLE) RestoreRecycleBinItems(false);
    else if (cmd == CMD_CTX_EMPTY_RECYCLE_BIN) EmptyRecycleBinAction();
    else if (cmd == CMD_CTX_DELETE_RECYCLE) DeleteSelectedItems(false);
    else if (cmd == CMD_CTX_DELETE_PERM) DeleteSelectedItems(true);
    else if (cmd == CMD_CTX_CHECK_LOCKS) {
        auto sel = GetSelectedPaths();
        if (sel.empty() && !m_currentPath.empty()) sel.push_back(m_currentPath);
        OpenLockInspectorForPaths(sel);
    }
    else if (cmd == CMD_CTX_TOGGLE_CONFIRM) m_confirmDelete = !m_confirmDelete;
}

void ExplorerApp::RebuildTreeNodes() {
    m_treeNodes = m_fileEngine.BuildNavigationTree(m_lang, m_pinnedFolders, m_navSections);
    m_fileEngine.RequestTreeFolderSizes(m_treeNodes, false);
    m_fileEngine.SyncTreeNodeSizes(m_treeNodes);
    EnsureWorkAnimTimerState();
}

void ExplorerApp::ToggleTreeNodeExpand(int nodeIndex) {
    if (nodeIndex < 0 || nodeIndex >= static_cast<int>(m_treeNodes.size())) return;

    TreeNode& node = m_treeNodes[nodeIndex];

    // Case 1: Node is already expanded -> collapse ("zwiń") all descendant nodes underneath it!
    if (node.isExpanded) {
        node.isExpanded = false;
        int parentIndent = node.indent;
        int removeStart = nodeIndex + 1;
        int removeEnd = removeStart;
        while (removeEnd < static_cast<int>(m_treeNodes.size())) {
            if (node.isHeader) {
                // Header nodes ("Szybki dostęp", "Ten komputer") own all indent >= 1 nodes until the next indent 0 node
                if (m_treeNodes[removeEnd].indent == 0) break;
            } else {
                if (m_treeNodes[removeEnd].indent <= parentIndent) break;
            }
            ++removeEnd;
        }
        if (removeEnd > removeStart) {
            m_treeNodes.erase(m_treeNodes.begin() + removeStart, m_treeNodes.begin() + removeEnd);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // Case 2: Node is collapsed -> expand ("rozwiń") its immediate children!
    std::vector<TreeNode> children;
    if (node.isHeader && node.isQuickAccess) {
        auto fullTree = m_fileEngine.BuildNavigationTree(m_lang, m_pinnedFolders, m_navSections);
        for (size_t i = 1; i < fullTree.size() && fullTree[i].isQuickAccess && !fullTree[i].isHeader; ++i) {
            children.push_back(fullTree[i]);
        }
    } else if (node.isHeader && node.path == L"THIS_PC") {
        auto fullTree = m_fileEngine.BuildNavigationTree(m_lang, m_pinnedFolders, m_navSections);
        bool afterPc = false;
        for (const auto& tn : fullTree) {
            if (tn.path == L"THIS_PC" && tn.isHeader) { afterPc = true; continue; }
            if (afterPc) children.push_back(tn);
        }
    } else if (node.normKey == L"__HEADER_FTP__") {
        auto fullTree = m_fileEngine.BuildNavigationTree(m_lang, m_pinnedFolders, m_navSections);
        bool afterFtp = false;
        for (const auto& tn : fullTree) {
            if (tn.normKey == L"__HEADER_FTP__") { afterFtp = true; continue; }
            if (afterFtp) {
                if (tn.indent <= node.indent) break;
                children.push_back(tn);
            }
        }
    } else if (!node.path.empty() && !IsVirtualFolder(node.path)) {
        if (node.isDrive && node.isOffline) {
            node.hasChildren = false;
            node.isExpanded = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
        if (FtpClient::IsFtpPath(node.path)) {
            std::wstring ftpErr;
            if (!FtpClient::CanReachFtpEndpoint(node.path, &ftpErr)) {
                node.isExpanded = false;
                m_statusToast = ftpErr.empty()
                    ? (m_lang == Lang::PL ? L"Brak odpowiedzi serwera FTP" : L"FTP server is unreachable")
                    : ftpErr;
                m_statusToastExpireTick = GetTickCount64() + 5000;
                AppLog::Warn(L"FTP", m_statusToast);
                EnsureWorkAnimTimerState();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
        children = FileEngine::EnumerateSubfoldersForTree(node.path, node.indent + 1, node.isQuickAccess);
    }

    if (children.empty() && !node.isHeader) {
        node.hasChildren = false;
        node.isExpanded = false;
    } else {
        m_fileEngine.RequestTreeFolderSizes(children, false);
        m_fileEngine.SyncTreeNodeSizes(children);
        node.isExpanded = true;
        m_treeNodes.insert(m_treeNodes.begin() + nodeIndex + 1, children.begin(), children.end());
        EnsureWorkAnimTimerState();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// Deleted or moved folders used to stay in the tree, open or not, and F5 did not take them away: the tree is
// built once and changed only by clicks on its arrows. Only "not found" removes a node: a folder that cannot be
// read now (no access, a disc not in its drive, a server that does not answer) stays. F5 looks at local folders
// only; a network folder is looked at when a job named it. A pinned Quick Access entry stays even when its folder
// is gone, as in Windows Explorer; what was open below it goes.
void ExplorerApp::PruneVanishedTreeFolders(const std::vector<std::wstring>& removed) {
    std::unordered_set<std::wstring> removedKeys;
    for (const auto& p : removed) removedKeys.insert(PathUtils::NormalizePathKey(p));
    auto folderIsGone = [](const std::wstring& path) {
        const DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES) return false;
        const DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    };
    bool changed = false;
    for (size_t i = 0; i < m_treeNodes.size();) {
        const TreeNode& n = m_treeNodes[i];
        bool look = !n.isHeader && !n.isDrive && !n.isFtpNode && !n.path.empty() && !IsVirtualFolder(n.path) &&
                    !FtpClient::IsFtpPath(n.path) && !RepoBrowser::IsRepoUrl(n.path) &&
                    !(n.isQuickAccess && n.indent <= 1);
        if (look) {
            look = removed.empty() ? !NetShares::IsNetworkPath(n.path) : (removedKeys.count(n.normKey) > 0);
        }
        if (!look || !folderIsGone(n.path)) {
            ++i;
            continue;
        }
        const int indent = n.indent;
        size_t end = i + 1;
        while (end < m_treeNodes.size() && m_treeNodes[end].indent > indent) ++end;
        m_treeNodes.erase(m_treeNodes.begin() + static_cast<std::ptrdiff_t>(i), m_treeNodes.begin() + static_cast<std::ptrdiff_t>(end));
        changed = true;
        // The parent that is left with nothing open below it loses its arrow
        for (size_t p = i; p-- > 0;) {
            if (m_treeNodes[p].indent >= indent) continue;
            const bool hasChildNode = (p + 1 < m_treeNodes.size() && m_treeNodes[p + 1].indent > m_treeNodes[p].indent);
            if (!hasChildNode && !m_treeNodes[p].isHeader && m_treeNodes[p].isExpanded) {
                m_treeNodes[p].isExpanded = false;
                m_treeNodes[p].hasChildren = false;
            }
            break;
        }
    }
    if (changed) {
        m_hoverTreeIndex = -1;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool ExplorerApp::IsFolderPinnedToQuickAccess(const std::wstring& folderPath) const {
    if (folderPath.empty() || IsVirtualFolder(folderPath)) return false;
    std::wstring targetKey = PathUtils::NormalizePathKey(folderPath);
    for (const auto& [label, path] : m_pinnedFolders) {
        if (PathUtils::NormalizePathKey(path) == targetKey) return true;
    }
    return false;
}

void ExplorerApp::PinFolderToQuickAccess(const std::wstring& folderPath) {
    if (folderPath.empty() || IsVirtualFolder(folderPath)) return;
    if (IsFolderPinnedToQuickAccess(folderPath)) return;

    std::wstring label = PathUtils::GetFileName(folderPath);
    if (label.empty()) label = folderPath;
    m_pinnedFolders.push_back({ label, folderPath });
    if (!(m_navSections & FileEngine::kNavQuickAccess)) {
        // Pinned into a hidden section: the section comes back, or the pin would seem to have done nothing
        m_navSections |= FileEngine::kNavQuickAccess;
        SaveUiSettings();
    }
    RebuildTreeNodes();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::UnpinFolderFromQuickAccess(const std::wstring& folderPath) {
    if (folderPath.empty()) return;
    std::wstring targetKey = PathUtils::NormalizePathKey(folderPath);
    auto it = std::remove_if(m_pinnedFolders.begin(), m_pinnedFolders.end(),
        [&](const std::pair<std::wstring, std::wstring>& kv) {
            return PathUtils::NormalizePathKey(kv.second) == targetKey;
        });
    if (it != m_pinnedFolders.end()) {
        m_pinnedFolders.erase(it, m_pinnedFolders.end());
        RebuildTreeNodes();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ExplorerApp::ShowBreadcrumbSubfolderMenu(int breadcrumbIndex) {
    if (breadcrumbIndex < 0 || breadcrumbIndex >= static_cast<int>(m_breadcrumbs.size())) return;
    const BreadcrumbSegment& seg = m_breadcrumbs[breadcrumbIndex];

    std::vector<std::pair<std::wstring, std::wstring>> subTargets;
    bool sharesLoading = false;
    if (seg.path == L"NETWORK") {
        // the servers known without asking the network (mapped drives, servers opened in this session)
        for (const auto& server : NetShares::KnownServers()) subTargets.push_back({ L"\\\\" + server, L"\\\\" + server });
    } else if (NetShares::IsServerRoot(seg.path)) {
        // the server's shares (asked in the background the first time)
        std::vector<FileEntry> shares;
        sharesLoading = NetShares::GetShares(seg.path, m_lang, shares) == NetShares::ListState::Loading;
        for (const auto& share : shares) subTargets.push_back({ share.name, share.fullPath });
    } else if (seg.path == L"THIS_PC") {
        subTargets.push_back({ GetStrings(m_lang).navRecycleBin, L"RECYCLE_BIN" });
        auto drives = m_fileEngine.EnumerateDirectory(L"THIS_PC", false, false, m_lang);
        for (const auto& d : drives) {
            subTargets.push_back({ d.displayName, d.fullPath });
        }
    } else {
        auto subNodes = FileEngine::EnumerateSubfoldersForTree(seg.path, 1, false);
        for (const auto& sn : subNodes) {
            subTargets.push_back({ sn.label, sn.path });
        }
    }

    HMENU hMenu = CreatePopupMenu();
    HBITMAP hFolderBmp = m_shellEmulator.GetFolderMenuBitmap();
    if (subTargets.empty()) {
        const bool pl = (m_lang == Lang::PL);
        const wchar_t* note = sharesLoading ? (pl ? L"(Wczytywanie listy udziałów...)" : L"(Reading the list of shares...)")
            : (seg.path == L"NETWORK") ? (pl ? L"(Brak znanych serwerów - wpisz \\\\serwer w pasek adresu)"
                                             : L"(No known servers - type \\\\server in the address bar)")
            : (pl ? L"(Brak podfolderów)" : L"(No subfolders)");
        AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, note);
    } else {
        for (size_t i = 0; i < subTargets.size() && i < 150; ++i) {
            UINT id = CMD_BASE_BREADCRUMB + static_cast<UINT>(i);
            AppendMenuW(hMenu, MF_STRING, id, subTargets[i].first.c_str());
            if (hFolderBmp) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, id, false, hFolderBmp);
            }
        }
    }

    POINT pt = ClientDipToScreen(seg.hitRect.left, seg.arrowRect.bottom);
    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);

    if (cmd >= CMD_BASE_BREADCRUMB && cmd < CMD_BASE_BREADCRUMB + static_cast<int>(subTargets.size())) {
        NavigateTo(subTargets[cmd - CMD_BASE_BREADCRUMB].second, true);
    }
}

void ExplorerApp::RecordVisitedDirectory(const std::wstring& path) {
    std::wstring clean = PathUtils::TrimTrailingSlashes(path);
    if (clean.empty()) return;
    std::wstring nk = NormalizeNavDirKey(clean);
    if (nk.empty()) return;

    auto it = std::remove_if(m_recentDirs.begin(), m_recentDirs.end(),
        [&](const std::wstring& existing) {
            return NormalizeNavDirKey(existing) == nk;
        });
    m_recentDirs.erase(it, m_recentDirs.end());
    m_recentDirs.insert(m_recentDirs.begin(), clean);
    if (m_recentDirs.size() > 30) {
        m_recentDirs.resize(30);
    }
    SaveUiSettings();
}

void ExplorerApp::ShowRecentDirsDropdown(int triggerCmdId) {
    if (triggerCmdId == CMD_PANE0_RECENT_DIRS) {
        SetActivePane(0);
    } else if (triggerCmdId == CMD_PANE1_RECENT_DIRS) {
        SetActivePane(1);
    }

    const bool pl = (m_lang == Lang::PL);
    const Strings& s = GetStrings(m_lang);

    HMENU hMenu = CreatePopupMenu();
    HBITMAP hFolderBmp = m_shellEmulator.GetFolderMenuBitmap();

    wchar_t hdr[128] = {};
    swprintf_s(hdr, pl
        ? L"🕘 Ostatnio odwiedzone foldery (%zu / 30)"
        : L"🕘 Recently Visited Folders (%zu / 30)",
        m_recentDirs.size());
    AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, hdr);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    if (m_recentDirs.empty()) {
        AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, pl ? L"(Brak historii odwiedzonych folderów)" : L"(No visited folders history)");
    } else {
        for (size_t i = 0; i < m_recentDirs.size() && i < 30; ++i) {
            const std::wstring& dir = m_recentDirs[i];
            std::wstring nk = NormalizeNavDirKey(dir);
            bool isCurrent = (!nk.empty() && nk == m_currentNormKey);

            std::wstring label;
            if (dir == L"THIS_PC") {
                label = std::to_wstring(i + 1) + L".   " + s.navThisPC;
            } else if (dir == L"RECYCLE_BIN") {
                label = std::to_wstring(i + 1) + L".   " + s.navRecycleBin;
            } else {
                std::wstring leaf = PathUtils::GetFileName(dir);
                if (leaf.empty() || leaf == dir) {
                    label = std::to_wstring(i + 1) + L".   " + dir;
                } else {
                    label = std::to_wstring(i + 1) + L".   " + leaf + L"     —     " + dir;
                }
            }

            UINT id = CMD_BASE_RECENT_DIRS + static_cast<UINT>(i);
            AppendMenuW(hMenu, MF_STRING | (isCurrent ? MF_CHECKED : MF_UNCHECKED), id, label.c_str());
            if (!isCurrent && hFolderBmp) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, id, false, hFolderBmp);
            }
        }
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CLEAR_RECENT_DIRS,
            pl ? L"🗑 Wyczyść listę ostatnio odwiedzonych folderów"
               : L"🗑 Clear recently visited folders list");
    }

    POINT pt = {};
    GetCursorPos(&pt);
    UINT alignFlags = TPM_RETURNCMD | TPM_TOPALIGN | TPM_RIGHTALIGN;
    for (const auto& hit : m_ribbonHits) {
        if (hit.id == triggerCmdId) {
            // If clicked on the Ribbon "Historia" button (top < kRibbonTabsHeight + kRibbonBodyHeight), left-align;
            // if clicked on the [▾] dropdown button at the right end of the address bar, right-align to the button!
            bool isRibbonBtn = (hit.rect.bottom <= kRibbonTabsHeight + kRibbonBodyHeight + 2.0f);
            POINT bpt = ClientDipToScreen(isRibbonBtn ? hit.rect.left : hit.rect.right, hit.rect.bottom);
            pt = bpt;
            alignFlags = TPM_RETURNCMD | TPM_TOPALIGN | (isRibbonBtn ? TPM_LEFTALIGN : TPM_RIGHTALIGN);
            break;
        }
    }

    int cmd = TrackPopupMenu(hMenu, alignFlags, pt.x, pt.y, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);

    if (cmd == CMD_CLEAR_RECENT_DIRS) {
        m_recentDirs.clear();
        if (!m_currentPath.empty()) {
            m_recentDirs.push_back(m_currentPath);
        }
        SaveUiSettings();
        m_statusToast = pl ? L"✓ Wyczyszczono listę ostatnio odwiedzonych folderów"
                           : L"✓ Cleared recently visited folders list";
        m_statusToastExpireTick = GetTickCount64() + 3200;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (cmd >= CMD_BASE_RECENT_DIRS && cmd < CMD_BASE_RECENT_DIRS + static_cast<int>(m_recentDirs.size())) {
        std::wstring chosen = m_recentDirs[cmd - CMD_BASE_RECENT_DIRS];
        NavigateTo(chosen, true);
    }
}

void ExplorerApp::ShowTreeContextMenu(int screenX, int screenY, int treeNodeIndex) {
    const Strings& s = GetStrings(m_lang);
    if (treeNodeIndex < 0 || treeNodeIndex >= static_cast<int>(m_treeNodes.size())) {
        HMENU hEmptyMenu = CreatePopupMenu();
        if (hEmptyMenu) {
            AppendMenuW(hEmptyMenu, MF_STRING, CMD_CTX_REFRESH, s.ctxRefresh);
            int cmd = TrackPopupMenu(hEmptyMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenX, screenY, 0, m_hwnd, nullptr);
            DestroyMenu(hEmptyMenu);
            if (cmd == CMD_CTX_REFRESH) {
                RebuildTreeNodes();
                RefreshFromUser();
            }
        }
        return;
    }
    const TreeNode nodeCopy = m_treeNodes[treeNodeIndex];
    // A subfolder opened in the tree can be cut, copied, pasted into and deleted from here, as in Windows
    // Explorer (forum #43); drives, pinned and cloud folders themselves and virtual places cannot
    const bool editable = NavTreeNodeIsSubfolder(m_treeNodes, static_cast<size_t>(treeNodeIndex)) && !nodeCopy.isOffline &&
                          !FtpClient::IsFtpPath(nodeCopy.path) && !RepoBrowser::IsRepoUrl(nodeCopy.path) &&
                          !TransferManager::IsDeleteRefused(nodeCopy.path);

    HMENU hMenu = CreatePopupMenu();

    // Expand / Collapse option
    if (nodeCopy.isHeader || nodeCopy.hasChildren) {
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_EXPAND_COLLAPSE, nodeCopy.isExpanded ? s.ctxCollapse : s.ctxExpand);
        if (nodeCopy.isHeader && nodeCopy.isQuickAccess) {
            SetMenuDefaultItem(hMenu, CMD_CTX_EXPAND_COLLAPSE, FALSE);
        }
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    }

    if (!nodeCopy.path.empty()) {
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_OPEN, s.ctxOpen);
        SetMenuDefaultItem(hMenu, CMD_CTX_OPEN, FALSE);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_OPEN_NEW_WINDOW, s.ctxOpenNewWindow);
        if (HBITMAP hExpBmp = m_shellEmulator.GetExplorerMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_OPEN_NEW_WINDOW, false, hExpBmp);
        }
    }

    std::vector<EmulatedShellVerb> regVerbs;
    if (nodeCopy.path == L"RECYCLE_BIN") {
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_EMPTY_RECYCLE_BIN, s.ctxEmptyRecycleBin);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_PROPERTIES, s.ctxProperties);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_EXPLORER, s.ctxOpenExplorer);
        if (HBITMAP hExpBmp = m_shellEmulator.GetExplorerMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_EXPLORER, false, hExpBmp);
        }
    } else if (!nodeCopy.path.empty() && nodeCopy.path != L"THIS_PC") {
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        // Subfolders shown under a pin inherit isQuickAccess, but only the pin itself (indent 1) can be unpinned
        if ((nodeCopy.isQuickAccess && nodeCopy.indent <= 1) || IsFolderPinnedToQuickAccess(nodeCopy.path)) {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_UNPIN_QUICK, s.ctxUnpinQuickAccess);
        } else {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_PIN_QUICK, s.ctxPinQuickAccess);
        }

        AppendMenuW(hMenu, MF_STRING, CMD_CTX_TERMINAL, s.ctxOpenTerminal);
        if (HBITMAP hTermBmp = m_shellEmulator.GetTerminalMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_TERMINAL, false, hTermBmp);
        }

        if (m_shellEmulator.Has7Zip() && !nodeCopy.isOffline) {
            HMENU h7z = CreatePopupMenu();
            std::wstring stem = PathUtils::GetFileName(nodeCopy.path);
            if (stem.empty()) stem = L"Archive";
            AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_ADD_DIALOG, m_lang == Lang::PL ? L"Dodaj do archiwum..." : L"Add to archive...");
            std::wstring add7z = (m_lang == Lang::PL ? L"Dodaj do \"" : L"Add to \"") + stem + L".7z\"";
            std::wstring addZip = (m_lang == Lang::PL ? L"Dodaj do \"" : L"Add to \"") + stem + L".zip\"";
            AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_ADD_7Z, add7z.c_str());
            AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_ADD_ZIP, addZip.c_str());
            AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(h7z), L"7-Zip");
            if (HBITMAP h7zBmp = m_shellEmulator.Get7ZipMenuBitmap()) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, static_cast<UINT>(GetMenuItemCount(hMenu) - 1), true, h7zBmp);
            }
        }

        regVerbs = m_shellEmulator.GetDiscoveredVerbs(false, true, false);
        if (!regVerbs.empty()) {
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            for (size_t i = 0; i < regVerbs.size() && i < 20; ++i) {
                UINT id = CMD_BASE_REG_VERBS + static_cast<UINT>(i);
                AppendMenuW(hMenu, MF_STRING, id, regVerbs[i].label.c_str());
                if (regVerbs[i].hMenuBmp) {
                    ShellMenuEmulator::AttachMenuBitmap(hMenu, id, false, regVerbs[i].hMenuBmp);
                }
            }
        }

        if (editable) {
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            AppendPathEditItems(hMenu, true);
        }

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_COPY_PATH, s.ctxCopyPath);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_CHECK_LOCKS, s.ctxCheckLocks);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_PROPERTIES, s.ctxProperties);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_EXPLORER, s.ctxOpenExplorer);
        if (HBITMAP hExpBmp = m_shellEmulator.GetExplorerMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_EXPLORER, false, hExpBmp);
        }
    }

    if (GetMenuItemCount(hMenu) > 0) {
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_REFRESH, s.ctxRefresh);

    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenX, screenY, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);
    if (cmd <= 0) return;

    if (cmd == CMD_CTX_REFRESH) {
        RebuildTreeNodes();
        RefreshFromUser();
        return;
    }
    if (editable && RunPathEditCommand(cmd, nodeCopy.path)) return;

    if (cmd == CMD_CTX_EXPAND_COLLAPSE) {
        ToggleTreeNodeExpand(treeNodeIndex);
        return;
    }
    if (cmd == CMD_CTX_OPEN && !nodeCopy.path.empty()) {
        NavigateTo(nodeCopy.path, true);
        return;
    }
    if (cmd == CMD_CTX_OPEN_NEW_WINDOW && !nodeCopy.path.empty()) {
        wchar_t selfExe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, selfExe, MAX_PATH);
        std::wstring qArg = L"\"" + nodeCopy.path + L"\"";
        ShellExecuteW(nullptr, L"open", selfExe, qArg.c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    if (cmd == CMD_CTX_PIN_QUICK) {
        PinFolderToQuickAccess(nodeCopy.path);
        return;
    }
    if (cmd == CMD_CTX_UNPIN_QUICK) {
        UnpinFolderFromQuickAccess(nodeCopy.path);
        return;
    }
    if (cmd == CMD_CTX_TERMINAL) {
        FileEngine::OpenTerminalInFolder(nodeCopy.path);
        return;
    }
    if (cmd == CMD_CTX_COPY_PATH) {
        FileEngine::CopyTextToClipboard(m_hwnd, L"\"" + nodeCopy.path + L"\"");
        return;
    }
    if (cmd == CMD_CTX_EMPTY_RECYCLE_BIN) {
        EmptyRecycleBinAction();
        return;
    }
    if (cmd == CMD_CTX_PROPERTIES) {
        ShowItemProperties(m_hwnd, nodeCopy.path, m_lang);
        return;
    }
    if (cmd == CMD_CTX_CHECK_LOCKS) {
        OpenLockInspectorForPaths({ nodeCopy.path });
        return;
    }
    if (cmd == CMD_CTX_EXPLORER) {
        FileEngine::OpenInClassicExplorer(nodeCopy.path, false);
        return;
    }
    if (cmd >= CMD_BASE_7ZIP && cmd < CMD_BASE_7ZIP + 20) {
        m_shellEmulator.Execute7ZipAction(cmd - CMD_BASE_7ZIP, { nodeCopy.path }, PathUtils::GetParentPath(nodeCopy.path));
        return;
    }
    if (cmd >= CMD_BASE_REG_VERBS && cmd < CMD_BASE_REG_VERBS + static_cast<int>(regVerbs.size())) {
        ShellMenuEmulator::ExecuteVerbCommand(regVerbs[cmd - CMD_BASE_REG_VERBS], nodeCopy.path);
        return;
    }
}

void ExplorerApp::AppendPathEditItems(HMENU hMenu, bool isDirectory) const {
    const Strings& s = GetStrings(m_lang);
    const bool pl = (m_lang == Lang::PL);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_CUT, s.ctxCut);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_COPY, s.ctxCopy);
    if (isDirectory) {
        std::vector<std::wstring> clipPaths;
        bool clipIsMove = false;
        const bool hasClipFiles = FileEngine::ReadFilesFromClipboard(m_hwnd, clipPaths, clipIsMove) && !clipPaths.empty();
        AppendMenuW(hMenu, MF_STRING | (hasClipFiles ? MF_ENABLED : MF_GRAYED), CMD_CTX_PASTE_INTO_FOLDER,
                    pl ? L"Wklej do tego folderu" : L"Paste into this folder");
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_RECYCLE, s.ctxDeleteRecycle);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_PERM, s.ctxDeletePerm);
}

bool ExplorerApp::RunPathEditCommand(int cmd, const std::wstring& path) {
    switch (cmd) {
    case CMD_CTX_CUT:
    case CMD_CTX_COPY: {
        const bool isCut = (cmd == CMD_CTX_CUT);
        if (FileEngine::CopyFilesToClipboard(m_hwnd, { path }, isCut)) {
            AppLog::Info(L"Clipboard", std::wstring(isCut ? L"Cut: " : L"Copied: ") + path);
            const std::wstring key = PathUtils::NormalizePathKey(path);
            for (auto& item : m_items) item.isCut = isCut && item.normKey == key;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return true;
    }
    case CMD_CTX_PASTE_INTO_FOLDER:
        PasteInto(path);
        return true;
    case CMD_CTX_DELETE_RECYCLE:
    case CMD_CTX_DELETE_PERM:
        DeletePathFromMenu(path, cmd == CMD_CTX_DELETE_PERM);
        return true;
    default:
        return false;
    }
}

void ExplorerApp::DeletePathFromMenu(const std::wstring& path, bool permanent) {
    if (path.empty() || TransferManager::IsDeleteRefused(path) || RefuseReadOnlyFolder(PathUtils::GetParentPath(path))) return;

    // The folder on screen is the one going away, or lies inside it: the folder above it is opened first, so the
    // window lets go of it (its listing, its change watcher) and is not left showing a folder that is gone
    const std::wstring key = PathUtils::NormalizePathKey(path);
    auto isSameOrInside = [&key](const std::wstring& p) {
        if (p.empty() || IsVirtualFolder(p)) return false;
        const std::wstring k = PathUtils::NormalizePathKey(p);
        return k == key || (k.size() > key.size() && k.compare(0, key.size(), key) == 0 && (k[key.size()] == L'\\' || k[key.size()] == L'/'));
    };
    const std::wstring parent = PathUtils::GetParentPath(path);
    const std::wstring name = PathUtils::GetFileName(path);
    if (IsSplitViewActive() && isSameOrInside(m_otherPane.currentPath)) {
        const int prevActive = m_activePane;
        SwapWithOtherPane();
        m_activePane = 1 - prevActive;
        NavigateTo(parent, true, name);
        SwapWithOtherPane();
        m_activePane = prevActive;
        RebuildBreadcrumbs();
    }
    if (isSameOrInside(m_currentPath)) NavigateTo(parent, true, name);

    AppLog::Info(L"Delete", std::wstring(permanent ? L"Permanent delete from a menu: " : L"Delete from a menu: ") + path);
    DeletePaths({ path }, permanent);
}

bool ExplorerApp::NestedChartBlockAt(float x, float y, std::wstring& outPath, bool& outIsDirectory) const {
    if (m_viewMode == ViewMode::Proportions) {
        for (int i = static_cast<int>(m_treemapHits.size()) - 1; i >= 0; --i) {
            const TreemapHitNode& hit = m_treemapHits[i];
            if (!PathUtils::PtInRectF(x, y, hit.rect)) continue;
            if (hit.depth <= 0) return false;
            outPath = hit.fullPath;
            outIsDirectory = hit.isDirectory;
            return true;
        }
        return false;
    }
    if (m_viewMode == ViewMode::PieChart) {
        const int sIdx = FindHoveredPieSectorIndex(x, y, m_pieHits, m_pieCenterPt);
        if (sIdx < 0 || sIdx >= static_cast<int>(m_pieHits.size()) || m_pieHits[sIdx].depth <= 0) return false;
        outPath = m_pieHits[sIdx].fullPath;
        outIsDirectory = m_pieHits[sIdx].isDirectory;
        return true;
    }
    return false;
}

void ExplorerApp::ShowChartBlockMenu(int screenX, int screenY, const std::wstring& path, bool isDirectory) {
    const Strings& s = GetStrings(m_lang);
    const bool pl = (m_lang == Lang::PL);
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;

    // The block's own name heads the menu: what the commands below act on
    std::wstring title = PathUtils::GetFileName(path);
    for (size_t at = title.find(L'&'); at != std::wstring::npos; at = title.find(L'&', at + 2)) title.insert(at, 1, L'&');
    if (title.size() > 60) title = title.substr(0, 58) + L"\x2026";
    AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, title.c_str());
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_OPEN, isDirectory ? s.ctxOpen : (pl ? L"Pokaż w jego folderze" : L"Show in its folder"));
    SetMenuDefaultItem(hMenu, CMD_CTX_OPEN, FALSE);

    const bool editable = !TransferManager::IsDeleteRefused(path) && !FtpClient::IsFtpPath(path) && !RepoBrowser::IsRepoUrl(path);
    if (editable) {
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendPathEditItems(hMenu, isDirectory);
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_COPY_PATH, s.ctxCopyPath);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_CHECK_LOCKS, s.ctxCheckLocks);
    AppendMenuW(hMenu, MF_STRING, CMD_CTX_PROPERTIES, s.ctxProperties);

    const int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenX, screenY, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);
    if (cmd <= 0) return;

    if (cmd == CMD_CTX_OPEN) {
        if (isDirectory) NavigateTo(path, true);
        else NavigateTo(PathUtils::GetParentPath(path), true, PathUtils::GetFileName(path));
        return;
    }
    if (editable && RunPathEditCommand(cmd, path)) return;
    if (cmd == CMD_CTX_COPY_PATH) {
        FileEngine::CopyTextToClipboard(m_hwnd, L"\"" + path + L"\"");
    } else if (cmd == CMD_CTX_CHECK_LOCKS) {
        OpenLockInspectorForPaths({ path });
    } else if (cmd == CMD_CTX_PROPERTIES) {
        ShowItemProperties(m_hwnd, path, m_lang);
    }
}

void ExplorerApp::ShowContextMenu(int screenX, int screenY, int hitIndex) {
    const Strings& s = GetStrings(m_lang);

#ifdef E2_WIN32_HAL
    // Linux has no Windows shell menu to show: Shift+right-click gets the app's own menu
    const bool nativeShellMenu = false;
#else
    const bool nativeShellMenu = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
#endif
    if (nativeShellMenu) {
        auto selPaths = GetSelectedPaths();
        if (!selPaths.empty()) {
            ShellMenuEmulator::ShowNativeShellContextMenu(m_hwnd, selPaths, screenX, screenY);
            RefreshCurrentFolder();
            return;
        }
    }

    HMENU hMenu = CreatePopupMenu();
    std::vector<EmulatedShellVerb> regVerbs;
    std::vector<OpenWithApp> openWithApps;
    std::vector<SendToTarget> sendToTargets = m_shellEmulator.GetSendToTargets(m_lang);

    if (m_currentPath == L"RECYCLE_BIN") {
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            const FileEntry& item = m_items[hitIndex];
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_RESTORE_RECYCLE, s.ctxRestore);
            SetMenuDefaultItem(hMenu, CMD_CTX_RESTORE_RECYCLE, FALSE);
            if (item.isImage || item.isVideo || item.isAudio) {
                AppendMenuW(hMenu, MF_STRING, CMD_CTX_FULLVIEWER, s.ctxFullViewer);
            }
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_PERM, s.ctxDeletePerm);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_EMPTY_RECYCLE_BIN, s.ctxEmptyRecycleBin);
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_REFRESH, s.ctxRefresh);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_COPY_PATH, s.ctxCopyPath);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_PROPERTIES, s.ctxProperties);
        } else {
            HMENU hViewMenu = CreatePopupMenu();
            auto addViewOption = [&](int cmdId, const wchar_t* label, bool isCurrent) {
                AppendMenuW(hViewMenu, MF_STRING | (isCurrent ? MF_CHECKED : MF_UNCHECKED), cmdId, label);
            };
            addViewOption(CMD_VIEW_JUMBO,       s.viewJumbo,       m_viewMode == ViewMode::JumboIcons);
            addViewOption(CMD_VIEW_EXTRALARGE,  s.viewExtraLarge,  m_viewMode == ViewMode::ExtraLargeIcons);
            addViewOption(CMD_VIEW_LARGE,       s.viewLarge,       m_viewMode == ViewMode::LargeIcons);
            addViewOption(CMD_VIEW_MEDIUM,      s.viewMedium,      m_viewMode == ViewMode::MediumIcons);
            addViewOption(CMD_VIEW_SMALL,       s.viewSmall,       m_viewMode == ViewMode::SmallIcons);
            addViewOption(CMD_VIEW_LIST,        s.viewList,        m_viewMode == ViewMode::List);
            addViewOption(CMD_VIEW_DETAILS,     s.viewDetails,     m_viewMode == ViewMode::Details);
            AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hViewMenu), s.ctxViewSubmenu);

            HMENU hSortMenu = CreatePopupMenu();
            AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::Name ? MF_CHECKED : 0), CMD_SORT_NAME, s.colName);
            AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::DateModified ? MF_CHECKED : 0), CMD_SORT_DATE, s.colDateDeleted);
            AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::Type ? MF_CHECKED : 0), CMD_SORT_TYPE, s.colOriginalLocation);
            AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::Size ? MF_CHECKED : 0), CMD_SORT_SIZE, s.colSize);
            AppendMenuW(hSortMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hSortMenu, MF_STRING | (m_sortAsc ? MF_CHECKED : 0), CMD_SORT_ASC, s.ctxSortAsc);
            AppendMenuW(hSortMenu, MF_STRING | (!m_sortAsc ? MF_CHECKED : 0), CMD_SORT_DESC, s.ctxSortDesc);
            AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hSortMenu), s.ctxSortBySubmenu);

            AppendMenuW(hMenu, MF_STRING, CMD_CTX_REFRESH, s.ctxRefresh);
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            const UINT binState = m_allItems.empty() ? MF_GRAYED : MF_ENABLED;
            AppendMenuW(hMenu, MF_STRING | binState, CMD_CTX_RESTORE_ALL_RECYCLE, s.ctxRestoreAll);
            AppendMenuW(hMenu, MF_STRING | binState, CMD_CTX_EMPTY_RECYCLE_BIN, s.ctxEmptyRecycleBin);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_UNDO_DELETE, s.ctxUndoDelete);
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_PROPERTIES, s.ctxProperties);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_EXPLORER, s.ctxOpenExplorer);
            if (HBITMAP hExpBmp = m_shellEmulator.GetExplorerMenuBitmap()) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_EXPLORER, false, hExpBmp);
            }
        }
    } else if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
        const FileEntry& item = m_items[hitIndex];
        bool isFolder = item.isDirectory;
        bool isImg    = item.isImage;

        AppendMenuW(hMenu, MF_STRING, CMD_CTX_OPEN, s.ctxOpen);
        SetMenuDefaultItem(hMenu, CMD_CTX_OPEN, FALSE);

        if (!isFolder && (ArchiveExplorer::IsArchiveExtension(item.ext) ||
                          ArchiveExplorer::IsArchiveByContent(item.fullPath, item.ext))) {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_OPEN_ARCHIVE_HERE,
                m_lang == Lang::PL ? L"Otwórz tutaj" : L"Open Here");
            if (HBITMAP hFldBmp = m_shellEmulator.GetFolderMenuBitmap()) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_OPEN_ARCHIVE_HERE, false, hFldBmp);
            }
        }

        if (isFolder) {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_OPEN_NEW_WINDOW, s.ctxOpenNewWindow);
            if (HBITMAP hExpBmp = m_shellEmulator.GetExplorerMenuBitmap()) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_OPEN_NEW_WINDOW, false, hExpBmp);
            }
            if (IsFolderPinnedToQuickAccess(item.fullPath)) {
                AppendMenuW(hMenu, MF_STRING, CMD_CTX_UNPIN_QUICK, s.ctxUnpinQuickAccess);
            } else {
                AppendMenuW(hMenu, MF_STRING, CMD_CTX_PIN_QUICK, s.ctxPinQuickAccess);
            }
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_TERMINAL, s.ctxOpenTerminal);
            if (HBITMAP hTermBmp = m_shellEmulator.GetTerminalMenuBitmap()) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_TERMINAL, false, hTermBmp);
            }
        } else if (isImg || item.isVideo || item.isAudio) {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_FULLVIEWER, s.ctxFullViewer);
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_FULLSCREEN, s.ctxFullScreen);
            if (isImg) {
                AppendMenuW(hMenu, MF_STRING, CMD_CTX_EDIT_IMAGE, s.ctxEdit);
                AppendMenuW(hMenu, MF_STRING, CMD_CTX_SET_WALLPAPER, s.ctxSetWallpaper);
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                std::vector<std::wstring> selImgs = GetSelectedImagePaths(hitIndex);
                if (!selImgs.empty()) {
                    HMENU hImgTools = BuildImageToolsSubmenu(selImgs);
                    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hImgTools),
                        m_lang == Lang::PL ? L"\xD83D\xDCD0 Narzędzia obrazu (Rozmiar / Limit KB / Format)"
                                           : L"\xD83D\xDCD0 Image Tools (Resize / Target KB / Format)");
                }
                AppendMenuW(hMenu, MF_STRING, CMD_CTX_ROTATE_CW, s.ctxRotateRight);
                AppendMenuW(hMenu, MF_STRING, CMD_CTX_ROTATE_CCW, s.ctxRotateLeft);
            }
        }

        if (!isFolder) {
            HMENU hOpenWith = CreatePopupMenu();
            m_openWithMenuApps.clear();
#ifdef _WIN32
            // "Choose another app" now; the programs for this kind of file come in front of it when the submenu
            // opens (Windows takes 0.2 to 0.7 s to say which ones it recommends; Explorer fills it late too)
            m_openWithPopup = hOpenWith;
            m_openWithExt = item.ext;
            m_openWithIsImage = isImg;
            m_openWithFilled = false;
#else
            // The X11 menus do not tell when a submenu opens: the list goes in now
            m_openWithMenuApps = m_shellEmulator.OpenWithAppsFor(item.ext, isImg);
            ShellMenuEmulator::AddOpenWithItems(hOpenWith, m_openWithMenuApps, CMD_BASE_OPENWITH);
#endif
            AppendMenuW(hOpenWith, MF_STRING, CMD_CTX_OPEN_WITH_DIALOG, s.ctxChooseAnotherApp);
            AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hOpenWith), s.ctxOpenWith);
        }

        if (m_shellEmulator.Has7Zip()) {
            HMENU h7z = CreatePopupMenu();
            std::wstring stem = item.displayName;
            bool isArchive = (item.ext == L".zip" || item.ext == L".7z" || item.ext == L".rar" ||
                              item.ext == L".tar" || item.ext == L".gz" || item.ext == L".iso");
            if (!isFolder && isArchive) {
                AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_OPEN_ARCHIVE, m_lang == Lang::PL ? L"Otwórz archiwum" : L"Open archive");
                AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_EXTRACT_FILES, m_lang == Lang::PL ? L"Wypakuj pliki..." : L"Extract files...");
                AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_EXTRACT_HERE, m_lang == Lang::PL ? L"Wypakuj tutaj" : L"Extract Here");
                std::wstring extSub = (m_lang == Lang::PL ? L"Wypakuj do \"" : L"Extract to \"") + stem + L"\\\"";
                AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_EXTRACT_SUBFOLDER, extSub.c_str());
                AppendMenuW(h7z, MF_SEPARATOR, 0, nullptr);
            }
            AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_ADD_DIALOG, m_lang == Lang::PL ? L"Dodaj do archiwum..." : L"Add to archive...");
            std::wstring add7z = (m_lang == Lang::PL ? L"Dodaj do \"" : L"Add to \"") + stem + L".7z\"";
            std::wstring addZip = (m_lang == Lang::PL ? L"Dodaj do \"" : L"Add to \"") + stem + L".zip\"";
            AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_ADD_7Z, add7z.c_str());
            AppendMenuW(h7z, MF_STRING, CMD_BASE_7ZIP + SZ_ADD_ZIP, addZip.c_str());
            AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(h7z), L"7-Zip");
            if (HBITMAP h7zBmp = m_shellEmulator.Get7ZipMenuBitmap()) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, static_cast<UINT>(GetMenuItemCount(hMenu) - 1), true, h7zBmp);
            }
        }

        regVerbs = m_shellEmulator.GetDiscoveredVerbs(!isFolder, isFolder, false);
        if (!regVerbs.empty()) {
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            for (size_t i = 0; i < regVerbs.size() && i < 20; ++i) {
                UINT id = CMD_BASE_REG_VERBS + static_cast<UINT>(i);
                AppendMenuW(hMenu, MF_STRING, id, regVerbs[i].label.c_str());
                if (regVerbs[i].hMenuBmp) {
                    ShellMenuEmulator::AttachMenuBitmap(hMenu, id, false, regVerbs[i].hMenuBmp);
                }
            }
        }

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        HMENU hSendTo = CreatePopupMenu();
        for (size_t i = 0; i < sendToTargets.size() && i < 40; ++i) {
            UINT id = CMD_BASE_SENDTO + static_cast<UINT>(i);
            AppendMenuW(hSendTo, MF_STRING, id, sendToTargets[i].label.c_str());
            if (sendToTargets[i].hMenuBmp) {
                ShellMenuEmulator::AttachMenuBitmap(hSendTo, id, false, sendToTargets[i].hMenuBmp);
            }
        }
        AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hSendTo), s.ctxSendTo);

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_CUT, s.ctxCut);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_COPY, s.ctxCopy);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_COPY_PATH, s.ctxCopyPath);

        // Paste without an empty spot to click (a folder full of items): next to this item, and for a folder
        // also into it. The entry names what is on the clipboard.
        {
            const bool pl = (m_lang == Lang::PL);
            std::vector<std::wstring> clipPaths;
            bool clipIsMove = false;
            const bool hasClipFiles = FileEngine::ReadFilesFromClipboard(m_hwnd, clipPaths, clipIsMove) && !clipPaths.empty();
            auto forMenu = [](std::wstring text) {          // '&' would underline the next letter instead
                for (size_t at = text.find(L'&'); at != std::wstring::npos; at = text.find(L'&', at + 2)) text.insert(at, 1, L'&');
                return text;
            };
            std::wstring what;
            if (clipPaths.size() == 1) {
                std::wstring name = PathUtils::GetFileName(PathUtils::TrimTrailingSlashes(clipPaths[0]));
                if (name.size() > 40) name = name.substr(0, 38) + L"\x2026";
                what = pl ? (L"\x201E" + name + L"\x201D ") : (L"\"" + name + L"\" ");
            } else if (clipPaths.size() > 1) {
                const size_t n = clipPaths.size();
                const bool few = (n % 10 >= 2 && n % 10 <= 4) && !(n % 100 >= 12 && n % 100 <= 14);
                what = std::to_wstring(n) + (pl ? (few ? L" elementy " : L" element\x00F3w ") : L" items ");
            }
            const UINT state = hasClipFiles ? MF_ENABLED : MF_GRAYED;
            const std::wstring nextTo = pl
                ? (L"Wklej " + what + (isFolder ? L"tutaj (obok tego folderu)" : L"tutaj (obok tego pliku)"))
                : (L"Paste " + what + (isFolder ? L"here (next to this folder)" : L"here (next to this file)"));
            AppendMenuW(hMenu, MF_STRING | state, CMD_CTX_PASTE_NEXT_TO, forMenu(nextTo).c_str());
            if (isFolder) {
                const std::wstring into = pl ? (L"Wklej " + what + L"do folderu \x201E" + item.name + L"\x201D")
                                             : (L"Paste " + what + L"into \"" + item.name + L"\"");
                AppendMenuW(hMenu, MF_STRING | state, CMD_CTX_PASTE_INTO_FOLDER, forMenu(into).c_str());
            }
        }

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_CREATE_SHORTCUT, s.ctxCreateShortcut);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_RECYCLE, s.ctxDeleteRecycle);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_DELETE_PERM, s.ctxDeletePerm);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_CHECK_LOCKS, s.ctxCheckLocks);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_RENAME, s.ctxRename);

        // Refresh without an empty spot to click (in Details / Treemap / Sunburst / FullViewer, rows cover the view)
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_REFRESH, s.ctxRefresh);

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_PROPERTIES, s.ctxProperties);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_EXPLORER, s.ctxOpenExplorer);
        if (HBITMAP hExpBmp = m_shellEmulator.GetExplorerMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_EXPLORER, false, hExpBmp);
        }
#ifndef E2_WIN32_HAL
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_NATIVE_SHELL_MENU, s.ctxNativeShellMenu);
#endif
    } else {
        HMENU hViewMenu = CreatePopupMenu();
        auto addViewOption = [&](int cmdId, const wchar_t* label, bool isCurrent) {
            AppendMenuW(hViewMenu, MF_STRING | (isCurrent ? MF_CHECKED : MF_UNCHECKED), cmdId, label);
        };
        addViewOption(CMD_VIEW_JUMBO,       s.viewJumbo,       m_viewMode == ViewMode::JumboIcons);
        addViewOption(CMD_VIEW_EXTRALARGE,  s.viewExtraLarge,  m_viewMode == ViewMode::ExtraLargeIcons);
        addViewOption(CMD_VIEW_LARGE,       s.viewLarge,       m_viewMode == ViewMode::LargeIcons);
        addViewOption(CMD_VIEW_MEDIUM,      s.viewMedium,      m_viewMode == ViewMode::MediumIcons);
        addViewOption(CMD_VIEW_SMALL,       s.viewSmall,       m_viewMode == ViewMode::SmallIcons);
        addViewOption(CMD_VIEW_LIST,        s.viewList,        m_viewMode == ViewMode::List);
        addViewOption(CMD_VIEW_DETAILS,     s.viewDetails,     m_viewMode == ViewMode::Details);
        addViewOption(CMD_VIEW_PROPORTIONS, s.viewProportions, m_viewMode == ViewMode::Proportions);
        addViewOption(CMD_VIEW_PIECHART,    s.viewPieChart,    m_viewMode == ViewMode::PieChart);
        AppendMenuW(hViewMenu, MF_SEPARATOR, 0, nullptr);
        addViewOption(CMD_VIEW_FULLVIEWER, s.viewFullViewer, m_viewMode == ViewMode::FullViewer);
        addViewOption(CMD_VIEW_FULLSCREEN, s.viewFullScreen, m_isFullScreen);
        AppendMenuW(hViewMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hViewMenu, MF_STRING | (m_showNavPane ? MF_CHECKED : MF_UNCHECKED), CMD_TOGGLE_NAVPANE,
                    m_lang == Lang::PL ? L"Okienko nawigacji" : L"Navigation pane");
        AppendMenuW(hViewMenu, MF_STRING | (m_showPreviewPane ? MF_CHECKED : MF_UNCHECKED), CMD_TOGGLE_PREVIEWPANE,
                    m_lang == Lang::PL ? L"Okienko podglądu" : L"Preview pane");
        AppendMenuW(hViewMenu, MF_STRING | (m_showExtensions ? MF_CHECKED : MF_UNCHECKED), CMD_TOGGLE_EXT, s.chkFileExt);
        AppendMenuW(hViewMenu, MF_STRING | (m_showHidden ? MF_CHECKED : MF_UNCHECKED), CMD_TOGGLE_HIDDEN, s.chkHiddenItems);
        AppendMenuW(hViewMenu, MF_STRING | (m_gitEnabled ? MF_CHECKED : MF_UNCHECKED), CMD_TOGGLE_GIT,
                    m_lang == Lang::PL ? L"Integracja Git / SVN" : L"Git / SVN integration");
        AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hViewMenu), s.ctxViewSubmenu);

        HMENU hSortMenu = CreatePopupMenu();
        AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::Name ? MF_CHECKED : 0), CMD_SORT_NAME, s.colName);
        AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::DateModified ? MF_CHECKED : 0), CMD_SORT_DATE, s.colDateModified);
        AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::Type ? MF_CHECKED : 0), CMD_SORT_TYPE, s.colType);
        AppendMenuW(hSortMenu, MF_STRING | (m_sortCol == SortColumn::Size ? MF_CHECKED : 0), CMD_SORT_SIZE, s.colSize);
        AppendMenuW(hSortMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hSortMenu, MF_STRING | (m_sortAsc ? MF_CHECKED : 0), CMD_SORT_ASC, s.ctxSortAsc);
        AppendMenuW(hSortMenu, MF_STRING | (!m_sortAsc ? MF_CHECKED : 0), CMD_SORT_DESC, s.ctxSortDesc);
        AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hSortMenu), s.ctxSortBySubmenu);

        HMENU hGroupMenu = CreatePopupMenu();
        AppendMenuW(hGroupMenu, MF_STRING | (m_groupBy == GroupByMode::None ? MF_CHECKED : 0), CMD_GROUP_NONE, s.ctxGroupNone);
        AppendMenuW(hGroupMenu, MF_STRING | (m_groupBy == GroupByMode::NameInitial ? MF_CHECKED : 0), CMD_GROUP_NAME, s.colName);
        AppendMenuW(hGroupMenu, MF_STRING | (m_groupBy == GroupByMode::DateBucket ? MF_CHECKED : 0), CMD_GROUP_DATE, s.colDateModified);
        AppendMenuW(hGroupMenu, MF_STRING | (m_groupBy == GroupByMode::FileType ? MF_CHECKED : 0), CMD_GROUP_TYPE, s.colType);
        AppendMenuW(hGroupMenu, MF_STRING | (m_groupBy == GroupByMode::SizeTier ? MF_CHECKED : 0), CMD_GROUP_SIZE, s.colSize);
        AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hGroupMenu), s.ctxGroupBySubmenu);

        AppendMenuW(hMenu, MF_STRING, CMD_CTX_REFRESH, s.ctxRefresh);

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        bool hasClipFiles = IsClipboardFormatAvailable(CF_HDROP) != FALSE;
        AppendMenuW(hMenu, MF_STRING | (hasClipFiles ? MF_ENABLED : MF_GRAYED), CMD_CTX_PASTE, s.ctxPaste);
        AppendMenuW(hMenu, MF_STRING | (hasClipFiles ? MF_ENABLED : MF_GRAYED), CMD_CTX_PASTE_VERIFIED,
                    m_lang == Lang::PL ? L"Wklej + Weryfikuj XXH64" : L"Paste + Verify XXH64");
        AppendMenuW(hMenu, MF_STRING | (hasClipFiles ? MF_ENABLED : MF_GRAYED), CMD_CTX_PASTE_SHORTCUT, s.ctxPasteShortcut);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_UNDO_DELETE, s.ctxUndoDelete);

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_TERMINAL, s.ctxOpenTerminal);
        if (HBITMAP hTermBmp = m_shellEmulator.GetTerminalMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_TERMINAL, false, hTermBmp);
        }
        if (IsFolderPinnedToQuickAccess(m_currentPath)) {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_UNPIN_QUICK, s.ctxUnpinQuickAccess);
        } else {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_PIN_QUICK, s.ctxPinQuickAccess);
        }
        regVerbs = m_shellEmulator.GetDiscoveredVerbs(false, false, true);
        for (size_t i = 0; i < regVerbs.size() && i < 20; ++i) {
            UINT id = CMD_BASE_REG_VERBS + static_cast<UINT>(i);
            AppendMenuW(hMenu, MF_STRING, id, regVerbs[i].label.c_str());
            if (regVerbs[i].hMenuBmp) {
                ShellMenuEmulator::AttachMenuBitmap(hMenu, id, false, regVerbs[i].hMenuBmp);
            }
        }

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        HMENU hNewMenu = CreatePopupMenu();
        AppendMenuW(hNewMenu, MF_STRING, CMD_NEW_FOLDER_CTX, s.ctxNewFolder);
        if (HBITMAP hFldBmp = m_shellEmulator.GetFolderMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hNewMenu, CMD_NEW_FOLDER_CTX, false, hFldBmp);
        }
        AppendMenuW(hNewMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hNewMenu, MF_STRING, CMD_NEW_BMP_FILE, s.ctxNewBmp);
        AppendMenuW(hNewMenu, MF_STRING, CMD_NEW_TXT_FILE, s.ctxNewTxt);
        AppendMenuW(hNewMenu, MF_STRING, CMD_NEW_PY_FILE, s.ctxNewPy);
        AppendMenuW(hNewMenu, MF_STRING, CMD_NEW_MD_FILE, s.ctxNewMd);
        AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hNewMenu), s.ctxNew);

        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        if (!IsVirtualFolder(m_currentPath) && !FtpClient::IsFtpPath(m_currentPath) && !RepoBrowser::IsRepoUrl(m_currentPath)) {
            AppendMenuW(hMenu, MF_STRING, CMD_CTX_CHECK_LOCKS, s.ctxCheckLocks);
        }
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_PROPERTIES, s.ctxProperties);
        AppendMenuW(hMenu, MF_STRING, CMD_CTX_EXPLORER, s.ctxOpenExplorer);
        if (HBITMAP hExpBmp = m_shellEmulator.GetExplorerMenuBitmap()) {
            ShellMenuEmulator::AttachMenuBitmap(hMenu, CMD_CTX_EXPLORER, false, hExpBmp);
        }
    }

    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenX, screenY, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);
    m_openWithPopup = nullptr;
    openWithApps = std::move(m_openWithMenuApps);
    m_openWithMenuApps.clear();
    if (cmd <= 0) return;

    if (cmd >= CMD_IMG_TOGGLE_OVERWRITE && cmd <= CMD_IMG_CONVERT_BMP) {
        HandleImageToolCommand(cmd, hitIndex);
        return;
    }

    if (cmd == CMD_TOGGLE_GIT) {
        ExecuteRibbonCommand(cmd);
        return;
    }

    if (cmd >= CMD_TOGGLE_NAVPANE && cmd <= CMD_VIEW_PIECHART) {
        ExecuteRibbonCommand(cmd);
        return;
    }

    if (cmd >= CMD_SORT_NAME && cmd <= CMD_SORT_DESC) {
        if (cmd == CMD_SORT_NAME) m_sortCol = SortColumn::Name;
        else if (cmd == CMD_SORT_DATE) m_sortCol = SortColumn::DateModified;
        else if (cmd == CMD_SORT_TYPE) m_sortCol = SortColumn::Type;
        else if (cmd == CMD_SORT_SIZE) m_sortCol = SortColumn::Size;
        else if (cmd == CMD_SORT_ASC)  m_sortAsc = true;
        else if (cmd == CMD_SORT_DESC) m_sortAsc = false;
        ApplyFilterAndSort();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if ((cmd >= CMD_GROUP_NONE && cmd <= CMD_GROUP_TYPE) || cmd == CMD_GROUP_SIZE) {
        if (cmd == CMD_GROUP_NONE)      m_groupBy = GroupByMode::None;
        else if (cmd == CMD_GROUP_NAME) m_groupBy = GroupByMode::NameInitial;
        else if (cmd == CMD_GROUP_DATE) m_groupBy = GroupByMode::DateBucket;
        else if (cmd == CMD_GROUP_TYPE) m_groupBy = GroupByMode::FileType;
        else if (cmd == CMD_GROUP_SIZE) m_groupBy = GroupByMode::SizeTier;
        ApplyFilterAndSort();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (cmd == CMD_NEW_FOLDER_CTX) {
        CreateNewFolderAction();
        return;
    }
    if (cmd >= CMD_NEW_TXT_FILE && cmd <= CMD_NEW_MD_FILE) {
        if (RefuseReadOnlyFolder(m_currentPath)) return;
        std::wstring ext = L".txt";
        std::wstring base = (m_lang == Lang::PL) ? L"Nowy dokument tekstowy" : L"New Text Document";
        if (cmd == CMD_NEW_BMP_FILE) { ext = L".bmp"; base = (m_lang == Lang::PL) ? L"Nowy obraz" : L"New Bitmap Image"; }
        else if (cmd == CMD_NEW_PY_FILE) { ext = L".py"; base = L"script"; }
        else if (cmd == CMD_NEW_MD_FILE) { ext = L".md"; base = L"README"; }

        std::wstring created;
        if (ShellMenuEmulator::CreateNewEmptyFile(m_currentPath, base, ext, created)) {
            RefreshCurrentFolder(created);
            StartInlineRename();
        }
        return;
    }

    if (cmd >= CMD_BASE_7ZIP && cmd < CMD_BASE_7ZIP + 20) {
        m_shellEmulator.Execute7ZipAction(cmd - CMD_BASE_7ZIP, GetSelectedPaths(), m_currentPath);
        return;
    }

    if (cmd >= CMD_BASE_OPENWITH && cmd < CMD_BASE_OPENWITH + static_cast<int>(openWithApps.size())) {
        const auto& app = openWithApps[cmd - CMD_BASE_OPENWITH];
        // The selected files of the clicked file's type (the list was made for that type), else the clicked file
        std::vector<std::wstring> paths;
        const std::wstring clickedPath = (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) ? m_items[hitIndex].fullPath : std::wstring();
        const std::wstring clickedExt = PathUtils::GetExtension(clickedPath);       // lower case
        for (const std::wstring& p : GetSelectedPaths()) {
            if (PathUtils::GetExtension(p) == clickedExt) paths.push_back(p);
        }
        if (paths.empty() && !clickedPath.empty()) paths.push_back(clickedPath);
        if (!ShellMenuEmulator::LaunchOpenWithApp(m_hwnd, app, paths, m_currentPath)) {
            m_statusToast = (m_lang == Lang::PL ? L"\x26A0 Nie udało się otworzyć w: " : L"\x26A0 Could not open with: ") + app.name;
            m_statusToastExpireTick = GetTickCount64() + 4000;
            EnsureWorkAnimTimerState();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return;
    }

    if (cmd >= CMD_BASE_SENDTO && cmd < CMD_BASE_SENDTO + static_cast<int>(sendToTargets.size())) {
        const auto& target = sendToTargets[cmd - CMD_BASE_SENDTO];
        auto paths = GetSelectedPaths();
        if (!paths.empty()) {
            if (target.isDesktopShortcut) {
                PWSTR pszDesk = nullptr;
                if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &pszDesk)) && pszDesk) {
                    std::wstring deskDir = PathUtils::EnsureTrailingSlash(pszDesk);
                    CoTaskMemFree(pszDesk);
                    for (const auto& p : paths) CreateShortcutIn(deskDir, p);
                }
            } else if (target.isZipArchive) {
                CompressToZip(paths);
            } else if (!FileEngine::DropOnShellItem(target.targetPath, paths)) {
                // Through the entry's own handler, as Windows Explorer does; without one (Linux), a shortcut or a
                // program gets every item on its command line (it used to get only the first)
                const std::wstring ext = PathUtils::GetExtension(target.targetPath);     // (lower case)
                if (ext == L".lnk" || ext == L".exe") {
                    std::wstring args;
                    for (const auto& p : paths) args += (args.empty() ? L"\"" : L" \"") + p + L"\"";
                    ShellExecuteW(m_hwnd, L"open", target.targetPath.c_str(), args.c_str(), m_currentPath.c_str(), SW_SHOWNORMAL);
                }
            }
        }
        return;
    }

    if (cmd >= CMD_BASE_REG_VERBS && cmd < CMD_BASE_REG_VERBS + static_cast<int>(regVerbs.size())) {
        const auto& verb = regVerbs[cmd - CMD_BASE_REG_VERBS];
        std::wstring targetPath = m_currentPath;
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            targetPath = m_items[hitIndex].fullPath;
        }
        ShellMenuEmulator::ExecuteVerbCommand(verb, targetPath);
        return;
    }

    switch (cmd) {
    case CMD_CTX_OPEN:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            const FileEntry& targetItem = m_items[hitIndex];
            if (targetItem.isDirectory) {
                NavigateTo(targetItem.fullPath, true);
            } else if (OpensInBuiltInViewer(targetItem, m_openImagesExternally, m_openMediaExternally)) {
                ToggleFullViewerMode();
            } else {
                std::wstring arcFile, innerPath;
                if (ArchiveExplorer::SplitVirtualArchivePath(targetItem.fullPath, arcFile, innerPath) && !innerPath.empty()) {
                    std::wstring tempFile;
                    if (ArchiveExplorer::ExtractSingleEntryToTempFile(arcFile, innerPath, tempFile)) {
                        FileEngine::OpenFileOrProperties(m_hwnd, tempFile, false);
                        break;
                    }
                }
                if (FtpClient::IsFtpPath(targetItem.fullPath)) {
                    std::wstring tempFile;
                    if (FtpClient::DownloadFtpFileToTempCache(targetItem.fullPath, tempFile)) {
                        FileEngine::OpenFileOrProperties(m_hwnd, tempFile, false);
                        break;
                    }
                }
                if (RepoBrowser::IsRepoUrl(targetItem.fullPath)) {
                    std::wstring tempFile, err;
                    if (RepoBrowser::FetchFileToTemp(targetItem.fullPath, tempFile, &err)) {
                        FileEngine::OpenFileOrProperties(m_hwnd, tempFile, false);
                    } else {
                        m_statusToast = (m_lang == Lang::PL ? L"\x26A0 Nie udało się pobrać pliku z repozytorium: " : L"\x26A0 Could not download the file from the repository: ") + err;
                        m_statusToastExpireTick = GetTickCount64() + 5000;
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                    }
                    break;
                }
                FileEngine::OpenFileOrProperties(m_hwnd, targetItem.fullPath, false);
            }
        }
        break;
    case CMD_CTX_OPEN_ARCHIVE_HERE:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            NavigateTo(m_items[hitIndex].fullPath, true);
        }
        break;
    case CMD_CTX_OPEN_NEW_WINDOW:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            wchar_t selfExe[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, selfExe, MAX_PATH);
            std::wstring qArg = L"\"" + m_items[hitIndex].fullPath + L"\"";
            ShellExecuteW(nullptr, L"open", selfExe, qArg.c_str(), nullptr, SW_SHOWNORMAL);
        }
        break;
    case CMD_CTX_PIN_QUICK:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size()) && m_items[hitIndex].isDirectory) {
            PinFolderToQuickAccess(m_items[hitIndex].fullPath);
        } else {
            PinFolderToQuickAccess(m_currentPath);
        }
        break;
    case CMD_CTX_UNPIN_QUICK:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size()) && m_items[hitIndex].isDirectory) {
            UnpinFolderFromQuickAccess(m_items[hitIndex].fullPath);
        } else {
            UnpinFolderFromQuickAccess(m_currentPath);
        }
        break;
    case CMD_CTX_FULLVIEWER:     ToggleFullViewerMode(); break;
    case CMD_CTX_FULLSCREEN:     ToggleFullScreen(); break;
    case CMD_CTX_EDIT_IMAGE:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            std::wstring qArg = L"\"" + m_items[hitIndex].fullPath + L"\"";
            ShellExecuteW(m_hwnd, L"open", L"mspaint.exe", qArg.c_str(), nullptr, SW_SHOWNORMAL);
        }
        break;
    case CMD_CTX_SET_WALLPAPER:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(m_items[hitIndex].fullPath.c_str()), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        }
        break;
    case CMD_CTX_ROTATE_CW:
    case CMD_CTX_ROTATE_CCW: {
        std::vector<std::wstring> toRotate = GetSelectedPaths();
        if (toRotate.empty() && hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            toRotate.push_back(m_items[hitIndex].fullPath);
        }
        if (!toRotate.empty()) {
            m_imageCache.QueueRotateImages(toRotate, cmd == CMD_CTX_ROTATE_CW);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        break;
    }
    case CMD_CTX_OPEN_WITH_DIALOG:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            ShellMenuEmulator::ShowOpenWithDialog(m_hwnd, m_items[hitIndex].fullPath);
        }
        break;
    case CMD_CTX_CREATE_SHORTCUT:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            std::wstring lnkPath;
            if (CreateShortcutIn(m_currentPath, m_items[hitIndex].fullPath, &lnkPath)) {
                RefreshCurrentFolder(lnkPath);
            }
        }
        break;
    case CMD_CTX_PASTE_SHORTCUT:
        ExecuteRibbonCommand(CMD_PASTE_SHORTCUT);       // the same as "Wklej skrót" on the ribbon
        break;
    case CMD_CTX_EXPLORER:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size()))
            FileEngine::OpenInClassicExplorer(m_items[hitIndex].fullPath, true);
        else
            FileEngine::OpenInClassicExplorer(m_currentPath, false);
        break;
    case CMD_CTX_TERMINAL:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size()) && m_items[hitIndex].isDirectory)
            FileEngine::OpenTerminalInFolder(m_items[hitIndex].fullPath);
        else
            FileEngine::OpenTerminalInFolder(m_currentPath);
        break;
    case CMD_CTX_CUT:            CopySelected(true); break;
    case CMD_CTX_COPY:           CopySelected(false); break;
    case CMD_CTX_PASTE:          PasteIntoCurrent(); break;
    case CMD_CTX_PASTE_VERIFIED: PasteIntoCurrent(true); break;
    case CMD_CTX_PASTE_NEXT_TO:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            // Search results come from many folders: the item's own folder. Otherwise the folder on screen,
            // exactly as a paste on its background (FTP and archive folders included).
            PasteInto(m_isSearchActive ? PathUtils::GetParentPath(m_items[hitIndex].fullPath) : m_currentPath);
        }
        break;
    case CMD_CTX_PASTE_INTO_FOLDER:
        if (hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size()) && m_items[hitIndex].isDirectory) {
            PasteInto(m_items[hitIndex].fullPath);
        }
        break;
    case CMD_CTX_COPY_PATH:      CopySelectedPaths(); break;
    case CMD_CTX_RESTORE_RECYCLE:     RestoreRecycleBinItems(false); break;
    case CMD_CTX_RESTORE_ALL_RECYCLE: RestoreRecycleBinItems(true); break;
    case CMD_CTX_EMPTY_RECYCLE_BIN:   EmptyRecycleBinAction(); break;
    case CMD_CTX_DELETE_RECYCLE: DeleteSelectedItems(false); break;
    case CMD_CTX_DELETE_PERM:    DeleteSelectedItems(true); break;
    case CMD_CTX_RENAME:         StartInlineRename(); break;
    case CMD_CTX_UNDO_DELETE:    PerformUndoDelete(); break;
    case CMD_CTX_NATIVE_SHELL_MENU: {
        auto selPaths = GetSelectedPaths();
        if (!selPaths.empty()) {
            ShellMenuEmulator::ShowNativeShellContextMenu(m_hwnd, selPaths, screenX, screenY);
            RefreshCurrentFolder();
        }
        break;
    }
    case CMD_CTX_CHECK_LOCKS: {
        auto paths = GetSelectedPaths();
        if (paths.empty() && hitIndex >= 0 && hitIndex < static_cast<int>(m_items.size())) {
            paths.push_back(m_items[hitIndex].fullPath);
        }
        if (paths.empty() && !m_currentPath.empty()) {
            paths.push_back(m_currentPath);
        }
        OpenLockInspectorForPaths(paths);
        break;
    }
    case CMD_CTX_PROPERTIES: {
        auto paths = GetSelectedPaths();
        if (!paths.empty() && hitIndex >= 0) ShowSelectionProperties(paths);
        else ShowItemProperties(m_hwnd, m_currentPath, m_lang);
        break;
    }
    case CMD_CTX_REFRESH:        RefreshFromUser(); break;
    }
}

void ExplorerApp::ToggleFullViewerMode() {
    m_viewerCropMode = false;       // a crop frame does not outlive the visit to the viewer
    if (m_viewMode == ViewMode::FullViewer) {
        if (m_isFullScreen) ToggleFullScreen();
        m_mediaPlayer.CloseMedia();
        KillTimer(m_hwnd, ID_TIMER_MEDIA);
        m_viewMode = m_lastNonViewerMode;
        EnsureItemVisible(m_focusedIndex);
    } else {
        m_lastNonViewerMode = m_viewMode;
        m_viewMode = ViewMode::FullViewer;
        if (m_focusedIndex < 0 ||
            (!m_items[m_focusedIndex].isImage && !m_items[m_focusedIndex].isVideo && !m_items[m_focusedIndex].isAudio)) {
            for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
                if (m_items[i].isImage || m_items[i].isVideo || m_items[i].isAudio) {
                    SelectSingle(i, true);
                    break;
                }
            }
            if (m_focusedIndex < 0 && !m_items.empty()) SelectSingle(0, true);
        }
        ResetViewerZoom();
        EnsureItemVisible(m_focusedIndex);
        SyncMediaPlayerToSelection();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ToggleFullScreen() {
    DWORD style = GetWindowLongW(m_hwnd, GWL_STYLE);
    if (!m_isFullScreen) {
        if (m_viewMode != ViewMode::FullViewer) {
            m_lastNonViewerMode = m_viewMode;
            m_viewMode = ViewMode::FullViewer;
            if (m_focusedIndex < 0 && !m_items.empty()) SelectSingle(0, true);
        }
        GetWindowPlacement(m_hwnd, &m_prevWndPlacement);
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongW(m_hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(m_hwnd, HWND_TOP,
                mi.rcMonitor.left, mi.rcMonitor.top,
                mi.rcMonitor.right - mi.rcMonitor.left,
                mi.rcMonitor.bottom - mi.rcMonitor.top,
                SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            m_isFullScreen = true;
        }
        SyncMediaPlayerToSelection();
    } else {
        SetWindowLongW(m_hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(m_hwnd, &m_prevWndPlacement);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        m_isFullScreen = false;
    }
    ResetViewerZoom();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// The side of the viewer a click at (x, y) steps to: -1 the previous file, +1 the next one, 0 none. Only for a
// picture shown whole (zoomed in, a press is the start of a pan), not while cropping, comparing or playing a film,
// and only towards a file the viewer can show.
int ExplorerApp::ViewerSideForClick(float x, float y) const {
    if (m_viewMode != ViewMode::FullViewer || m_items.empty() || IsViewerCropping() || m_viewerCompareMode || m_mediaPlayer.HasMedia()) return 0;
    if (m_viewerZoom > 1.0f || m_viewerActualPixels) return 0;
    const D2D1_RECT_F& area = m_viewerCanvasRect;
    if (!(y >= area.top && y < area.bottom)) return 0;
    const int side = ViewerSideZone(x, area.left, area.right);
    const int count = static_cast<int>(m_items.size());
    const int cur = (m_focusedIndex >= 0 && m_focusedIndex < count) ? m_focusedIndex : 0;
    if (side == 0 || !m_items[cur].isImage) return 0;
    for (int i = cur + side; i >= 0 && i < count; i += side) {
        if (m_items[i].isImage || m_items[i].isVideo || m_items[i].isAudio) return side;
    }
    return 0;
}

bool ExplorerApp::StepViewerPage(int delta) {
    if (m_viewMode != ViewMode::FullViewer || (delta < 0 ? m_viewerPage == 0 : m_viewerPage + 1 >= m_viewerPages)) return false;
    m_viewerPage += static_cast<uint32_t>(delta);
    m_viewerCropMode = false;
    ResetViewerZoom();
    return true;
}

uint32_t ExplorerApp::ShownPicturePage(const std::wstring& path) const {
    if (m_viewMode == ViewMode::FullViewer && m_viewerPagePath == path) return m_viewerPage;
    return m_contentPane.ShownPicturePage(path);
}

void ExplorerApp::StepViewerImage(int delta) {
    if (m_items.empty()) return;
    int cur = (m_focusedIndex >= 0) ? m_focusedIndex : 0;

    int count = static_cast<int>(m_items.size());
    for (int step = 1; step <= count; ++step) {
        int candidate = cur + delta * step;
        if (candidate < 0 || candidate >= count) break;
        if (m_items[candidate].isImage || m_items[candidate].isVideo || m_items[candidate].isAudio) {
            SelectSingle(candidate, true);
            ResetViewerZoom();
            EnsureItemVisible(candidate);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }

    int fallback = std::clamp(cur + delta, 0, count - 1);
    SelectSingle(fallback, true);
    ResetViewerZoom();
    EnsureItemVisible(fallback);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ResetViewerZoom() {
    m_viewerZoom = 1.0f;
    m_viewerActualPixels = false;
    m_viewerPanX = 0.0f;
    m_viewerPanY = 0.0f;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::SetViewerZoom100() {
    m_viewerActualPixels = true;
    m_viewerZoom = 1.0f;
    m_viewerPanX = 0.0f;
    m_viewerPanY = 0.0f;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---- Full viewer: turning and cropping a picture, saved into the file ----------------------------------------

bool ExplorerApp::IsViewerCropping() const {
    return m_viewerCropMode && m_viewMode == ViewMode::FullViewer &&
           m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size()) &&
           m_items[m_focusedIndex].fullPath == m_viewerCropPath;
}

// The picture the viewer shows, when it is a file that can be changed: on a disk (not inside an archive, on an
// FTP server or in a repository) and not being saved at this very moment. Says why when it is not.
bool ExplorerApp::ViewerPictureIsEditable(std::wstring* outPath) {
    if (m_viewMode != ViewMode::FullViewer || m_focusedIndex < 0 || m_focusedIndex >= static_cast<int>(m_items.size())) return false;
    const FileEntry& item = m_items[m_focusedIndex];
    if (!item.isImage) return false;
    const bool pl = (m_lang == Lang::PL);
    std::wstring arcFile, innerPath;
    const bool insideArchive = ArchiveExplorer::SplitVirtualArchivePath(item.fullPath, arcFile, innerPath) && !innerPath.empty();
    if (insideArchive || FtpClient::IsFtpPath(item.fullPath) || RepoBrowser::IsRepoUrl(item.fullPath) ||
        GetFileAttributesW(item.fullPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        m_statusToast = pl ? L"\x26A0 Ten obraz nie leży na dysku (archiwum, FTP lub repozytorium): skopiuj go najpierw do folderu"
                           : L"\x26A0 This picture is not a file on a disk (archive, FTP or repository): copy it to a folder first";
        m_statusToastExpireTick = GetTickCount64() + 5000;
        EnsureWorkAnimTimerState();
        return false;
    }
    if (m_imageCache.IsPathRotating(item.normKey)) return false;        // the last change is still being saved
    if (outPath) *outPath = item.fullPath;
    return true;
}

void ExplorerApp::RotateViewerPicture(bool clockwise) {
    std::wstring path;
    if (!ViewerPictureIsEditable(&path)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_viewerCropMode = false;
    // Through the transform queue rather than QueueRotateImages: its result comes back, so a format that cannot be
    // written is reported instead of nothing happening
    ImageTransformParams params;
    params.kind = clockwise ? ImageTransformKind::RotateCW : ImageTransformKind::RotateCCW;
    params.overwriteOriginal = true;
    params.sameFormatOnly = true;
    m_imageCache.QueueTransformImages({ path }, params);
    ResetViewerZoom();
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::BeginViewerCrop() {
    std::wstring path;
    if (!ViewerPictureIsEditable(&path)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    const bool pl = (m_lang == Lang::PL);
    // The picture's size as it is shown: read from the file (the side-by-side comparison draws no single picture
    // to take it from), or from what was drawn last for the formats only our own readers know
    uint32_t picW = 0, picH = 0;
    if (m_viewerPage > 0 || !ShellMenuEmulator::ProbeImageDimensions(path, picW, picH) || picW == 0 || picH == 0) {
        picW = m_viewerImageW;
        picH = m_viewerImageH;
    }
    if (picW < 2 || picH < 2) {
        m_statusToast = pl ? L"Obraz jeszcze się wczytuje" : L"The picture is still loading";
        m_statusToastExpireTick = GetTickCount64() + 2500;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    // The whole picture has to be in reach: no comparison, no slide show, fitted to the window
    m_viewerCompareMode = false;
    m_viewerSlideshow = false;
    ResetViewerZoom();
    m_viewerCropMode = true;
    m_viewerCropPath = path;
    m_viewerCropDrag = kCropGripNone;
    // It starts as the middle of the picture, a tenth off every side: every corner and edge can be taken at once
    const float w = static_cast<float>(picW);
    const float h = static_cast<float>(picH);
    m_viewerCropRect = D2D1::RectF(std::round(w * 0.10f), std::round(h * 0.10f), std::round(w * 0.90f), std::round(h * 0.90f));
    m_statusToast = pl ? L"Przycinanie: przeciągnij rogi lub krawędzie ramki, środek ją przesuwa. Enter zapisuje, Esc anuluje."
                       : L"Crop: drag the corners or edges of the frame, its middle moves it. Enter saves, Esc cancels.";
    m_statusToastExpireTick = GetTickCount64() + 6000;
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::EndViewerCrop(bool save, bool asCopy) {
    const bool wasCropping = IsViewerCropping();
    m_viewerCropMode = false;
    if (m_viewerCropDrag != kCropGripNone) {
        m_viewerCropDrag = kCropGripNone;
        ReleaseCapture();
    }
    if (save && wasCropping && m_viewerImageW > 0 && m_viewerImageH > 0) {
        const bool pl = (m_lang == Lang::PL);
        const CropRectF rect{ m_viewerCropRect.left, m_viewerCropRect.top, m_viewerCropRect.right, m_viewerCropRect.bottom };
        ImageTransformParams params;
        params.kind = ImageTransformKind::Crop;
        RoundCropRect(rect, m_viewerImageW, m_viewerImageH, params.cropX, params.cropY, params.cropW, params.cropH);
        if (params.cropW == m_viewerImageW && params.cropH == m_viewerImageH) {
            m_statusToast = pl ? L"Ramka obejmuje cały obraz: nie ma czego przycinać" : L"The frame holds the whole picture: nothing to crop";
            m_statusToastExpireTick = GetTickCount64() + 3500;
        } else {
            params.overwriteOriginal = !asCopy;
            // The file itself is replaced only by the same format: a WebP or a RAW photo is not quietly swapped for
            // a PNG or a JPEG (the copy may be one)
            params.sameFormatOnly = !asCopy;
            params.suffix = L"_crop";
            params.page = ShownPicturePage(m_viewerCropPath);
            m_imageCache.QueueTransformImages({ m_viewerCropPath }, params);
        }
    }
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// What a press at (x, y) would take hold of: a corner or an edge of the crop frame, its inside, or - anywhere
// else - the start of a new frame. kCropGripNone while no picture is drawn.
int ExplorerApp::ViewerCropGripAt(float x, float y) const {
    const float drawnW = m_viewerImageRect.right - m_viewerImageRect.left;
    if (m_viewerImageW == 0 || m_viewerImageH == 0 || drawnW <= 1.0f) return kCropGripNone;
    const float scale = drawnW / static_cast<float>(m_viewerImageW);       // window DIPs per picture pixel
    const CropRectF drawn{ m_viewerImageRect.left + m_viewerCropRect.left * scale, m_viewerImageRect.top + m_viewerCropRect.top * scale,
                           m_viewerImageRect.left + m_viewerCropRect.right * scale, m_viewerImageRect.top + m_viewerCropRect.bottom * scale };
    return HitCropGrip(x, y, drawn, 9.0f);
}

// A press on the picture while the crop rectangle is on: a corner or an edge of it is taken, its inside moves it,
// and a press outside starts a new rectangle there
bool ExplorerApp::OnViewerCropMouseDown(float x, float y) {
    const float drawnW = m_viewerImageRect.right - m_viewerImageRect.left;
    if (!IsViewerCropping() || m_viewerImageW == 0 || m_viewerImageH == 0 || drawnW <= 1.0f) return false;
    const float scale = drawnW / static_cast<float>(m_viewerImageW);       // window DIPs per picture pixel
    m_viewerCropDrag = ViewerCropGripAt(x, y);
    m_viewerCropDragStart = D2D1::Point2F(std::clamp((x - m_viewerImageRect.left) / scale, 0.0f, static_cast<float>(m_viewerImageW)),
                                          std::clamp((y - m_viewerImageRect.top) / scale, 0.0f, static_cast<float>(m_viewerImageH)));
    m_viewerCropPressAt = D2D1::Point2F(x, y);
    m_viewerCropDragMoved = false;
    m_viewerCropDragRect = m_viewerCropRect;
    SetCapture(m_hwnd);
    return true;
}

void ExplorerApp::OnViewerCropMouseMove(float x, float y) {
    const float drawnW = m_viewerImageRect.right - m_viewerImageRect.left;
    if (m_viewerCropDrag == kCropGripNone || m_viewerImageW == 0 || m_viewerImageH == 0 || drawnW <= 1.0f) return;
    // A press that has not moved yet changes nothing (a click outside the frame is not a new frame)
    if (!m_viewerCropDragMoved && std::fabs(x - m_viewerCropPressAt.x) < 3.0f && std::fabs(y - m_viewerCropPressAt.y) < 3.0f) return;
    m_viewerCropDragMoved = true;
    const float scale = drawnW / static_cast<float>(m_viewerImageW);
    const CropRectF start{ m_viewerCropDragRect.left, m_viewerCropDragRect.top, m_viewerCropDragRect.right, m_viewerCropDragRect.bottom };
    // The frame never gets smaller than what can still be taken hold of on screen (about 24 DIPs), or 8 pixels
    const float least = std::max(8.0f, 24.0f / scale);
    const CropRectF r = DragCropRect(m_viewerCropDrag, start, m_viewerCropDragStart.x, m_viewerCropDragStart.y,
                                     (x - m_viewerImageRect.left) / scale, (y - m_viewerImageRect.top) / scale,
                                     static_cast<float>(m_viewerImageW), static_cast<float>(m_viewerImageH), least);
    m_viewerCropRect = D2D1::RectF(r.left, r.top, r.right, r.bottom);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::TriggerFolderSizeCalculation() {
    // The listing first, the navigation tree after it: a forced rescan of the listing ends the scans of the
    // folders it lists and of everything inside them, and a tree folder that is one of those is asked for
    // again right away. (The tree used to be asked first, and the forced rescan then emptied the whole queue:
    // from the second click on, the tree's sizes were never worked out.)
    if (!m_currentPath.empty() && m_currentPath != L"THIS_PC") {
        bool anyAlreadyCached = m_fileEngine.HasAnyCachedFolderSizes(m_allItems);
        m_fileEngine.RequestFolderSizes(m_allItems, anyAlreadyCached);
    }
    m_fileEngine.RequestTreeFolderSizes(m_treeNodes, false);
    SyncFolderSizesFromCache();
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// After FileEngine forgot some known folder sizes (EndDelete, UndoLastDelete): the navigation tree asks for its
// folders again, the listing for those that showed a size (the treemap and sunburst views ask for all of them,
// as when they open). The scans go to the head of the queue; a size still known is not scanned again.
void ExplorerApp::AskAgainForForgottenSizes() {
    if (!m_currentPath.empty() && m_currentPath != L"THIS_PC") {
        const bool chart = (m_viewMode == ViewMode::Proportions || m_viewMode == ViewMode::PieChart);
        std::vector<FileEntry> again;
        for (const FileEntry& e : m_items) {
            if (e.isDirectory && (chart || !e.sizeStr.empty())) again.push_back(e);
        }
        if (!again.empty()) m_fileEngine.RequestFolderSizes(again, false);
    }
    m_fileEngine.RequestTreeFolderSizes(m_treeNodes, false);
}

void ExplorerApp::SyncFolderSizesFromCache() {
    m_fileEngine.TakeFolderSizesChanged();      // what is read below is all there is (a size stored later sets it again)
    m_fileEngine.SyncTreeNodeSizes(m_treeNodes);
    if (m_currentPath == L"THIS_PC") {
#ifndef _WIN32
        // A network share's size (or "offline") arrives from its probe thread after the list was made
        m_fileEngine.SyncProbedMountSizes(m_allItems);
        m_fileEngine.SyncProbedMountSizes(m_items);
#endif
        return;
    }

    // Single-lock batch sync for m_allItems and m_items!
    m_fileEngine.SyncDirectorySizes(m_allItems);
    m_fileEngine.SyncDirectorySizes(m_items);

    if (m_sortCol == SortColumn::Size) {
        FileEngine::SortEntries(m_items, m_sortCol, m_sortAsc);
    }
}

void ExplorerApp::EnsureWorkAnimTimerState() {
    bool folderScanning = m_fileEngine.IsAnyFolderSizeCalculating();
    if (m_wasFolderScanning && !folderScanning) {
        m_folderScanFinishedTick = GetTickCount64();
    }
    m_wasFolderScanning = folderScanning;

    bool searchRunning = m_fileEngine.IsSearchRunning();
    bool recentlyFinishedScan = (m_folderScanFinishedTick > 0 && (GetTickCount64() - m_folderScanFinishedTick) < 3000);
    bool hwLiveActive = (m_viewMode == ViewMode::Hardware && !IsProgramsView() && !IsMonitoringView() && !IsLanView() && !IsLogView() && !IsBackupsView() && !IsTransfersView() &&
                         !IsClipboardView() &&
                         (m_hwLiveRefresh || m_hwInspector.IsAsyncBusy() || m_hwInspector.HasStagedData()));
    bool programsPolling = IsProgramsView() && m_progRefreshAtTick != 0;
    bool lanBusy = IsLanView() && (m_lan.IsScanning() || m_lan.IsSsdpRunning() || m_lan.IsPortScanning() || m_lan.IsPingAutoRefreshEnabled());
    bool backupsBusy = m_backups.IsBusy();
    bool xferBusy = m_transfers.HasRunningJobs();
    bool gitBusy = GitDockVisible() && (m_git.IsBusy() || m_gitReloadFolderWhenIdle);

    // A running delete is a transfer-queue job and is covered by xferBusy above
    bool deletePending = m_renamePending.load() > 0 || m_mergePending.load() > 0 || m_extractPending.load() > 0 ||
                         m_imageCache.IsAnyImageTransforming();
    bool toastActive = !m_statusToast.empty() && GetTickCount64() < m_statusToastExpireTick;
    bool contentAnim = PreviewPaneVisible() && m_contentPane.NeedsAnimationTick();
    bool previewLoading = PreviewPaneVisible() && m_contentPane.IsPreviewLoading();

    // Every tick repaints the whole window. Progress bars, live graphs and the 3D view move smoothly at about
    // 30 ticks a second; folder sizes, the status toast and the "..." of a pending job only change numbers or
    // text, and 10 ticks a second show them just as well at a third of the work.
    const bool smoothMotion = searchRunning || hwLiveActive || programsPolling || lanBusy || backupsBusy || xferBusy || gitBusy || contentAnim;
    const bool textOnly = folderScanning || recentlyFinishedScan || deletePending || toastActive || previewLoading;
    // SetTimer restarts the countdown, and this runs on every folder-size update: a fast stream of updates
    // would keep the timer from ever firing. So it is set only when the interval changes.
    const UINT wanted = smoothMotion ? 35 : (textOnly ? 100 : 0);
    if (wanted != m_workAnimIntervalMs) {
        if (wanted != 0) SetTimer(m_hwnd, ID_TIMER_WORK_ANIM, wanted, nullptr);
        else KillTimer(m_hwnd, ID_TIMER_WORK_ANIM);
        m_workAnimIntervalMs = wanted;
    }
}

void ExplorerApp::ScheduleProgramsRefresh(int attempts) {
    // Installers / uninstallers run asynchronously: re-read the registry every few seconds for a while
    m_progRefreshesLeft = attempts;
    m_progRefreshAtTick = GetTickCount64() + 3000;
    EnsureWorkAnimTimerState();
}

static bool ParseDateStringToFileTime(const std::wstring& str, bool endOfDay, FILETIME& outFt) {
    if (str.empty()) return false;
    int y = 0, m = 0, d = 0;
    // Try YYYY-MM-DD or YYYY.MM.DD or YYYY/MM/DD
    if (swscanf_s(str.c_str(), L"%d-%d-%d", &y, &m, &d) == 3 ||
        swscanf_s(str.c_str(), L"%d.%d.%d", &y, &m, &d) == 3 ||
        swscanf_s(str.c_str(), L"%d/%d/%d", &y, &m, &d) == 3) {
        if (y < 100 && d > 1900) {
            std::swap(y, d); // DD.MM.YYYY
        }
        SYSTEMTIME st = {};
        st.wYear = static_cast<WORD>(std::clamp(y, 1970, 2100));
        st.wMonth = static_cast<WORD>(std::clamp(m, 1, 12));
        st.wDay = static_cast<WORD>(std::clamp(d, 1, 31));
        if (endOfDay) {
            st.wHour = 23; st.wMinute = 59; st.wSecond = 59; st.wMilliseconds = 999;
        }
        FILETIME localFt = {};
        if (SystemTimeToFileTime(&st, &localFt)) {
            LocalFileTimeToFileTime(&localFt, &outFt);
            return true;
        }
    }
    return false;
}

void ExplorerApp::RebuildParsedSearchOptions() {
    m_searchOpts.query = m_filterText;

    m_searchOpts.hasDateFrom = ParseDateStringToFileTime(m_searchOpts.dateFromStr, false, m_searchOpts.dateFromFt);
    m_searchOpts.hasDateTo   = ParseDateStringToFileTime(m_searchOpts.dateToStr, true, m_searchOpts.dateToFt);

    uint64_t mult = 1ULL;
    if (m_searchOpts.sizeUnit == SearchSizeUnit::KB) mult = 1024ULL;
    else if (m_searchOpts.sizeUnit == SearchSizeUnit::MB) mult = 1024ULL * 1024ULL;
    else if (m_searchOpts.sizeUnit == SearchSizeUnit::GB) mult = 1024ULL * 1024ULL * 1024ULL;

    double minVal = 0.0;
    if (!m_searchOpts.sizeMinStr.empty()) {
        minVal = _wtof(m_searchOpts.sizeMinStr.c_str());
    }
    m_searchOpts.sizeMinBytes = static_cast<uint64_t>(std::max(0.0, minVal) * static_cast<double>(mult));

    if (m_searchOpts.sizeMaxStr.empty() || m_searchOpts.sizeMaxStr == L"\x221E") {
        m_searchOpts.sizeMaxBytes = UINT64_MAX;
    } else {
        double maxVal = _wtof(m_searchOpts.sizeMaxStr.c_str());
        m_searchOpts.sizeMaxBytes = static_cast<uint64_t>(std::max(0.0, maxVal) * static_cast<double>(mult));
    }
}

void ExplorerApp::TriggerAsyncSearch() {
    if (m_currentPath.empty() || IsVirtualFolder(m_currentPath)) {
        ApplyFilterAndSort();
        return;
    }

    RebuildParsedSearchOptions();

    if (m_filterText.empty() && !m_searchOpts.HasAnyActiveFilter()) {
        ClearSearchAndRestoreFolder();
        return;
    }

    // A regex that does not compile (often half typed: "foo(") starts no search; the results so far stay
    std::wstring regexError;
    if (m_searchOpts.useRegex && !m_filterText.empty() &&
        !FileEngine::IsValidSearchRegex(m_filterText, m_searchOpts.caseSensitive, &regexError)) {
        m_statusToast = (m_lang == Lang::PL ? L"\x26A0 Błędne wyrażenie regularne: " : L"\x26A0 Invalid regular expression: ") + regexError;
        m_statusToastExpireTick = GetTickCount64() + 4000;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    m_isSearchActive = true;
    m_scrollY = 0.0f;
    m_fileEngine.StartAsyncSearch(m_currentPath, m_searchOpts, m_showHidden, m_showExtensions, m_lang);
    m_fileEngine.SyncSearchResults(m_items, m_searchProgress);
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ClearSearchAndRestoreFolder() {
    m_fileEngine.CancelAsyncSearch();
    m_isSearchActive = false;
    m_searchProgress = {};
    m_filterText.clear();
    if (m_searchEdit) {
        SetSearchEditText(L"");
        // Emptied by typing (the last character deleted): the box stays open for the next query, otherwise the next
        // key press would go to the file list. Cleared in any other way (the X button, a filter reset): it closes.
        if (GetFocus() != m_searchEdit) ShowWindow(m_searchEdit, SW_HIDE);
    }
    ApplyFilterAndSort();
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::SetSearchEditText(const wchar_t* text) {
    if (!m_searchEdit) return;
    const bool wasSetting = m_settingSearchEditText;
    m_settingSearchEditText = true;
    SetWindowTextW(m_searchEdit, text ? text : L"");
    m_settingSearchEditText = wasSetting;
}

// ---- The LAN tab's scan --------------------------------------------------------------------------------------

// Scans the network of the chosen adapter and asks it for SSDP devices. Never from opening the tab: a scan pings
// every address of the network (a whole-system freeze was once reported right after opening the tab). The start
// goes to the log, and on the disk, before the first packet.
void ExplorerApp::StartLanScan() {
    if (m_lanAdapters.empty()) return;
    m_lanAdapterIdx = std::clamp(m_lanAdapterIdx, 0, static_cast<int>(m_lanAdapters.size()) - 1);
    const LanAdapterInfo& a = m_lanAdapters[static_cast<size_t>(m_lanAdapterIdx)];
    AppLog::Info(L"LAN", L"Network scan started on " + a.name + L" (" + a.ip + L"/" + std::to_wstring(a.prefix) + L")");
    AppLog::Flush();
    m_lan.StartScan(a);
    m_lan.StartSsdp();   // after StartScan so it binds to the same adapter
    m_lanScanStarted = true;
}

// ---- UI scale ------------------------------------------------------------------------------------------------

UINT ExplorerApp::EffectiveDpi() const {
    const long scaled = std::lround(static_cast<double>(m_systemDpi) * static_cast<double>(m_uiScalePct) / 100.0);
    return static_cast<UINT>(std::clamp<long>(scaled, 48, 960));
}

void ExplorerApp::SetUiScale(int pct) {
    // On Linux too since 2026-11-20 (a forum user's 27-inch screen): the HAL's software renderer scales by the
    // render target's DPI, and its edit boxes take the height of the font they are given
    pct = std::clamp(pct, 75, 250);
    if (pct == m_uiScalePct) return;
    m_uiScalePct = pct;
    ApplyDpi(EffectiveDpi());
    ClampScrollOffset();
    SaveUiSettings();
    m_statusToast = (m_lang == Lang::PL ? L"Skala interfejsu: " : L"UI scale: ") + std::to_wstring(pct) +
                    (m_lang == Lang::PL ? L"%   (Ctrl i +, Ctrl i -, Ctrl i 0 = 100%)" : L"%   (Ctrl and +, Ctrl and -, Ctrl and 0 = 100%)");
    m_statusToastExpireTick = GetTickCount64() + 3500;
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::ShowUiScaleMenu() {
    static const int kChoices[] = { 90, 100, 110, 125, 150, 175, 200 };
    HMENU hMenu = CreatePopupMenu();
    for (size_t i = 0; i < std::size(kChoices); ++i) {
        const std::wstring label = std::to_wstring(kChoices[i]) + L"%";
        AppendMenuW(hMenu, MF_STRING | (kChoices[i] == m_uiScalePct ? MF_CHECKED : MF_UNCHECKED),
                    CMD_BASE_UI_SCALE + static_cast<UINT>(i), label.c_str());
    }
    POINT pt = {};
    GetCursorPos(&pt);
    for (const auto& hit : m_ribbonHits) {
        if (hit.id == CMD_UI_SCALE_MENU) {
            pt = ClientDipToScreen(hit.rect.left, hit.rect.bottom);
            break;
        }
    }
    const int sel = static_cast<int>(TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr));
    DestroyMenu(hMenu);
    if (sel >= CMD_BASE_UI_SCALE && sel < CMD_BASE_UI_SCALE + static_cast<int>(std::size(kChoices))) {
        SetUiScale(kChoices[sel - CMD_BASE_UI_SCALE]);
    }
}

// ---- Sections of the navigation pane -------------------------------------------------------------------------

// Which parts of the tree on the left are shown: a menu of check marks. The drives are always there.
void ExplorerApp::ShowNavSectionsMenu() {
    const bool pl = (m_lang == Lang::PL);
    const Strings& s = GetStrings(m_lang);
    struct Entry { unsigned bit; std::wstring label; };
    const Entry entries[] = {
        { FileEngine::kNavQuickAccess,  s.navQuickAccess },
        { FileEngine::kNavCloudFolders, pl ? L"Dropbox i OneDrive" : L"Dropbox and OneDrive" },
        { FileEngine::kNavRecycleBin,   s.navRecycleBin },
        { FileEngine::kNavFtpServers,   pl ? L"Serwery FTP" : L"FTP servers" },
    };
    HMENU hMenu = CreatePopupMenu();
    for (size_t i = 0; i < std::size(entries); ++i) {
        AppendMenuW(hMenu, MF_STRING | ((m_navSections & entries[i].bit) ? MF_CHECKED : MF_UNCHECKED),
                    CMD_BASE_NAV_SECTION + static_cast<UINT>(i), entries[i].label.c_str());
    }
    POINT pt = {};
    GetCursorPos(&pt);
    for (const auto& hit : m_ribbonHits) {
        if (hit.id == CMD_NAV_SECTIONS_MENU) {
            pt = ClientDipToScreen(hit.rect.left, hit.rect.bottom);
            break;
        }
    }
    const int sel = static_cast<int>(TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr));
    DestroyMenu(hMenu);
    if (sel < CMD_BASE_NAV_SECTION || sel >= CMD_BASE_NAV_SECTION + static_cast<int>(std::size(entries))) return;
    const Entry& e = entries[sel - CMD_BASE_NAV_SECTION];
    m_navSections ^= e.bit;
    const bool shown = (m_navSections & e.bit) != 0;
    RebuildTreeNodes();
    m_treeScrollY = 0.0f;
    m_statusToast = e.label + (shown ? (pl ? L": widać w panelu nawigacji" : L": shown in the navigation pane")
                                     : (pl ? L": ukryto w panelu nawigacji (karta Ustawienia, \"Sekcje panelu nawigacji\")"
                                           : L": hidden from the navigation pane (Settings tab, \"Navigation pane sections\")"));
    m_statusToastExpireTick = GetTickCount64() + 4000;
    SaveUiSettings();
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---- The context menu's "Open with" submenu ---------------------------------------------------------------------

#ifdef _WIN32
// Puts the programs for the clicked file's type in front of "Choose another app", once per menu. False for any
// other menu. (Windows only: the Linux menu gets its list when it is made.)
bool ExplorerApp::FillOpenWithPopup(HMENU popup) {
    if (!popup || popup != m_openWithPopup || m_openWithFilled) return false;
    m_openWithFilled = true;
    HCURSOR before = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    m_openWithMenuApps = m_shellEmulator.OpenWithAppsFor(m_openWithExt, m_openWithIsImage);
    SetCursor(before);
    ShellMenuEmulator::AddOpenWithItems(popup, m_openWithMenuApps, CMD_BASE_OPENWITH);
    return true;
}
#endif
// Each program of the list takes one command ID of the range CommandIds.h keeps for them
static_assert(CMD_BASE_OPENWITH + static_cast<int>(ShellMenuEmulator::kMaxOpenWithApps) <= CMD_BASE_SENDTO,
              "the \"Open with\" programs need one command ID each, below CMD_BASE_SENDTO");

// ---- The "Schowek" (Clipboard) tab ----------------------------------------------------------------------------

// Something was put on the clipboard (by another program or by this one): kept in the history
void ExplorerApp::OnClipboardChanged() {
    if (!m_clipHistoryEnabled) return;
    ClipboardEntry e;
    bool isPrivate = false;
    if (!ClipboardIo::Capture(m_hwnd, e, &isPrivate)) return;
    const uint64_t id = m_clipHistory.Add(std::move(e));
    if (id == 0) return;
    // The newest copy becomes the selected entry, the one the ribbon's buttons act on (it stayed on the first entry
    // that ever came, so "Kopiuj ponownie" put an old entry back)
    m_clipSelectedId = id;
    // Previews of pictures that dropped out of the history are released (the others are made again when drawn)
    for (auto it = m_clipThumbs.begin(); it != m_clipThumbs.end();) {
        if (!m_clipHistory.Find(it->first)) {
            if (it->second) it->second->Release();
            it = m_clipThumbs.erase(it);
        } else {
            ++it;
        }
    }
    if (IsClipboardView()) InvalidateRect(m_hwnd, nullptr, FALSE);
}

// The entry a card button names ("clip:<id>"), else the selected one, else the newest
uint64_t ExplorerApp::ClipEntryForCommand() const {
    if (m_hwActionArg.rfind(L"clip:", 0) == 0) {
        const uint64_t id = std::wcstoull(m_hwActionArg.c_str() + 5, nullptr, 10);
        if (m_clipHistory.Find(id)) return id;
    }
    if (m_clipHistory.Find(m_clipSelectedId)) return m_clipSelectedId;
    return m_clipHistory.Entries().empty() ? 0 : m_clipHistory.Entries().front().id;
}

ID2D1Bitmap* ExplorerApp::ClipThumbBitmap(const ClipboardEntry& e) {
    if (e.kind != ClipboardEntry::Kind::Image || e.thumb.empty() || !m_rt) return nullptr;
    if (auto it = m_clipThumbs.find(e.id); it != m_clipThumbs.end()) return it->second;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ID2D1Bitmap* bmp = nullptr;
    if (FAILED(m_rt->CreateBitmap(D2D1::SizeU(e.thumbW, e.thumbH), e.thumb.data(), e.thumbW * 4, &props, &bmp))) bmp = nullptr;
    m_clipThumbs[e.id] = bmp;
    return bmp;
}

void ExplorerApp::ReleaseClipThumbs() {
    for (auto& [id, bmp] : m_clipThumbs) {
        if (bmp) bmp->Release();
    }
    m_clipThumbs.clear();
}

// ---- The "Ustawienia" (Settings) tab -------------------------------------------------------------------------

void ExplorerApp::SetLanguage(Lang lang) {
    if (lang == m_lang) return;
    m_lang = lang;
    SaveUiSettings();
    // Names that come with the language: the tree's sections, the type and date columns of both panes
    RebuildTreeNodes();
    RefreshCurrentFolder();
    if (m_splitView && !m_otherPane.currentPath.empty()) {
        int prevActive = m_activePane;
        SwapWithOtherPane();
        m_activePane = 1 - prevActive;
        RefreshCurrentFolder();
        SwapWithOtherPane();
        m_activePane = prevActive;
    }
}

// Which tabs the strip shows: a menu of check marks, for those who find the program does too many things at once.
// File, Home and Settings are always there. A hidden tab comes back by itself while it is in use (RibbonTabShown).
void ExplorerApp::ShowRibbonTabsMenu() {
    const bool pl = (m_lang == Lang::PL);
    const Strings& s = GetStrings(m_lang);
    struct Entry { RibbonTab tab; std::wstring label; bool tool; };
    const Entry entries[] = {
        { RibbonTab::Share,      s.tabShare,                           false },
        { RibbonTab::View,       s.tabView,                            false },
        { RibbonTab::Search,     s.tabSearch,                          false },
        { RibbonTab::Clipboard,  pl ? L"Schowek" : L"Clipboard",       true },
        { RibbonTab::Transfers,  pl ? L"Transfery" : L"Transfers",     true },
        { RibbonTab::Hardware,   s.tabHardware,                        true },
        { RibbonTab::Programs,   pl ? L"Programy" : L"Programs",       true },
        { RibbonTab::Monitoring, L"Monitoring",                        true },
        { RibbonTab::Lan,        L"LAN",                               true },
        { RibbonTab::Backups,    pl ? L"Kopie zapasowe" : L"Backups",  true },
        { RibbonTab::Log,        L"Log",                               true },
    };
    const UINT kOnlyFileTabs = CMD_BASE_RIBBON_TAB + 30;
    const UINT kAllTabs = CMD_BASE_RIBBON_TAB + 31;
    unsigned toolTabs = 0;
    HMENU hMenu = CreatePopupMenu();
    for (const Entry& e : entries) {
        const unsigned bit = 1u << static_cast<int>(e.tab);
        if (e.tool) toolTabs |= bit;
        AppendMenuW(hMenu, MF_STRING | ((m_hiddenRibbonTabs & bit) ? MF_UNCHECKED : MF_CHECKED),
                    CMD_BASE_RIBBON_TAB + static_cast<UINT>(e.tab), e.label.c_str());
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, kOnlyFileTabs, pl ? L"Tylko karty plików (ukryj karty narzędzi)" : L"File tabs only (hide the tool tabs)");
    AppendMenuW(hMenu, MF_STRING, kAllTabs, pl ? L"Pokaż wszystkie karty" : L"Show all tabs");
    POINT pt = {};
    GetCursorPos(&pt);
    for (const auto& hit : m_ribbonHits) {
        if (hit.id == CMD_RIBBON_TABS_MENU) {
            pt = ClientDipToScreen(hit.rect.left, hit.rect.bottom);
            break;
        }
    }
    const UINT sel = static_cast<UINT>(TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr));
    DestroyMenu(hMenu);
    if (sel == kOnlyFileTabs) {
        m_hiddenRibbonTabs = toolTabs;
        m_statusToast = pl ? L"Karty narzędzi ukryto (wracają tutaj: karta Ustawienia, \"Karty wstążki\")"
                           : L"The tool tabs are hidden (they come back here: Settings tab, \"Ribbon tabs\")";
    } else if (sel == kAllTabs) {
        m_hiddenRibbonTabs = 0;
        m_statusToast = pl ? L"Widać wszystkie karty wstążki" : L"All ribbon tabs are shown";
    } else {
        const Entry* chosen = nullptr;
        for (const Entry& e : entries) {
            if (sel == CMD_BASE_RIBBON_TAB + static_cast<UINT>(e.tab)) chosen = &e;
        }
        if (!chosen) return;
        m_hiddenRibbonTabs ^= 1u << static_cast<int>(chosen->tab);
        const bool shown = (m_hiddenRibbonTabs & (1u << static_cast<int>(chosen->tab))) == 0;
        m_statusToast = chosen->label + (shown ? (pl ? L": karta jest znowu na wstążce" : L": the tab is on the ribbon again")
                                               : (pl ? L": kartę ukryto (karta Ustawienia, \"Karty wstążki\")"
                                                     : L": the tab is hidden (Settings tab, \"Ribbon tabs\")"));
    }
    m_statusToastExpireTick = GetTickCount64() + 4000;
    SaveUiSettings();
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---- Player volume and seeking -------------------------------------------------------------------------------

void ExplorerApp::SetMediaVolumeFromX(float x) {
    const float w = m_mediaVolumeBarRect.right - m_mediaVolumeBarRect.left;
    if (w <= 1.0f) return;
    m_mediaPlayer.SetVolume(std::clamp((x - m_mediaVolumeBarRect.left) / w, 0.0f, 1.0f));
    m_mediaPlayer.SetMuted(false);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::NudgeMediaVolume(int steps) {
    if (steps == 0) return;
    if (m_mediaPlayer.IsMuted() && steps > 0) {
        m_mediaPlayer.SetMuted(false);      // the first step up of a muted player only brings the sound back
    } else {
        m_mediaPlayer.SetVolume((std::round(m_mediaPlayer.GetVolume() * 20.0) + steps) / 20.0);
    }
    m_statusToast = (m_lang == Lang::PL ? L"Głośność: " : L"Volume: ") +
                    std::to_wstring(static_cast<int>(std::lround(m_mediaPlayer.GetVolume() * 100.0))) + L"%";
    m_statusToastExpireTick = GetTickCount64() + 1800;
    SaveUiSettings();
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::SeekMediaBy(double seconds) {
    if (!m_mediaPlayer.HasMedia()) return;
    const double dur = m_mediaPlayer.GetDurationSec();
    if (dur <= 0.0) return;
    // Several notches in a row add up: until the player has reached the last place asked for, the next step
    // starts from that place and not from where the picture still is
    const ULONGLONG now = GetTickCount64();
    double base = m_mediaPlayer.GetCurrentTimeSec();
    if (m_mediaSeekTargetSec >= 0.0 && now - m_mediaSeekTick < 900 && m_mediaSeekPath == m_mediaPlayer.GetCurrentPath()) {
        base = m_mediaSeekTargetSec;
    }
    const double target = std::clamp(base + seconds, 0.0, dur);
    m_mediaSeekTargetSec = target;
    m_mediaSeekTick = now;
    m_mediaSeekPath = m_mediaPlayer.GetCurrentPath();
    m_mediaPlayer.SeekToSeconds(target);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---- Drives plugged in or removed ----------------------------------------------------------------------------

// What the drive list was made from: the set of drive letters on Windows, the mount table on Linux
std::wstring ExplorerApp::DriveListSignature() const {
#ifdef _WIN32
    return std::to_wstring(GetLogicalDrives());
#else
    std::ifstream mounts("/proc/self/mounts");
    const std::string text((std::istreambuf_iterator<char>(mounts)), std::istreambuf_iterator<char>());
    // ... and the sticks and cards that are plugged in without being mounted: they are in the list too, and
    // plugging one in does not change the mount table
    return std::to_wstring(text.size()) + L":" + std::to_wstring(std::hash<std::string>{}(text)) + L":" +
           FileEngine::UnmountedVolumesSignature();
#endif
}

// ---- Mounting a volume from the drive list (Linux) -----------------------------------------------------------

void ExplorerApp::BeginMountVolume(const std::wstring& devNode) {
    if (devNode.empty() || !m_hwnd) return;
    if (m_mountingDevice == devNode) return;            // already on its way
    m_mountingDevice = devNode;
    m_statusToast = (m_lang == Lang::PL ? L"\x23F3 Montowanie " : L"\x23F3 Mounting ") + devNode + L"...";
    m_statusToastExpireTick = GetTickCount64() + 60000;
    AppLog::Info(L"Mount", L"Mounting " + devNode);
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);

    // The tool may take seconds (a disk that spins up, a slow card): the window stays usable meanwhile
    const HWND hwnd = m_hwnd;
    std::thread([hwnd, devNode]() {
        auto* result = new VolumeMountResult();
        result->devNode = devNode;
        result->ok = FileEngine::MountVolume(devNode, result->mountPoint, result->error);
        if (!PostMessageW(hwnd, WM_APP_VOLUME_MOUNTED, 0, reinterpret_cast<LPARAM>(result))) delete result;
    }).detach();
}

void ExplorerApp::OnVolumeMounted(const VolumeMountResult& result) {
    const bool pl = (m_lang == Lang::PL);
    m_mountingDevice.clear();
    if (result.ok && !result.mountPoint.empty()) {
        m_statusToast = (pl ? L"\x2713 Zamontowano " : L"\x2713 Mounted ") + result.devNode + L": " + result.mountPoint;
        m_statusToastExpireTick = GetTickCount64() + 4000;
        AppLog::Ok(L"Mount", result.devNode + L" mounted at " + result.mountPoint);
        OnDrivesChanged();                              // it is a drive of the list now
        NavigateTo(result.mountPoint, true);
    } else {
        std::wstring why = result.error;
        if (why == L"NO_TOOL") {
            why = pl ? L"nie ma programu udisksctl (pakiet udisks2) ani gio - zamontuj nośnik w systemie, pojawi się na liście"
                     : L"neither udisksctl (the udisks2 package) nor gio is installed - mount the volume in the system and it will show up in the list";
        }
        if (why.size() > 220) why.resize(220);
        m_statusToast = (pl ? L"\x26A0 Nie udało się zamontować " : L"\x26A0 Could not mount ") + result.devNode + (why.empty() ? L"" : L": " + why);
        m_statusToastExpireTick = GetTickCount64() + 9000;
        AppLog::Warn(L"Mount", result.devNode + L": " + (result.error.empty() ? L"not mounted" : result.error));
    }
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void ExplorerApp::OnDrivesChanged() {
    const std::wstring signature = DriveListSignature();
#ifndef _WIN32
    if (signature == m_driveListSignature) return;      // the periodic look found the mount table as it was
#endif
    m_driveListSignature = signature;
    AppLog::Info(L"App", L"Drives changed: updating the drive list");

    // The drives under "Ten komputer" are replaced one by one, so that folders the user has opened in the tree
    // (on drives that are still there) stay open. A collapsed "Ten komputer" lists its drives when it is opened.
    const std::vector<TreeNode> fresh = m_fileEngine.BuildNavigationTree(m_lang, m_pinnedFolders, m_navSections);
    int header = -1;
    for (int i = 0; i < static_cast<int>(m_treeNodes.size()); ++i) {
        if (m_treeNodes[i].normKey == L"__HEADER_PC__") { header = i; break; }
    }
    if (header >= 0 && m_treeNodes[header].isExpanded) {
        size_t end = static_cast<size_t>(header) + 1;
        while (end < m_treeNodes.size() && m_treeNodes[end].indent != 0) ++end;

        // The header's nodes as they are now: each drive with what is open below it, and the rest (FTP sites)
        std::vector<std::vector<TreeNode>> oldDrives;
        std::vector<TreeNode> others;
        for (size_t i = static_cast<size_t>(header) + 1; i < end;) {
            const bool isDriveNode = m_treeNodes[i].isDrive && m_treeNodes[i].indent == 1;
            size_t j = i + 1;
            if (isDriveNode) {
                while (j < end && m_treeNodes[j].indent > 1) ++j;
                oldDrives.emplace_back(m_treeNodes.begin() + static_cast<std::ptrdiff_t>(i), m_treeNodes.begin() + static_cast<std::ptrdiff_t>(j));
            } else {
                others.push_back(m_treeNodes[i]);
            }
            i = isDriveNode ? j : i + 1;
        }

        std::vector<TreeNode> rebuilt;
        for (const TreeNode& drive : fresh) {
            if (!(drive.isDrive && drive.indent == 1)) continue;
            auto old = std::find_if(oldDrives.begin(), oldDrives.end(),
                                    [&](const std::vector<TreeNode>& d) { return d.front().normKey == drive.normKey; });
            TreeNode node = drive;
            if (old != oldDrives.end()) {
                node.isExpanded = old->front().isExpanded;
                rebuilt.push_back(std::move(node));
                rebuilt.insert(rebuilt.end(), old->begin() + 1, old->end());
            } else {
                rebuilt.push_back(std::move(node));
            }
        }
        rebuilt.insert(rebuilt.end(), others.begin(), others.end());

        m_treeNodes.erase(m_treeNodes.begin() + header + 1, m_treeNodes.begin() + static_cast<std::ptrdiff_t>(end));
        m_treeNodes.insert(m_treeNodes.begin() + header + 1, rebuilt.begin(), rebuilt.end());
        m_hoverTreeIndex = -1;
        m_fileEngine.RequestTreeFolderSizes(m_treeNodes, false);
        m_fileEngine.SyncTreeNodeSizes(m_treeNodes);
    }

#ifdef _WIN32
    // The folder on screen was on a drive that is gone: back to the list of drives
    if (m_currentPath.size() >= 2 && m_currentPath[1] == L':') {
        const wchar_t letter = static_cast<wchar_t>(towupper(m_currentPath[0]));
        if (letter >= L'A' && letter <= L'Z' && !(GetLogicalDrives() & (1u << (letter - L'A')))) {
            NavigateTo(L"THIS_PC", true);
        }
    }
#endif
    if (m_currentPath == L"THIS_PC" || (IsSplitViewActive() && m_otherPane.currentPath == L"THIS_PC")) {
        RefreshCurrentFolder();
    }
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---- Win+E ---------------------------------------------------------------------------------------------------

void ExplorerApp::RefreshWinEState(bool repairMovedExe) {
#ifdef _WIN32
    m_winEOverrideSet = false;
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    if (repairMovedExe && !WinEOverride::IsSetFor(WinEOverride::kShellObjectKey, exe)) {
        // Win+E was given to an Explorer2.exe that is no longer where it was (a portable copy that was moved):
        // the shortcut follows the program. A target on a network drive is left alone (asking about it could
        // hold the start-up for a long time), and so is every other program's command.
        const std::wstring target = WinEOverride::ExeOfCommand(WinEOverride::ReadCommand(WinEOverride::kShellObjectKey));
        if (target.size() >= 3 && target[1] == L':' &&
            _wcsicmp(PathUtils::GetFileName(target).c_str(), PathUtils::GetFileName(exe).c_str()) == 0) {
            const std::wstring root = target.substr(0, 3);
            const UINT driveType = GetDriveTypeW(root.c_str());
            const bool gone = (driveType == DRIVE_NO_ROOT_DIR) ||
                              ((driveType == DRIVE_FIXED || driveType == DRIVE_REMOVABLE) &&
                               GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES &&
                               (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND));
            if (gone && WinEOverride::Set(WinEOverride::kShellObjectKey, exe)) {
                AppLog::Info(L"App", L"Win+E pointed at a copy of the program that is gone (" + target + L"): it now starts " + exe);
            }
        }
    }
    m_winEOverrideSet = WinEOverride::IsSetFor(WinEOverride::kShellObjectKey, exe);
#else
    (void)repairMovedExe;
    m_winEOverrideSet = false;
#endif
}

void ExplorerApp::ToggleWinEOverride() {
#ifdef _WIN32
    const bool pl = (m_lang == Lang::PL);
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    if (m_winEOverrideSet) {
        const bool removed = WinEOverride::Remove(WinEOverride::kShellObjectKey);
        m_statusToast = removed
            ? (pl ? L"\x2713 Win+E znów otwiera Eksplorator Windows" : L"\x2713 Win+E opens Windows Explorer again")
            : (pl ? L"\x26A0 Nie udało się usunąć ustawienia Win+E z rejestru" : L"\x26A0 The Win+E setting could not be removed from the registry");
        AppLog::Info(L"App", removed ? L"Win+E given back to Windows Explorer" : L"Win+E override could not be removed");
    } else {
        const bool set = WinEOverride::Set(WinEOverride::kShellObjectKey, exe);
        m_statusToast = set
            ? (pl ? L"\x2713 Win+E otwiera teraz Explorer2 (tylko dla tego użytkownika). Wyłącz tutaj, zanim usuniesz program."
                  : L"\x2713 Win+E now opens Explorer2 (for this user only). Switch it off here before you remove the program.")
            : (pl ? L"\x26A0 Nie udało się zapisać ustawienia Win+E w rejestrze" : L"\x26A0 The Win+E setting could not be written to the registry");
        AppLog::Info(L"App", set ? (L"Win+E now starts " + std::wstring(exe)) : L"Win+E override could not be written");
    }
    m_statusToastExpireTick = GetTickCount64() + 6500;
    RefreshWinEState(false);
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
#endif
}

// ---- "A newer version is available" --------------------------------------------------------------------------

// The version this build compares with the newest release. EXPLORER2_UPDATE_TEST_VERSION=1.0.1 is a developer aid:
// the build then poses as that version, and a build made from source (which normally never asks) asks as well.
std::wstring ExplorerApp::RunningVersionForUpdates() const {
    wchar_t posed[32] = {};
    if (GetEnvironmentVariableW(L"EXPLORER2_UPDATE_TEST_VERSION", posed, static_cast<DWORD>(std::size(posed))) > 0) return posed;
    return E2_VERSION_SEMVER_WSTR;
}

void ExplorerApp::StartUpdateCheckIfDue(bool force) {
    wchar_t posed[32] = {};
    const bool posing = GetEnvironmentVariableW(L"EXPLORER2_UPDATE_TEST_VERSION", posed, static_cast<DWORD>(std::size(posed))) > 0;
    // A build made from source carries the base version of the VERSION file, which every release is "newer" than:
    // only released builds are compared
    const bool comparable = (E2_VERSION_IS_RELEASE != 0) || posing;
    const std::wstring running = RunningVersionForUpdates();
    m_updateAvailable = m_updateCheckEnabled && comparable && UpdateCheck::CompareVersions(m_updateLatestTag, running) > 0;
    InvalidateRect(m_hwnd, nullptr, FALSE);
    if (!m_updateCheckEnabled || !comparable) return;

    // GitHub is asked at most once in 20 hours, whichever window of the program is started
    const long long now = static_cast<long long>(std::time(nullptr));
    if (!force && m_updateLastCheckUnix > 0 && now >= m_updateLastCheckUnix && now - m_updateLastCheckUnix < 20LL * 3600LL) return;

    static std::atomic<bool> s_asking{ false };
    if (s_asking.exchange(true)) return;
    const HWND hwnd = m_hwnd;
    const std::wstring agent = std::wstring(L"Explorer2/") + E2_VERSION_SEMVER_WSTR;
    try {
        std::thread([hwnd, agent]() {
            auto* tag = new std::wstring(UpdateCheck::FetchLatestReleaseTag(agent));
            s_asking.store(false);
            if (!PostMessageW(hwnd, WM_APP_UPDATE_INFO, 0, reinterpret_cast<LPARAM>(tag))) delete tag;   // the window is gone
        }).detach();
    } catch (const std::system_error&) {
        s_asking.store(false);
    }
}

void ExplorerApp::OnUpdateCheckResult(const std::wstring& tag) {
    if (tag.empty()) {
        // Offline, a proxy in the way, GitHub busy: asked again the next time the program starts
        AppLog::Info(L"Update", L"No answer about the newest release");
        return;
    }
    const std::wstring running = RunningVersionForUpdates();
    const bool newer = UpdateCheck::CompareVersions(tag, running) > 0;
    m_updateLatestTag = tag;
    m_updateLastCheckUnix = static_cast<long long>(std::time(nullptr));
    m_updateAvailable = m_updateCheckEnabled && newer;
    AppLog::Info(L"Update", L"Newest release: " + tag + L", this build: " + running);
    if (m_updateAvailable) {
        const bool pl = (m_lang == Lang::PL);
        // Short enough for the floating banner of a narrow window
        m_statusToast = (pl ? L"\x2B06 Nowsza wersja Explorer2: " : L"\x2B06 Newer Explorer2 version: ") + tag +
                        (pl ? L" (masz " : L" (you have ") + running +
                        (pl ? L") - kliknij \"Nowa wersja\" na pasku stanu" : L") - click \"New version\" in the status bar");
        m_statusToastExpireTick = GetTickCount64() + 9000;
    }
    SaveUiSettings();
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------------------------------------------------
// Virtual memory indicator of the status bar (MemoryWatch.h, forum #65)
// ---------------------------------------------------------------------------------------------------------------------
void ExplorerApp::TickMemoryWatch() {
    const MemoryWatch::Usage u = MemoryWatch::Query();
    const int pct = u.Pct();
    m_memUsedBytes = u.usedBytes;
    m_memLimitBytes = u.limitBytes;
    const bool changed = (pct != m_memPct);
    m_memPct = pct;

    MemoryWatch::Warner warner;
    warner.armed = m_memWarnArmed;
    const bool warn = warner.Step(pct);
    m_memWarnArmed = warner.armed;
    if (warn) {
        const bool pl = (m_lang == Lang::PL);
        const auto top = MemoryWatch::GroupPrograms(MemoryWatch::ListProcesses(), GetCurrentProcessId(), 1);
        std::wstring msg = (pl ? L"\x26A0 Kończy się pamięć wirtualna (" : L"\x26A0 Virtual memory is running out (") +
                           std::to_wstring(pct) + L"%)";
        if (!top.empty()) {
            msg += (pl ? L" - najwięcej zajmuje " : L" - most is used by ") + top[0].name + L" (" +
                   FileEngine::FormatSizeDetailed(top[0].bytes) + L")";
        }
        msg += pl ? L". Kliknij wskaźnik pamięci na pasku stanu, aby zamknąć program."
                  : L". Click the memory indicator in the status bar to close a program.";
        m_statusToast = msg;
        m_statusToastExpireTick = GetTickCount64() + 30000;
        AppLog::Warn(L"Memory", L"Virtual memory at " + std::to_wstring(pct) + L"% (" + FileEngine::FormatSizeDetailed(u.usedBytes) +
                                L" of " + FileEngine::FormatSizeDetailed(u.limitBytes) + L")" +
                                (top.empty() ? std::wstring() : L", most used by " + top[0].name + L" (" + FileEngine::FormatSizeDetailed(top[0].bytes) + L")"));
#ifdef _WIN32
        // Usually the browser that fills the memory is in front: the taskbar button says that something is up
        if (GetForegroundWindow() != m_hwnd) {
            FLASHWINFO fi = {};
            fi.cbSize = sizeof(fi);
            fi.hwnd = m_hwnd;
            fi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
            FlashWindowEx(&fi);
        }
#endif
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    } else if (changed) {
        // Only the status bar shows it
        RECT rc = {};
        GetClientRect(m_hwnd, &rc);
        rc.top = std::max(rc.top, rc.bottom - DipToPx(kStatusBarHeight) - 2);
        InvalidateRect(m_hwnd, &rc, FALSE);
    }
}

void ExplorerApp::ShowMemoryMenu() {
    const bool pl = (m_lang == Lang::PL);
    TickMemoryWatch();
    const auto programs = MemoryWatch::GroupPrograms(MemoryWatch::ListProcesses(), GetCurrentProcessId(), 12);

    HMENU hMenu = CreatePopupMenu();
    std::wstring head = (pl ? L"Pamięć wirtualna: " : L"Virtual memory: ");
    if (m_memPct >= 0) {
        head += FileEngine::FormatSizeDetailed(m_memUsedBytes) + (pl ? L" z " : L" of ") + FileEngine::FormatSizeDetailed(m_memLimitBytes) +
                L" (" + std::to_wstring(m_memPct) + L"%)";
    } else {
        head += pl ? L"nie udało się odczytać" : L"could not be read";
    }
#ifndef _WIN32
    head += L"  -  RAM + swap";
#endif
    AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, head.c_str());
    if (!programs.empty()) {
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, pl ? L"Najwięcej zajmują (kliknij, aby zamknąć program):" : L"Using the most (click to close the program):");
        for (size_t i = 0; i < programs.size(); ++i) {
            const auto& p = programs[i];
            std::wstring label = p.name + L"  -  " + FileEngine::FormatSizeDetailed(p.bytes);
            if (p.pids.size() > 1) label += (pl ? L"  (procesy: " : L"  (processes: ") + std::to_wstring(p.pids.size()) + L")";
            const UINT flags = MF_STRING | (MemoryWatch::CanClose(p) ? 0u : static_cast<UINT>(MF_GRAYED));
            AppendMenuW(hMenu, flags, CMD_BASE_MEMORY_PROGRAM + static_cast<UINT>(i), label.c_str());
        }
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, CMD_TAB_MONITORING, pl ? L"Historia w czasie (zakładka Monitoring)" : L"History over time (Monitoring tab)");

    POINT pt = {};
    GetCursorPos(&pt);
    const int sel = static_cast<int>(TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, m_hwnd, nullptr));
    DestroyMenu(hMenu);
    if (sel == CMD_TAB_MONITORING) {
        ExecuteRibbonCommand(CMD_TAB_MONITORING);
        return;
    }
    if (sel < CMD_BASE_MEMORY_PROGRAM || sel >= CMD_BASE_MEMORY_PROGRAM + static_cast<int>(programs.size())) return;
    const auto& p = programs[static_cast<size_t>(sel - CMD_BASE_MEMORY_PROGRAM)];
    const std::wstring q = pl
        ? L"Zamknąć program \"" + p.name + L"\" (" + FileEngine::FormatSizeDetailed(p.bytes) + L")?\n\n"
          L"Niezapisane dane w nim mogą przepaść. Przeglądarka zwykle przywraca karty przy następnym uruchomieniu."
        : L"Close \"" + p.name + L"\" (" + FileEngine::FormatSizeDetailed(p.bytes) + L")?\n\n"
          L"Unsaved data in it may be lost. A web browser usually restores its tabs the next time it starts.";
    if (MessageBoxW(m_hwnd, q.c_str(), pl ? L"Pamięć wirtualna" : L"Virtual memory", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    StartMemoryProgramClose(p.name, p.pids, p.startTicks, false);
}

// The program is asked to close (WM_CLOSE / SIGTERM) on a worker thread, which waits for it; what is still running
// afterwards is offered to be ended by force (WM_APP_MEMORY_CLOSED)
void ExplorerApp::StartMemoryProgramClose(const std::wstring& name, const std::vector<uint32_t>& pids,
                                          const std::vector<uint64_t>& startTicks, bool force) {
    const bool pl = (m_lang == Lang::PL);
    m_statusToast = L"\x23F3 " + std::wstring(pl ? L"Zamykanie: " : L"Closing: ") + name + L"...";
    m_statusToastExpireTick = GetTickCount64() + 12000;
    AppLog::Info(L"Memory", std::wstring(force ? L"Ending by force: " : L"Closing: ") + name + L" (" + std::to_wstring(pids.size()) + L" process(es))");
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);

    HWND hwnd = m_hwnd;
    std::thread([hwnd, name, pids, startTicks, force]() {
        auto* res = new MemoryCloseResult;
        res->name = name;
        res->forced = force;
        if (force) {
            std::vector<uint32_t> failed;
            FileLockInspector::TerminateLockingProcesses(pids, 3000u, &failed, &res->accessDenied, &startTicks);
        } else {
            FileLockInspector::CloseProcessesGracefully(pids, 8000u, nullptr, &startTicks);
        }
        // Asked again here: the helpers leave a process they may not touch out of what they report
        for (size_t i = 0; i < pids.size(); ++i) {
            const uint64_t t = i < startTicks.size() ? startTicks[i] : 0u;
            if (MemoryWatch::ProcessAlive(pids[i], t)) {
                res->stillPids.push_back(pids[i]);
                res->stillTicks.push_back(t);
            }
        }
        if (!PostMessageW(hwnd, WM_APP_MEMORY_CLOSED, 0, reinterpret_cast<LPARAM>(res))) delete res;
    }).detach();
}

void ExplorerApp::BeginSearchFieldEdit(int fieldCmdId, const D2D1_RECT_F& fieldRect) {
    m_editingSearchFieldCmd = fieldCmdId;
    m_renamingIndex = -1;

    std::wstring initVal;
    if (fieldCmdId == CMD_SEARCH_EDIT_DATE_FROM) initVal = m_searchOpts.dateFromStr;
    else if (fieldCmdId == CMD_SEARCH_EDIT_DATE_TO) initVal = m_searchOpts.dateToStr;
    else if (fieldCmdId == CMD_SEARCH_EDIT_SIZE_MIN) initVal = m_searchOpts.sizeMinStr;
    else if (fieldCmdId == CMD_SEARCH_EDIT_SIZE_MAX) initVal = m_searchOpts.sizeMaxStr;
    else if (fieldCmdId == CMD_SEARCH_EDIT_CUSTOM_EXT) initVal = m_searchOpts.customExtList;

    PlaceChildDip(m_renameEdit, fieldRect.left, fieldRect.top,
                  std::max(64.0f, fieldRect.right - fieldRect.left),
                  std::max(20.0f, fieldRect.bottom - fieldRect.top));
    SetWindowTextW(m_renameEdit, initVal.c_str());
    SetFocus(m_renameEdit);
    SendMessageW(m_renameEdit, EM_SETSEL, 0, -1);
}

void ExplorerApp::ShowSearchTypeListMenu(int screenX, int screenY) {
    // Collect distinct extensions from current directory + popular extensions
    std::vector<std::wstring> extList = {
        L".jpg", L".png", L".webp", L".mp4", L".mkv", L".mp3", L".wav",
        L".cs", L".cpp", L".h", L".py", L".json", L".txt", L".md",
        L".zip", L".7z", L".rar", L".exe", L".dll", L".pdf", L".safetensors"
    };
    for (const auto& it : m_allItems) {
        if (!it.isDirectory && !it.ext.empty()) {
            if (std::find(extList.begin(), extList.end(), it.ext) == extList.end() && extList.size() < 45) {
                extList.push_back(it.ext);
            }
        }
    }

    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, CMD_SEARCH_EDIT_CUSTOM_EXT,
        m_lang == Lang::PL ? L"Wpisz własne rozszerzenia (np. .cs;.prefab)..." : L"Type custom extensions (e.g. .cs;.prefab)...");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    std::wstring curListLo = PathUtils::ToLower(m_searchOpts.customExtList);
    for (size_t i = 0; i < extList.size(); ++i) {
        bool checked = (curListLo.find(extList[i]) != std::wstring::npos);
        AppendMenuW(hMenu, MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED),
            CMD_BASE_SEARCH_EXT_MENU + static_cast<UINT>(i), extList[i].c_str());
    }

    int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenX, screenY, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);

    if (cmd == CMD_SEARCH_EDIT_CUSTOM_EXT) {
        ExecuteRibbonCommand(CMD_SEARCH_EDIT_CUSTOM_EXT);
        return;
    }
    if (cmd >= CMD_BASE_SEARCH_EXT_MENU && cmd < CMD_BASE_SEARCH_EXT_MENU + static_cast<int>(extList.size())) {
        std::wstring chosen = extList[cmd - CMD_BASE_SEARCH_EXT_MENU];
        size_t pos = curListLo.find(chosen);
        if (pos != std::wstring::npos) {
            m_searchOpts.customExtList.erase(pos, chosen.size());
            if (pos < m_searchOpts.customExtList.size() && m_searchOpts.customExtList[pos] == L';') {
                m_searchOpts.customExtList.erase(pos, 1);
            }
        } else {
            if (!m_searchOpts.customExtList.empty() && m_searchOpts.customExtList.back() != L';') {
                m_searchOpts.customExtList += L";";
            }
            m_searchOpts.customExtList += chosen;
        }
        m_searchOpts.useTypeFilter = (!m_searchOpts.customExtList.empty() || m_searchOpts.categoryMask != 0);
        TriggerAsyncSearch();
    }
}

namespace {

struct CustomImgDialogState {
    HWND hEdit = nullptr;
    bool accepted = false;
    bool closed = false;
    std::wstring resultText;
};

static LRESULT CALLBACK CustomImgDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<CustomImgDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDOK && st) {
            wchar_t buf[256] = {};
            if (st->hEdit) GetWindowTextW(st->hEdit, buf, 256);
            st->resultText = buf;
            st->accepted = true;
            st->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDCANCEL && st) {
            st->accepted = false;
            st->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (st) {
            st->accepted = false;
            st->closed = true;
        }
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK CustomImgEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
            return 0;
        }
    } else if (msg == WM_CHAR && (wParam == L'\r' || wParam == L'\n' || wParam == 27)) {
        return 0;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, CustomImgEditSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

static bool PromptCustomImageInput(
    HWND owner,
    HINSTANCE hInst,
    HFONT hFont,
    const wchar_t* title,
    const wchar_t* promptText,
    const wchar_t* initialVal,
    bool pl,
    std::wstring& outVal) {
    outVal.clear();

    static bool classRegistered = false;
    const wchar_t* clsName = L"Explorer2CustomImgInputDlg";
    if (!classRegistered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = CustomImgDlgProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = clsName;
        RegisterClassExW(&wc);
        classRegistered = true;
    }

    RECT ownerRc = {};
    GetWindowRect(owner, &ownerRc);
    // Sizes below are for 100% scaling; window coordinates are pixels, so scale them to the owner's DPI
    const int dpi = static_cast<int>(GetWindowDpiCompat(owner));
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    int dlgW = S(430);
    int dlgH = S(175);
    int dlgX = ownerRc.left + ((ownerRc.right - ownerRc.left) - dlgW) / 2;
    int dlgY = ownerRc.top + ((ownerRc.bottom - ownerRc.top) - dlgH) / 2;

    CustomImgDialogState st;
    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        clsName, title,
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        dlgX, dlgY, dlgW, dlgH,
        owner, nullptr, hInst, nullptr);
    if (!hDlg) return false;

    SetWindowLongPtrW(hDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));

    HWND hLbl = CreateWindowExW(0, L"STATIC", promptText, WS_CHILD | WS_VISIBLE,
        S(16), S(14), dlgW - S(40), S(38), hDlg, nullptr, hInst, nullptr);
    st.hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initialVal,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        S(16), S(56), dlgW - S(40), S(26), hDlg, reinterpret_cast<HMENU>(1001), hInst, nullptr);
    HWND hOk = CreateWindowExW(0, L"BUTTON", L"OK",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        dlgW - S(196), S(94), S(82), S(28), hDlg, reinterpret_cast<HMENU>(IDOK), hInst, nullptr);
    HWND hCancel = CreateWindowExW(0, L"BUTTON", pl ? L"Anuluj" : L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        dlgW - S(106), S(94), S(82), S(28), hDlg, reinterpret_cast<HMENU>(IDCANCEL), hInst, nullptr);

    if (hFont) {
        SendMessageW(hLbl, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
        SendMessageW(st.hEdit, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
        SendMessageW(hOk, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
        SendMessageW(hCancel, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
    }

    SetWindowSubclass(st.hEdit, CustomImgEditSubclassProc, 1, 0);
    EnableWindow(owner, FALSE);
    SetFocus(st.hEdit);
    SendMessageW(st.hEdit, EM_SETSEL, 0, -1);

    MSG msg = {};
    while (!st.closed) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            // The app is quitting: the dialog ends, and the main loop must still see the WM_QUIT
            if (got == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            if (IsWindow(hDlg)) DestroyWindow(hDlg);
            break;
        }
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    SetFocus(owner);

    if (st.accepted && !st.resultText.empty()) {
        outVal = st.resultText;
        return true;
    }
    return false;
}

} // namespace

static bool PromptCustomInputDialog(
    HWND owner,
    HINSTANCE hInst,
    HFONT hFont,
    const wchar_t* title,
    const wchar_t* promptText,
    const wchar_t* initialVal,
    bool pl,
    std::wstring& outVal) {
    return PromptCustomImageInput(owner, hInst, hFont, title, promptText, initialVal, pl, outVal);
}

std::vector<std::wstring> ExplorerApp::GetSelectedImagePaths(int fallbackHitIndex) const {
    std::vector<std::wstring> imgs;
    for (const auto& it : m_items) {
        if (it.isSelected && it.isImage && !it.isDirectory) {
            imgs.push_back(it.fullPath);
        }
    }
    if (imgs.empty() && fallbackHitIndex >= 0 && fallbackHitIndex < static_cast<int>(m_items.size())) {
        const auto& it = m_items[fallbackHitIndex];
        if (it.isImage && !it.isDirectory) {
            imgs.push_back(it.fullPath);
        }
    }
    if (imgs.empty() && m_focusedIndex >= 0 && m_focusedIndex < static_cast<int>(m_items.size())) {
        const auto& it = m_items[m_focusedIndex];
        if (it.isImage && !it.isDirectory) {
            imgs.push_back(it.fullPath);
        }
    }
    return imgs;
}

HMENU ExplorerApp::BuildImageToolsSubmenu(const std::vector<std::wstring>& imgPaths) const {
    const bool pl = (m_lang == Lang::PL);
    HMENU hImg = CreatePopupMenu();
    if (imgPaths.empty()) return hImg;

    uint32_t w0 = 0, h0 = 0;
    uint64_t bytes0 = 0;
    ShellMenuEmulator::ProbeImageDimensions(imgPaths[0], w0, h0, &bytes0);

    // 1. Info header showing current image dimensions and size
    wchar_t hdrBuf[256] = {};
    if (imgPaths.size() == 1) {
        if (w0 > 0 && h0 > 0) {
            swprintf_s(hdrBuf, L"\xD83D\xDDBC %s   \x2022   %u \xD7 %u px   \x2022   %s",
                PathUtils::GetFileName(imgPaths[0]).c_str(), w0, h0,
                FileEngine::FormatSizeDetailed(bytes0).c_str());
        } else {
            swprintf_s(hdrBuf, L"\xD83D\xDDBC %s   \x2022   %s",
                PathUtils::GetFileName(imgPaths[0]).c_str(),
                FileEngine::FormatSizeDetailed(bytes0).c_str());
        }
    } else {
        if (w0 > 0 && h0 > 0) {
            swprintf_s(hdrBuf, pl
                ? L"\xD83D\xDDBC Zaznaczono obrazów: %zu   (1.: %u × %u px, %s)"
                : L"\xD83D\xDDBC Selected images: %zu   (1st: %u × %u px, %s)",
                imgPaths.size(), w0, h0, FileEngine::FormatSizeDetailed(bytes0).c_str());
        } else {
            swprintf_s(hdrBuf, pl ? L"\xD83D\xDDBC Zaznaczono obrazów: %zu" : L"\xD83D\xDDBC Selected images: %zu", imgPaths.size());
        }
    }
    AppendMenuW(hImg, MF_STRING | MF_GRAYED, 0, hdrBuf);

    // 2. Output mode toggle: Save as copy (safe default) vs Overwrite original
    const wchar_t* modeLbl = !m_imgToolsOverwrite
        ? (pl ? L"Tryb zapisu: Zapisz jako kopię (bezpieczne — kliknij, aby nadpisywać oryginał)"
              : L"Save mode: Save as copy (safe — click to overwrite original)")
        : (pl ? L"Tryb zapisu: NADPISZ ORYGINAŁ (kliknij, aby zapisywać jako kopię)"
              : L"Save mode: OVERWRITE ORIGINAL (click to save as copy)");
    AppendMenuW(hImg, MF_STRING | (m_imgToolsOverwrite ? MF_CHECKED : MF_UNCHECKED), CMD_IMG_TOGGLE_OVERWRITE, modeLbl);
    AppendMenuW(hImg, MF_SEPARATOR, 0, nullptr);

    auto fmtScaledDims = [&](int pct) -> std::wstring {
        if (w0 == 0 || h0 == 0) return L"";
        uint32_t nw = std::max(1u, static_cast<uint32_t>(std::lround(w0 * (pct / 100.0))));
        uint32_t nh = std::max(1u, static_cast<uint32_t>(std::lround(h0 * (pct / 100.0))));
        wchar_t b[64] = {};
        swprintf_s(b, L"   (%u × %u px)", nw, nh);
        return b;
    };

    auto fmtMaxDim = [&](uint32_t maxD) -> std::wstring {
        if (w0 == 0 || h0 == 0) return L"";
        uint32_t longest = std::max(w0, h0);
        if (longest <= maxD) {
            return pl ? L"   (już mniejszy)" : L"   (already smaller)";
        }
        double s = static_cast<double>(maxD) / static_cast<double>(longest);
        uint32_t nw = std::max(1u, static_cast<uint32_t>(std::lround(w0 * s)));
        uint32_t nh = std::max(1u, static_cast<uint32_t>(std::lround(h0 * s)));
        wchar_t b[64] = {};
        swprintf_s(b, L"   → %u × %u px", nw, nh);
        return b;
    };

    // 3. Quick 1-click actions right at top level
    AppendMenuW(hImg, MF_STRING, CMD_IMG_SCALE_50,
        ((pl ? L"⚡ Szybko: Zmniejsz o połowę (50%)" : L"⚡ Quick: Downscale to 50%") + fmtScaledDims(50)).c_str());
    AppendMenuW(hImg, MF_STRING, CMD_IMG_MAXDIM_1920,
        ((pl ? L"⚡ Szybko: Max 1920 px (Full HD)" : L"⚡ Quick: Max 1920 px (Full HD)") + fmtMaxDim(1920)).c_str());
    AppendMenuW(hImg, MF_STRING, CMD_IMG_TARGET_500KB,
        pl ? L"⚡ Szybko: Zmniejsz do rozmiaru ≤ 500 KB" : L"⚡ Quick: Compress/Downscale to ≤ 500 KB");
    AppendMenuW(hImg, MF_STRING, CMD_IMG_TARGET_1MB,
        pl ? L"⚡ Szybko: Zmniejsz do rozmiaru ≤ 1 MB" : L"⚡ Quick: Compress/Downscale to ≤ 1 MB");
    AppendMenuW(hImg, MF_SEPARATOR, 0, nullptr);

    // 4. Submenu: Scale by Percentage (%)
    HMENU hScalePct = CreatePopupMenu();
    AppendMenuW(hScalePct, MF_STRING, CMD_IMG_SCALE_75, (L"75%" + fmtScaledDims(75)).c_str());
    AppendMenuW(hScalePct, MF_STRING, CMD_IMG_SCALE_50, (L"50%" + fmtScaledDims(50)).c_str());
    AppendMenuW(hScalePct, MF_STRING, CMD_IMG_SCALE_33, (L"33%" + fmtScaledDims(33)).c_str());
    AppendMenuW(hScalePct, MF_STRING, CMD_IMG_SCALE_25, (L"25%" + fmtScaledDims(25)).c_str());
    AppendMenuW(hScalePct, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hScalePct, MF_STRING, CMD_IMG_SCALE_CUSTOM,
        pl ? L"Własna skala % lub wymiar Szer×Wys..." : L"Custom scale % or W×H...");
    AppendMenuW(hImg, MF_POPUP, reinterpret_cast<UINT_PTR>(hScalePct),
        pl ? L"\xD83D\xDCD0 Skaluj procentowo (%)" : L"\xD83D\xDCD0 Scale by Percentage (%)");

    // 5. Submenu: Downscale to Max Resolution (longest edge)
    HMENU hMaxDim = CreatePopupMenu();
    AppendMenuW(hMaxDim, MF_STRING, CMD_IMG_MAXDIM_3840, (L"Max 3840 px  (4K UHD)" + fmtMaxDim(3840)).c_str());
    AppendMenuW(hMaxDim, MF_STRING, CMD_IMG_MAXDIM_2560, (L"Max 2560 px  (QHD / 2K)" + fmtMaxDim(2560)).c_str());
    AppendMenuW(hMaxDim, MF_STRING, CMD_IMG_MAXDIM_1920, (L"Max 1920 px  (Full HD 1080p)" + fmtMaxDim(1920)).c_str());
    AppendMenuW(hMaxDim, MF_STRING, CMD_IMG_MAXDIM_1280, (L"Max 1280 px  (HD 720p)" + fmtMaxDim(1280)).c_str());
    AppendMenuW(hMaxDim, MF_STRING, CMD_IMG_MAXDIM_1024, (L"Max 1024 px" + fmtMaxDim(1024)).c_str());
    AppendMenuW(hMaxDim, MF_STRING, CMD_IMG_MAXDIM_512,  (L"Max 512 px   (Miniatura)" + fmtMaxDim(512)).c_str());
    AppendMenuW(hMaxDim, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMaxDim, MF_STRING, CMD_IMG_SCALE_CUSTOM,
        pl ? L"Własna rozdzielczość (px lub Szer×Wys)..." : L"Custom resolution (px or W×H)...");
    AppendMenuW(hImg, MF_POPUP, reinterpret_cast<UINT_PTR>(hMaxDim),
        pl ? L"\xD83D\xDCCF Zmniejsz do rozdzielczości (dłuższy bok)" : L"\xD83D\xDCCF Downscale to Max Resolution");

    // 6. Submenu: Downscale / Compress to Target File Size (KB / MB)
    HMENU hTargetSz = CreatePopupMenu();
    AppendMenuW(hTargetSz, MF_STRING, CMD_IMG_TARGET_5MB,   pl ? L"Do ≤ 5 MB"   : L"To ≤ 5 MB");
    AppendMenuW(hTargetSz, MF_STRING, CMD_IMG_TARGET_2MB,   pl ? L"Do ≤ 2 MB"   : L"To ≤ 2 MB");
    AppendMenuW(hTargetSz, MF_STRING, CMD_IMG_TARGET_1MB,   pl ? L"Do ≤ 1 MB"   : L"To ≤ 1 MB");
    AppendMenuW(hTargetSz, MF_STRING, CMD_IMG_TARGET_500KB, pl ? L"Do ≤ 500 KB" : L"To ≤ 500 KB");
    AppendMenuW(hTargetSz, MF_STRING, CMD_IMG_TARGET_250KB, pl ? L"Do ≤ 250 KB" : L"To ≤ 250 KB");
    AppendMenuW(hTargetSz, MF_STRING, CMD_IMG_TARGET_100KB, pl ? L"Do ≤ 100 KB" : L"To ≤ 100 KB");
    AppendMenuW(hTargetSz, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hTargetSz, MF_STRING, CMD_IMG_TARGET_CUSTOM,
        pl ? L"Własny docelowy rozmiar pliku (np. 350 KB, 1.5 MB)..." : L"Custom target file size (e.g. 350 KB, 1.5 MB)...");
    AppendMenuW(hImg, MF_POPUP, reinterpret_cast<UINT_PTR>(hTargetSz),
        pl ? L"\xD83D\xDCE6 Zmniejsz do rozmiaru pliku (limit KB / MB)" : L"\xD83D\xDCE6 Downscale to Target File Size (KB / MB)");

    // 7. Submenu: Convert Image Format
    HMENU hConv = CreatePopupMenu();
    AppendMenuW(hConv, MF_STRING, CMD_IMG_CONVERT_JPG_92, pl ? L"Konwertuj do JPG (wysoka jakość 92%)" : L"Convert to JPG (high quality 92%)");
    AppendMenuW(hConv, MF_STRING, CMD_IMG_CONVERT_JPG_80, pl ? L"Konwertuj do JPG (kompresja Web 80%)" : L"Convert to JPG (Web compression 80%)");
    AppendMenuW(hConv, MF_STRING, CMD_IMG_CONVERT_PNG,    pl ? L"Konwertuj do PNG (bezstratny)"        : L"Convert to PNG (lossless)");
    AppendMenuW(hConv, MF_STRING, CMD_IMG_CONVERT_BMP,    pl ? L"Konwertuj do BMP (mapa bitowa)"       : L"Convert to BMP (bitmap)");
    AppendMenuW(hImg, MF_POPUP, reinterpret_cast<UINT_PTR>(hConv),
        pl ? L"\xD83D\xDD04 Konwertuj format (JPG / PNG / BMP)" : L"\xD83D\xDD04 Convert Format (JPG / PNG / BMP)");

    // 8. Submenu: Rotate & Flip
    HMENU hRotFlip = CreatePopupMenu();
    AppendMenuW(hRotFlip, MF_STRING, CMD_CTX_ROTATE_CW,  pl ? L"Obróć w prawo o 90°" : L"Rotate Right 90°");
    AppendMenuW(hRotFlip, MF_STRING, CMD_CTX_ROTATE_CCW, pl ? L"Obróć w lewo o 90°"  : L"Rotate Left 90°");
    AppendMenuW(hRotFlip, MF_STRING, CMD_IMG_ROTATE_180, pl ? L"Obróć o 180°"        : L"Rotate 180°");
    AppendMenuW(hRotFlip, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hRotFlip, MF_STRING, CMD_IMG_FLIP_H,     pl ? L"Odbij poziomo (lustro)" : L"Flip Horizontal (mirror)");
    AppendMenuW(hRotFlip, MF_STRING, CMD_IMG_FLIP_V,     pl ? L"Odbij pionowo"          : L"Flip Vertical");
    AppendMenuW(hImg, MF_POPUP, reinterpret_cast<UINT_PTR>(hRotFlip),
        pl ? L"↻ Obróć i odbij" : L"↻ Rotate & Flip");

    return hImg;
}

void ExplorerApp::ShowImageToolsMenu(int screenX, int screenY, int fallbackHitIndex) {
    const bool pl = (m_lang == Lang::PL);
    std::vector<std::wstring> imgPaths = GetSelectedImagePaths(fallbackHitIndex);
    if (imgPaths.empty()) {
        m_statusToast = pl
            ? L"⚠ Zaznacz jeden lub więcej plików obrazu (.jpg, .png, .webp, .bmp...), aby użyć Narzędzi obrazu"
            : L"⚠ Select one or more image files (.jpg, .png, .webp, .bmp...) to use Image Tools";
        m_statusToastExpireTick = GetTickCount64() + 3800;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    for (;;) {
        HMENU hMenu = BuildImageToolsSubmenu(imgPaths);
        int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, screenX, screenY, 0, m_hwnd, nullptr);
        DestroyMenu(hMenu);
        if (cmd <= 0) break;

        if (cmd == CMD_IMG_TOGGLE_OVERWRITE) {
            m_imgToolsOverwrite = !m_imgToolsOverwrite;
            // Re-open the menu immediately so the user sees the updated checkmark and can pick their action
            continue;
        }

        HandleImageToolCommand(cmd, fallbackHitIndex);
        break;
    }
}

bool ExplorerApp::HandleImageToolCommand(int cmdId, int fallbackHitIndex) {
    const bool pl = (m_lang == Lang::PL);

    if (cmdId == CMD_IMG_TOGGLE_OVERWRITE) {
        m_imgToolsOverwrite = !m_imgToolsOverwrite;
        m_statusToast = m_imgToolsOverwrite
            ? (pl ? L"\xD83D\xDCD0 Tryb narzędzi obrazu: NADPISYWANIE ORYGINAŁU" : L"\xD83D\xDCD0 Image Tools mode: OVERWRITE ORIGINAL")
            : (pl ? L"\xD83D\xDCD0 Tryb narzędzi obrazu: Zapisz jako kopię (bezpieczne)" : L"\xD83D\xDCD0 Image Tools mode: Save as copy (safe)");
        m_statusToastExpireTick = GetTickCount64() + 3500;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }

    std::vector<std::wstring> imgPaths = GetSelectedImagePaths(fallbackHitIndex);
    if (imgPaths.empty()) {
        m_statusToast = pl
            ? L"⚠ Zaznacz obraz, aby wykonać operację"
            : L"⚠ Select an image to perform this operation";
        m_statusToastExpireTick = GetTickCount64() + 3500;
        EnsureWorkAnimTimerState();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return false;
    }

    ImageTransformParams params;
    if (imgPaths.size() == 1) params.page = ShownPicturePage(imgPaths[0]);
    params.overwriteOriginal = m_imgToolsOverwrite;
    params.jpegQuality = 0.92f;

    switch (cmdId) {
    case CMD_CTX_ROTATE_CW:
        params.kind = ImageTransformKind::RotateCW;
        params.overwriteOriginal = true; // Standard 90-deg rotation rotates in-place
        params.suffix = L"_rot90";
        break;
    case CMD_CTX_ROTATE_CCW:
        params.kind = ImageTransformKind::RotateCCW;
        params.overwriteOriginal = true;
        params.suffix = L"_rot270";
        break;
    case CMD_IMG_ROTATE_180:
        params.kind = ImageTransformKind::Rotate180;
        params.suffix = L"_rot180";
        break;
    case CMD_IMG_FLIP_H:
        params.kind = ImageTransformKind::FlipH;
        params.suffix = L"_flipH";
        break;
    case CMD_IMG_FLIP_V:
        params.kind = ImageTransformKind::FlipV;
        params.suffix = L"_flipV";
        break;
    case CMD_IMG_SCALE_75:
        params.kind = ImageTransformKind::ScalePercent;
        params.scalePct = 75;
        params.suffix = L"_75pct";
        break;
    case CMD_IMG_SCALE_50:
        params.kind = ImageTransformKind::ScalePercent;
        params.scalePct = 50;
        params.suffix = L"_50pct";
        break;
    case CMD_IMG_SCALE_33:
        params.kind = ImageTransformKind::ScalePercent;
        params.scalePct = 33;
        params.suffix = L"_33pct";
        break;
    case CMD_IMG_SCALE_25:
        params.kind = ImageTransformKind::ScalePercent;
        params.scalePct = 25;
        params.suffix = L"_25pct";
        break;
    case CMD_IMG_MAXDIM_3840:
        params.kind = ImageTransformKind::FitMaxDim;
        params.maxDim = 3840;
        params.suffix = L"_3840px";
        break;
    case CMD_IMG_MAXDIM_2560:
        params.kind = ImageTransformKind::FitMaxDim;
        params.maxDim = 2560;
        params.suffix = L"_2560px";
        break;
    case CMD_IMG_MAXDIM_1920:
        params.kind = ImageTransformKind::FitMaxDim;
        params.maxDim = 1920;
        params.suffix = L"_1920px";
        break;
    case CMD_IMG_MAXDIM_1280:
        params.kind = ImageTransformKind::FitMaxDim;
        params.maxDim = 1280;
        params.suffix = L"_1280px";
        break;
    case CMD_IMG_MAXDIM_1024:
        params.kind = ImageTransformKind::FitMaxDim;
        params.maxDim = 1024;
        params.suffix = L"_1024px";
        break;
    case CMD_IMG_MAXDIM_512:
        params.kind = ImageTransformKind::FitMaxDim;
        params.maxDim = 512;
        params.suffix = L"_512px";
        break;
    case CMD_IMG_TARGET_5MB:
        params.kind = ImageTransformKind::TargetFileSize;
        params.targetBytes = 5ULL * 1024ULL * 1024ULL;
        params.suffix = L"_5MB";
        break;
    case CMD_IMG_TARGET_2MB:
        params.kind = ImageTransformKind::TargetFileSize;
        params.targetBytes = 2ULL * 1024ULL * 1024ULL;
        params.suffix = L"_2MB";
        break;
    case CMD_IMG_TARGET_1MB:
        params.kind = ImageTransformKind::TargetFileSize;
        params.targetBytes = 1ULL * 1024ULL * 1024ULL;
        params.suffix = L"_1MB";
        break;
    case CMD_IMG_TARGET_500KB:
        params.kind = ImageTransformKind::TargetFileSize;
        params.targetBytes = 500ULL * 1024ULL;
        params.suffix = L"_500KB";
        break;
    case CMD_IMG_TARGET_250KB:
        params.kind = ImageTransformKind::TargetFileSize;
        params.targetBytes = 250ULL * 1024ULL;
        params.suffix = L"_250KB";
        break;
    case CMD_IMG_TARGET_100KB:
        params.kind = ImageTransformKind::TargetFileSize;
        params.targetBytes = 100ULL * 1024ULL;
        params.suffix = L"_100KB";
        break;
    case CMD_IMG_CONVERT_JPG_92:
        params.kind = ImageTransformKind::ConvertFormat;
        params.forceExt = L".jpg";
        params.jpegQuality = 0.92f;
        params.suffix = L"_jpg92";
        break;
    case CMD_IMG_CONVERT_JPG_80:
        params.kind = ImageTransformKind::ConvertFormat;
        params.forceExt = L".jpg";
        params.jpegQuality = 0.80f;
        params.suffix = L"_jpg80";
        break;
    case CMD_IMG_CONVERT_PNG:
        params.kind = ImageTransformKind::ConvertFormat;
        params.forceExt = L".png";
        params.suffix = L"_png";
        break;
    case CMD_IMG_CONVERT_BMP:
        params.kind = ImageTransformKind::ConvertFormat;
        params.forceExt = L".bmp";
        params.suffix = L"_bmp";
        break;
    case CMD_IMG_SCALE_CUSTOM: {
        uint32_t w0 = 0, h0 = 0;
        ShellMenuEmulator::ProbeImageDimensions(imgPaths[0], w0, h0);
        wchar_t initStr[64] = L"60%";
        if (w0 > 0 && h0 > 0) {
            swprintf_s(initStr, L"%ux%u", std::max(1u, w0 / 2), std::max(1u, h0 / 2));
        }
        std::wstring input;
        if (!PromptCustomImageInput(
                m_hwnd, m_hInstance, m_editFont,
                pl ? L"Własny rozmiar / skala obrazu" : L"Custom Image Size / Scale",
                pl ? L"Podaj skalę w % (np. 60%), dłuższy bok w px (np. 1600)\nlub dokładny wymiar Szer×Wys (np. 1920x1080):"
                   : L"Enter scale % (e.g. 60%), max edge in px (e.g. 1600),\nor exact Width×Height (e.g. 1920x1080):",
                initStr, pl, input)) {
            return false;
        }
        std::wstring lo = PathUtils::ToLower(input);
        uint32_t tw = 0, th = 0;
        if (lo.find(L'%') != std::wstring::npos) {
            int pct = std::clamp(_wtoi(lo.c_str()), 1, 800);
            params.kind = ImageTransformKind::ScalePercent;
            params.scalePct = pct;
            params.suffix = L"_" + std::to_wstring(pct) + L"pct";
        } else if (swscanf_s(lo.c_str(), L"%u x %u", &tw, &th) == 2 ||
                   swscanf_s(lo.c_str(), L"%ux%u", &tw, &th) == 2 ||
                   swscanf_s(lo.c_str(), L"%u*%u", &tw, &th) == 2 ||
                   swscanf_s(lo.c_str(), L"%u,%u", &tw, &th) == 2) {
            tw = std::clamp(tw, 1u, 32768u);
            th = std::clamp(th, 1u, 32768u);
            params.kind = ImageTransformKind::ExactWidthHeight;
            params.targetW = tw;
            params.targetH = th;
            params.suffix = L"_" + std::to_wstring(tw) + L"x" + std::to_wstring(th);
        } else {
            int val = _wtoi(lo.c_str());
            if (val <= 0) return false;
            if (val <= 100 && lo.find(L"px") == std::wstring::npos) {
                params.kind = ImageTransformKind::ScalePercent;
                params.scalePct = val;
                params.suffix = L"_" + std::to_wstring(val) + L"pct";
            } else {
                uint32_t maxD = static_cast<uint32_t>(std::clamp(val, 16, 32768));
                params.kind = ImageTransformKind::FitMaxDim;
                params.maxDim = maxD;
                params.suffix = L"_" + std::to_wstring(maxD) + L"px";
            }
        }
        break;
    }
    case CMD_IMG_TARGET_CUSTOM: {
        std::wstring input;
        if (!PromptCustomImageInput(
                m_hwnd, m_hInstance, m_editFont,
                pl ? L"Zmniejsz obraz do podanego rozmiaru pliku" : L"Downscale Image to Target File Size",
                pl ? L"Podaj docelowy maksymalny rozmiar pliku\n(np. 350 KB, 800 KB, 1.5 MB — domyślnie w KB):"
                   : L"Enter target maximum file size\n(e.g. 350 KB, 800 KB, 1.5 MB — defaults to KB):",
                L"350 KB", pl, input)) {
            return false;
        }
        for (auto& ch : input) {
            if (ch == L',') ch = L'.';
        }
        std::wstring lo = PathUtils::ToLower(input);
        double num = _wtof(lo.c_str());
        if (num <= 0.0) return false;
        uint64_t targetB = 0;
        std::wstring sfx;
        if (lo.find(L"mb") != std::wstring::npos || lo.find(L'm') != std::wstring::npos) {
            targetB = static_cast<uint64_t>(num * 1024.0 * 1024.0);
            wchar_t sb[32] = {};
            swprintf_s(sb, L"_%.1fMB", num);
            sfx = sb;
        } else if (lo.find(L"kb") != std::wstring::npos || lo.find(L'k') != std::wstring::npos) {
            targetB = static_cast<uint64_t>(num * 1024.0);
            sfx = L"_" + std::to_wstring(static_cast<int>(std::lround(num))) + L"KB";
        } else if (lo.find(L'b') != std::wstring::npos && num >= 2048.0) {
            targetB = static_cast<uint64_t>(num);
            sfx = L"_" + std::to_wstring(static_cast<int>(targetB / 1024)) + L"KB";
        } else {
            // Bare number: treat as KB
            targetB = static_cast<uint64_t>(num * 1024.0);
            sfx = L"_" + std::to_wstring(static_cast<int>(std::lround(num))) + L"KB";
        }
        targetB = std::max<uint64_t>(2048ULL, targetB);
        params.kind = ImageTransformKind::TargetFileSize;
        params.targetBytes = targetB;
        params.suffix = sfx;
        break;
    }
    default:
        return false;
    }

    m_statusToast = (pl ? L"\x23F3 Przetwarzanie obrazu w tle (" : L"\x23F3 Processing image in background (") +
                    std::to_wstring(imgPaths.size()) + L")...";
    m_statusToastExpireTick = GetTickCount64() + 10000;
    m_imageCache.QueueTransformImages(imgPaths, params);
    EnsureWorkAnimTimerState();
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return true;
}

void ExplorerApp::UpdateTaskbarProgress() {
    if (!m_hwnd) return;

    uint64_t completed = 0;
    uint64_t total = 0;
    int state = m_transfers.GetTaskbarProgressInfo(completed, total);

    int permille = 0;
    if (state >= 2) {
        if (total > 0) {
            permille = static_cast<int>(std::clamp<uint64_t>((completed * 1000ULL) / total, 0ULL, 1000ULL));
        }
        if ((state == 3 || state == 4) && permille < 50) {
            // Ensure yellow (Paused / Low-Disk) and red (Error) taskbar indicators are clearly visible even at 0%
            permille = 50;
        }
    }

    if (state == m_lastTbState && permille == m_lastTbPermille) {
        return;
    }

    if (!m_taskbarList) {
        if (state == 0) {
            m_lastTbState = 0;
            m_lastTbPermille = 0;
            return;
        }
        HRESULT hr = CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_taskbarList));
        if (FAILED(hr) || !m_taskbarList) {
            m_taskbarList = nullptr;
            return;
        }
        if (FAILED(m_taskbarList->HrInit())) {
            m_taskbarList->Release();
            m_taskbarList = nullptr;
            return;
        }
    }

    m_lastTbState = state;
    m_lastTbPermille = permille;

    if (state == 0) {
        m_taskbarList->SetProgressState(m_hwnd, TBPF_NOPROGRESS);
    } else if (state == 1) {
        m_taskbarList->SetProgressState(m_hwnd, TBPF_INDETERMINATE);
    } else {
        TBPFLAG flag = TBPF_NORMAL;
        if (state == 3) flag = TBPF_PAUSED;
        else if (state == 4) flag = TBPF_ERROR;
        m_taskbarList->SetProgressState(m_hwnd, flag);
        m_taskbarList->SetProgressValue(m_hwnd, static_cast<ULONGLONG>(permille), 1000ULL);
    }
}

} // namespace Explorer2
