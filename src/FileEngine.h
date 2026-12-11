#pragma once
#include "Types.h"
#include "Localization.h"
#include <string>
#include <vector>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <atomic>
#include <memory>

struct IDataObject;

namespace Explorer2 {

// One item a delete could not remove (error = Win32 code, 0 = unknown)
struct DeleteFailure {
    std::wstring path;
    unsigned long error = 0;
};

struct MergeFolderResult {
    std::wstring srcDir;
    std::wstring dstDir;
    std::wstring srcName;
    std::wstring dstName;
    int movedItems = 0;
    int renamedCollisions = 0;
    bool srcRemoved = false;
    std::vector<DeleteFailure> failures;
    std::vector<std::wstring> collisionNotes;
};

struct FolderSizeTask {
    std::wstring path;
    std::wstring normKey;
    // Set when this scan is to end without a result (see FileEngine::RequestFolderSizes, forceRefresh). Every
    // scan has a mark of its own: one that has been told to stop stores nothing any more, whatever was
    // queued for the same folder after it.
    std::shared_ptr<std::atomic<bool>> stop;
};

struct RecycleBinRecord {
    uint64_t version = 0;       // 1 = Vista / Win7 SP1, 2 = Win10 / Win11
    uint64_t fileSize = 0;
    FILETIME deletedTime = {};
    std::wstring originalPath;
};

class FileEngine {
public:
    FileEngine();
    ~FileEngine();

    void Initialize(HWND notifyHwnd);
    void Shutdown();

    // Live Directory Change Watcher (ReadDirectoryChangesW -> WM_APP_DIR_CHANGED)
    void WatchDirectory(const std::wstring& dirPath);
    // The watcher posts one WM_APP_DIR_CHANGED and then waits for the window: the next one is posted only
    // after the window has called DirChangeHandled, and not before a pause of a few times `tookMs` (the time
    // the window needed to list the folder again) is over. A message makes the window read and sort the whole
    // folder; posted every 250 ms for a folder of 15,000 entries that changes all the time (the Temp folder),
    // the messages piled up faster than they could be handled, and since Windows paints only when no posted
    // message waits, the window stood still for as long as the changes went on. Every way out of the
    // window's WM_APP_DIR_CHANGED handler has to call this, also when it did not refresh.
    void DirChangeHandled(uint64_t tookMs);

    // Ultra-fast directory enumeration (< 5ms for 10,000 files)
    std::vector<FileEntry> EnumerateDirectory(
        const std::wstring& dirPath,
        bool showHidden,
        bool showExtensions,
        Lang lang);
    // Why the last EnumerateDirectory call could not list its folder (a Win32 code such as
    // ERROR_ACCESS_DENIED), or 0 when it could. A folder that cannot be read is returned as an empty list,
    // and this tells it apart from a folder that is really empty.
    DWORD LastEnumerateError() const { return m_lastEnumerateError.load(); }

    // Fast in-memory sorting (folders first, natural sort for names)
    static void SortEntries(
        std::vector<FileEntry>& entries,
        SortColumn column,
        bool ascending);

    // Navigation tree builder (Quick Access + Drives) & dynamic subfolder expansion
    static std::vector<std::pair<std::wstring, std::wstring>> GetDefaultQuickAccessFolders(Lang lang);
    // Sections of the tree that the user can switch off ("Ustawienia" tab); the drives are always shown
    enum NavSection : unsigned {
        kNavQuickAccess  = 1u << 0,
        kNavCloudFolders = 1u << 1,     // Dropbox, OneDrive
        kNavRecycleBin   = 1u << 2,
        kNavFtpServers   = 1u << 3,
        kNavAllSections  = 15u
    };
    std::vector<TreeNode> BuildNavigationTree(
        Lang lang,
        const std::vector<std::pair<std::wstring, std::wstring>>& pinnedQuickAccess,
        unsigned sections = kNavAllSections);
    static std::vector<TreeNode> EnumerateSubfoldersForTree(
        const std::wstring& parentPath,
        int childIndent,
        bool isQuickAccessBranch);

    // Non-blocking check if a drive root ("X:\", "Z:\", "F:\") is currently offline/empty
    bool IsDriveOffline(const std::wstring& path, Lang lang, std::wstring* outDisplayName = nullptr);
    // "Main (\\NAS191725) (Z:)" for a drive mapped to a share, read locally (no network)
    static std::wstring MappedNetworkDriveLabel(wchar_t driveLetter, Lang lang);

    // Bookkeeping around a delete job (the deleting itself is done by TransferManager::EnqueueDelete).
    // BeginDelete hides the items from listings and, for a Recycle Bin delete, keeps what Ctrl+Z needs;
    // EndDelete shows again whatever the job could not remove. For what it did remove, EndDelete takes the
    // item's size off every known size of a folder above it (and off their treemap blocks), so the navigation
    // tree and the listings show the new sizes at once, without walking those folders again. It returns true
    // when that could not be done for some folder (a removed folder whose size was never worked out, or a size
    // that a scan stored while the job ran, which may or may not hold the item): such sizes are forgotten, and the
    // window asks for them again (RequestTreeFolderSizes / RequestFolderSizes).
    void BeginDelete(const std::vector<std::wstring>& paths, bool permanent);
    bool EndDelete(const std::vector<std::wstring>& paths);
    void AddPendingHiddenPath(const std::wstring& path);
    void RemovePendingHiddenPath(const std::wstring& path);

    // Undo last Recycle Bin delete (Ctrl+Z). The known sizes of the folders above what came back are forgotten,
    // to be asked for again (RequestTreeFolderSizes / RequestFolderSizes).
    bool UndoLastDelete(std::wstring& outRestoredDir);

    // Ctrl+Z works from hidden copies (hard links) of the deleted files, kept in "X:\.explorer2_undo" in a
    // folder of their own for each running Explorer2. A session that is killed or crashes cannot remove its
    // copies, so the next start does it: StartUndoStagingSweep() queues the fixed drives for a background
    // sweep, and any other drive is swept the first time it is used.
    void StartUndoStagingSweep();
    // Removes what earlier sessions left in one staging folder and returns how many items went. A folder
    // whose lock file is held belongs to a running Explorer2 and is left alone, as is `ownSessionDir`, any
    // session folder younger than `minAgeSeconds` (it may be just starting) and anything Explorer2 did not
    // put there.
    static size_t SweepStaleUndoStaging(
        const std::wstring& stagingRoot,
        const std::wstring& ownSessionDir = L"",
        unsigned minAgeSeconds = 15,
        const std::atomic<bool>* keepRunning = nullptr);

    // On-demand Recursive Folder Size Calculator + Hash Table Cache
    bool IsAnyFolderSizeCalculating() const;
    bool IsFolderInFlight(const std::wstring& normKey) const;
    std::wstring GetActiveScanningSamplePath() const;
    bool HasAnyCachedFolderSizes(const std::vector<FileEntry>& entries) const;
    // Queues the folders among `entries` (one listing, as a rule: the one the window shows) whose size or
    // list of children is not known yet. They go to the head of the queue, and those of them that wait in it
    // from an earlier request move up with them: scans of other folders, which may wait by the thousand, come
    // after. A folder that has been scanned is not scanned again, whatever happens to it later: forceRefresh
    // (the "Przelicz" button) is for that. It forgets what is known about the entries and about everything
    // inside them, ends the scans of those folders and starts new ones at once: a scan of some other folder
    // that is running makes way for them (it stops, leaves nothing behind and starts over at the end of the
    // queue). (A forced rescan used to drop every other scan: the navigation tree's sizes asked for by the same
    // click were never worked out, and of a scan stopped half way the part counted so far stayed behind and
    // passed for the whole size.)
    void RequestFolderSizes(const std::vector<FileEntry>& entries, bool forceRefresh);
    // Which of `entries` are folders that are being scanned or wait for it: one answer for each entry (1 or
    // 0), all of them under one lock. For the views that ask about every entry in every paint (the paint of a
    // folder with 12,000 subfolders asked IsFolderInFlight 36,000 times).
    void GetFoldersInFlight(const std::vector<FileEntry>& entries, std::vector<char>& outInFlight) const;
    // How the window learns of new sizes. The workers do not tell it result by result: a folder with thousands
    // of subfolders made thousands of messages, each of which had the window read every size again, with
    // WM_PAINT waiting behind them. They only note that something is new; the window asks on its work timer
    // (TakeFolderSizesChanged, true once per batch of news) and gets one WM_APP_FOLDER_SIZE_UPDATED when the
    // last worker has run out of work. It calls AcknowledgeSizeNotification when it takes that message, before
    // it reads the sizes, so that a result stored after that is announced again.
    bool TakeFolderSizesChanged() { return m_folderSizesChanged.exchange(false); }
    void AcknowledgeSizeNotification() { m_sizeNotifyPending.store(false); }
    // For the self-tests: how many folders have been queued for a scan since the engine started (a scan that
    // made way and starts over is not counted again), and the folders that wait now, in the order they are taken
    uint64_t FolderScansQueued() const;
    std::vector<std::wstring> WaitingFolderScans() const;

    // Single-lock batch sync of folder sizes from hash table into FileEntry / TreeNode vectors
    void SyncDirectorySizes(std::vector<FileEntry>& entries);
    void SyncTreeNodeSizes(std::vector<TreeNode>& treeNodes);
#ifndef _WIN32
    // Linux: only the sizes and the offline state of network / FUSE mounts the probe threads have answered for
    // (the Ten komputer list, whose drives get no folder sizes)
    void SyncProbedMountSizes(std::vector<FileEntry>& entries);
#endif
    void RequestTreeFolderSizes(const std::vector<TreeNode>& treeNodes, bool forceRefresh = false);

    // Retrieve cached nested child blocks for WinDirStat/WizTree-style Proporcje treemap
    bool GetFolderTreemapChildren(const std::wstring& normKey, std::vector<TreemapChildNode>& outChildren) const;

    // Ultra-fast Asynchronous Recursive Search Engine
    void StartAsyncSearch(
        const std::wstring& rootDir,
        const SearchOptions& opts,
        bool showHidden,
        bool showExtensions,
        Lang lang);
    void CancelAsyncSearch();
    bool IsSearchRunning() const;
    void SyncSearchResults(std::vector<FileEntry>& outResults, SearchProgressInfo& outProgress);

    // File-type icons. Asking Windows for a type's icon reads the registry and can take several milliseconds,
    // so a type seen for the first time is looked up on a worker thread: its files are listed with a generic
    // icon at first, and WM_APP_EXT_ICONS_READY tells the window when the right icons are known. The window
    // then calls RefreshIconIndices on the listings it holds (true if an entry changed).
    bool RefreshIconIndices(std::vector<FileEntry>& entries) const;
    void AcknowledgeIconNotification() { m_extIconNotifyPending.store(false); }
    // For the self-tests: waits until every type asked for so far has its icon (false on timeout), and
    // whether a type's icon has been looked up in this process
    bool WaitUntilIconsResolved(unsigned int timeoutMs);
    static bool IsTypeIconKnown(const std::wstring& extLower);

    // Clipboard operations (compatible with Windows Explorer CF_HDROP)
    static bool CopyFilesToClipboard(HWND hwnd, const std::vector<std::wstring>& paths, bool isCut);
    static bool ReadFilesFromClipboard(HWND hwnd, std::vector<std::wstring>& outPaths, bool& outIsMove);
    static bool CopyTextToClipboard(HWND hwnd, const std::wstring& text);
    // The data object Windows Explorer puts on a file drag (CF_HDROP, shell ID list, file names...), for a drag out
    // of the window. Paths may come from different folders. Caller releases it; nullptr when no path parses.
    static IDataObject* CreateShellDataObject(const std::vector<std::wstring>& paths);
    // Windows' own "Compressed (zipped) folder" (zipfldr.dll, what Send to in Windows Explorer runs): "<name>.zip" next
    // to the items, any number of them, with Windows' progress window. False when it could not be started (always on
    // Linux). Runs on in the background: the window's message loop must keep going.
    static bool CompressWithWindowsZip(const std::vector<std::wstring>& paths);
    // Hands the items to a SendTo entry (a shortcut, a program, "Adresat poczty", "Dokumenty", Bluetooth...) through
    // its own drop handler, as Windows Explorer's Send to menu does: all of them at once, copied or linked, never
    // moved. False when the entry has no such handler or refused them (always on Linux).
    static bool DropOnShellItem(const std::wstring& itemPath, const std::vector<std::wstring>& paths);
    // Whether a mail program that takes attachments through MAPI is set (Outlook, Thunderbird...)
    static bool HasMapiMailClient();
    // A new message of that mail program with the files attached; false without one
    static bool SendToMailRecipient(const std::vector<std::wstring>& paths);

    // File management operations
    static std::wstring ResolveAddressInput(std::wstring_view rawInput, const std::wstring& currentDir = L"");
    // infoPath: where the bytes came from. On Linux it says which trash they belong to, which a relative Path= of a
    // drive's own trash needs (without it the home trash is assumed).
    static bool ParseRecycleBinInfoBytes(const std::vector<uint8_t>& raw, RecycleBinRecord& outRecord, const std::wstring& infoPath = L"");
    static bool GetRecycleBinCompanionInfoPath(const std::wstring& dataPath, std::wstring& outInfoPath);
    static bool RestoreRecycleBinItem(const std::wstring& dataPath, Lang lang, std::wstring& outRestoredPath, DWORD* outError = nullptr);
    static bool DeleteRecycleBinItemPermanently(const std::wstring& dataPath, DWORD* outError = nullptr);
    // Takes a file's entry out of the Recycle Bin when keptPath is another name of the same file (a hard link):
    // only the bin's name and its companion ($I... / .trashinfo) go, the data stays under keptPath
    static bool DropRecycleBinNameOf(const std::wstring& dataPath, const std::wstring& keptPath);
    static bool CreateNewFolder(const std::wstring& parentDir, const std::wstring& baseName, std::wstring& outCreatedPath);
    static bool RenameFileOrFolder(const std::wstring& oldPath, const std::wstring& newName, std::wstring& outNewPath, DWORD* outError = nullptr);
    static void MergeDirectoryContents(const std::wstring& srcDir, const std::wstring& dstDir, std::atomic<int>* progressCounter, MergeFolderResult& outResult);
    static void OpenFileOrProperties(HWND hwnd, const std::wstring& path, bool propertiesOnly = false);
    static void OpenInClassicExplorer(const std::wstring& path, bool selectItem);
    static void OpenTerminalInFolder(const std::wstring& dirPath);
    // A console typed in the address bar, as Windows Explorer takes it (forum #58): "cmd", "powershell", "pwsh", "wt",
    // "wsl" or "bash" - any case, ".exe" or not, optionally with arguments ("cmd /k dir") - starts that program in the
    // open folder. On Linux these names and "terminal", "sh", "zsh", "fish" open the terminal there. False for
    // anything else, which is then an address. The caller still prefers a folder of that name.
    struct AddressCommand {
        std::wstring program;   // Windows: "cmd.exe" ...; Linux: the typed name
        std::wstring args;      // what followed the name, trimmed
    };
    static bool ParseAddressCommand(std::wstring_view input, AddressCommand& out);
    // Starts it with dir as its working directory; false when it could not be started
    static bool RunAddressCommand(HWND hwnd, const AddressCommand& cmd, const std::wstring& dir);

    // Regex search (SearchOptions::useRegex): whether the pattern compiles (error: the library's reason), and
    // whether it is found in a name as the search matches it
    static bool IsValidSearchRegex(const std::wstring& pattern, bool caseSensitive, std::wstring* error = nullptr);
    static bool SearchRegexMatches(const std::wstring& pattern, bool caseSensitive, const std::wstring& name);

    // Format helpers
    static std::wstring FormatSizeKB(uint64_t bytes);
    static std::wstring FormatSizeDetailed(uint64_t bytes);

    // Linux: mounts the file system on a device such as "/dev/sdb1" the way the desktop does it, through udisks2
    // (udisksctl; it lets a logged-in user mount pluggable media without a password) or GVfs (gio). Waits for
    // the tool, so it is for a worker thread. outError is the tool's message, or "NO_TOOL" when neither exists.
    static bool MountVolume(const std::wstring& devNode, std::wstring& outMountPoint, std::wstring& outError);
    // Linux: the volumes that are listed as "not mounted" right now, as one text, for noticing a stick that was
    // plugged in or pulled out (the mount table does not change then). Empty on Windows.
    static std::wstring UnmountedVolumesSignature();
    static std::wstring FormatFileTime(const FILETIME& ft);

private:
    static bool DeletePathPermanently(const std::wstring& path, std::vector<DeleteFailure>* failures = nullptr);
    static std::wstring GetUndoStagingDirForPath(const std::wstring& path);
    void CleanupAllUndoStaging();

    struct ExtTypeInfo {
        std::wstring typeName;
        int sysIconIndex = -1;
        bool iconPending = false;       // generic icon for now; the worker is looking the real one up
    };

    // A copy, taken under the lock: the icon worker updates the cached entries while listings are made
    ExtTypeInfo GetExtensionInfo(const std::wstring& extLower, bool isDir, Lang lang);

    HWND m_notifyHwnd = nullptr;
    std::mutex m_extMutex;
    std::unordered_map<std::wstring, ExtTypeInfo> m_extCache;
    int m_folderIconIndex = -1;

    std::atomic<bool> m_running{ false };
    std::atomic<DWORD> m_lastEnumerateError{ 0 };   // see LastEnumerateError

    // Items a delete job is working on (hidden from listings until the job reports back)
    mutable std::mutex m_deleteStateMutex;
    std::unordered_set<std::wstring> m_pendingDeleteKeys;
    // What EndDelete needs of each item a delete job works on: the bytes it takes from the folders above it (a
    // file's, read before it goes; kRemovedFolder for a folder, whose known size is used), and the folder sizes
    // that were known when the job began: the item's own and those of every folder above it, shared by the items
    // of one job. A size that is not the same any more was worked out while the job ran, maybe with the item partly
    // or wholly gone already: the item is not taken off it, it is forgotten and worked out again.
    static constexpr uint64_t kRemovedFolder = UINT64_MAX;
    static constexpr uint64_t kBytesUnknown = UINT64_MAX - 1;
    using SizesAtStart = std::unordered_map<std::wstring, uint64_t>;
    struct SizeChange {
        std::wstring key;
        uint64_t bytes = kRemovedFolder;
        std::shared_ptr<SizesAtStart> sizesAtStart;     // looked at and changed under m_sizeMutex only
    };
    std::unordered_map<std::wstring, SizeChange> m_pendingDeleteSizes;
    // See EndDelete. Each item's bytes are those a removed file took, kRemovedFolder for a removed folder (its
    // known size is taken off, and all that is known about it and inside it goes), or kBytesUnknown for something
    // that came or went with no known size (Ctrl+Z brought it back): the sizes above it are forgotten. A size is
    // taken off only where it is still what it was when the job began (sizesAtStart). True when some size was
    // forgotten.
    bool AdjustKnownSizesAbove(const std::vector<SizeChange>& items);

    // Undo stack for Ctrl+Z, and this session's own folder (with its lock file) in each staging folder it uses
    struct UndoSession {
        std::wstring dir;
        HANDLE lock = INVALID_HANDLE_VALUE;
    };
    std::wstring EnsureUndoSessionDir(const std::wstring& stagingRoot);
    void QueueUndoSweep(const std::wstring& stagingRoot);
    void UndoSweepWorkerLoop();

    std::mutex m_undoMutex;
    std::vector<UndoDeleteBatch> m_undoStack;
    std::unordered_map<std::wstring, UndoSession> m_undoSessions;      // by staging folder
    std::unordered_set<std::wstring> m_undoSweepRequested;             // staging folders already queued in this run
    std::deque<std::wstring> m_undoSweepQueue;
    std::condition_variable m_undoSweepCv;
    std::thread m_undoSweepThread;

    // Folder Size Hash Table + Background Worker Pool
    void FolderSizeWorkerLoop();
    uint64_t ComputeFolderSizeRecursive(const std::wstring& dirPath, int depth, const std::atomic<bool>& stop, bool& outAborted);

    mutable std::mutex m_sizeMutex;
    std::condition_variable m_sizeCv;
    std::vector<std::thread> m_sizeThreads;
    std::deque<FolderSizeTask> m_sizeQueue;
    std::unordered_map<std::wstring, uint64_t> m_folderSizeCache;   // Hash table: normKey -> recursive bytes
    std::unordered_map<std::wstring, std::vector<TreemapChildNode>> m_folderChildrenCache; // normKey -> top child blocks
    // Folders being scanned or waiting for it
    struct SizeScan {
        std::shared_ptr<std::atomic<bool>> stop;    // the stop mark of the folder's scan (FolderSizeTask::stop)
        bool running = false;                       // a worker has taken it from the queue
    };
    std::unordered_map<std::wstring, SizeScan> m_folderSizeInFlight;
    uint64_t m_folderScansQueued = 0;                               // see FolderScansQueued
    std::wstring m_currentScanSample;                               // Live subfolder path currently being scanned
    std::atomic<uint64_t> m_lastPartialNotifyTick{ 0 };
    std::atomic<int> m_activeSizeWorkers{ 0 };
    std::atomic<bool> m_sizeNotifyPending{ false };                 // a WM_APP_FOLDER_SIZE_UPDATED of the workers waits to be handled
    std::atomic<bool> m_folderSizesChanged{ false };                // see TakeFolderSizesChanged

    // File-type icons looked up on a worker thread (see RefreshIconIndices)
    void QueueExtIconLookup(const std::wstring& extLower);
    void ExtIconWorkerLoop();
    std::mutex m_extIconMutex;                          // guards the four members below
    std::condition_variable m_extIconCv;
    std::deque<std::wstring> m_extIconQueue;
    std::unordered_set<std::wstring> m_extIconQueued;
    bool m_extIconBusy = false;
    std::thread m_extIconThread;
    std::atomic<bool> m_extIconNotifyPending{ false };
    int m_genericIconIndex = 0;                         // the icon of a file whose type has none of its own

    // Non-blocking Network Drive online/offline state cache.
    // Kept in a block that the probe threads share with the engine. Asking a drive that is offline can take
    // half a minute, and the engine may be gone by the time the answer arrives; a thread that only knew the
    // engine's address would then write into freed memory. This way the thread keeps the block alive.
    struct NetDriveInfo {
        bool probed = false;
        bool online = false;
        uint64_t totalBytes = 0;
        uint64_t freeBytes = 0;
        bool running = false;           // a probe thread is asking the drive now
        ULONGLONG tick = 0;             // when the last answer came (asked again after a while)
    };
    struct NetDriveState {
        std::mutex mutex;
        std::unordered_map<wchar_t, NetDriveInfo> drives;
#ifndef _WIN32
        std::unordered_map<std::wstring, NetDriveInfo> mounts;   // Linux network and FUSE mounts, by mount point
#endif
        std::atomic<bool> wanted{ true };       // false once the engine has no use for the answers any more
    };
    void ProbeNetworkDriveAsync(wchar_t driveLetter);
#ifndef _WIN32
    // Linux: the size of a network or FUSE mount is asked on a probe thread of its own (statvfs waits as long
    // as the server does not answer) and kept in m_net->mounts; the view is told with
    // WM_APP_FOLDER_SIZE_UPDATED. GetProbedMountSize gives the last answer, false while there is none yet.
    void ProbeLinuxMountAsync(const std::wstring& mountPoint);
    bool GetProbedMountSize(const std::wstring& mountPoint, uint64_t& outTotal, uint64_t& outFree, bool& outOnline) const;
#endif
    std::shared_ptr<NetDriveState> m_net = std::make_shared<NetDriveState>();

    // Async Recursive Search Worker
    void SearchWorkerLoop();
    std::thread m_searchThread;
    mutable std::mutex m_searchMutex;
    std::condition_variable m_searchCv;
    std::wstring m_searchRootDir;
    SearchOptions m_searchOpts;
    bool m_searchShowHidden = true;
    bool m_searchShowExtensions = true;
    Lang m_searchLang = Lang::PL;
    bool m_hasPendingSearchJob = false;
    std::atomic<uint64_t> m_searchGeneration{ 1 };
    std::atomic<bool> m_searchRunning{ false };
    std::atomic<bool> m_searchNotifyPending{ false };
    std::vector<FileEntry> m_searchAccumResults;
    SearchProgressInfo m_searchProgress;

    // Live Directory Watcher Worker
    void DirWatcherWorkerLoop();
    // Whether the window is ready for the next WM_APP_DIR_CHANGED (see DirChangeHandled), and the posting of it
    bool WindowTakesDirChange(uint64_t nowTick) const;
    void PostDirChanged();
    std::atomic<int> m_dirChangesWaiting{ 0 };          // posted, and the window has not said yet that it dealt with them
    std::atomic<uint64_t> m_dirChangePostedTick{ 0 };   // when the last one was posted
    std::atomic<uint64_t> m_dirChangeNotBefore{ 0 };    // the end of the pause after the window's last refresh
    std::thread m_watcherThread;
    mutable std::mutex m_watcherMutex;
    std::condition_variable m_watcherCv;
    std::wstring m_watchedDir;
    std::atomic<uint64_t> m_watcherGeneration{ 0 };
    HANDLE m_watcherWakeEvent = nullptr;
};

#ifndef _WIN32
// Linux: the mount table, for the drive list and for the folder walkers below (FileEngine.cpp)
namespace LinuxMounts {

struct Mount {
    std::string mountPoint;     // as /proc/self/mountinfo spells it, its "\040"-style escapes decoded
    std::string fsType;
    std::string source;         // the device or share, such as "/dev/sda1" or "server:/export"
    uint64_t device = 0;        // the st_dev of what is mounted there
};

// The current mount table, read again when the copy at hand is more than a second old. Reading it never
// waits for a mounted file system.
std::shared_ptr<const std::vector<Mount>> Current();

// Network file systems, and FUSE file systems ("fuse.*"), whose server may take long to answer or never do
bool IsNetworkFsType(const std::string& fsType);

// The mount whose device is `device` (the one mounted last when there are several), or nullptr
const Mount* FindByDevice(const std::vector<Mount>& mounts, uint64_t device);

} // namespace LinuxMounts

// Linux: tells, while a folder tree is walked without following links, which of its folders is the root of
// another mount: another file system (its device differs from the tree's) or a bind mount of a folder of the
// same one (listed in the mount table). The walkers that delete, move, copy, measure or back up a tree treat
// such a folder as a leaf and never enter it, so nothing on a USB disk or a network share mounted inside the
// tree is touched.
class MountFence {
public:
    explicit MountFence(const std::wstring& rootDir);

    // Whether the folder `childPath`, found in the tree, is the root of another mount. A folder that cannot
    // be checked counts as one, so that it is not entered; outCannotTell says when that was the reason.
    bool IsMountRoot(const std::wstring& childPath, bool* outCannotTell = nullptr) const;
    // Whether the tree's root itself is a folder and not a link to one
    bool RootIsRealFolder() const { return m_rootIsFolder; }

    // Whether `path` itself is a mount point (a link never is: removing it removes only the link)
    static bool IsMountPoint(const std::wstring& path);

private:
    std::string m_rootNative;   // the root as the walk spells it
    std::string m_rootReal;     // the same with every link resolved, as the mount table spells paths
    uint64_t m_rootDevice = 0;
    bool m_rootKnown = false;
    bool m_rootIsFolder = false;
    std::unordered_set<std::string> m_mountsBelow;   // mount points inside the tree, by their real path
};
#endif

} // namespace Explorer2
