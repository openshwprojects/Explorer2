#pragma once
// DjVuFile.h — opens DjVu documents (DjVuPage.h) from disk: a book in one file, or an index file with its pages
// in files beside it

namespace Formats {
namespace DjVu {

inline bool OpenStorage(const std::wstring& path, Storage& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const std::shared_ptr<void> file(h, [](void* p) { CloseHandle(p); });
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0) return false;
    out.size = static_cast<uint64_t>(size.QuadPart);
    out.read = [file, total = out.size](uint64_t offset, size_t length, std::vector<uint8_t>& bytes) {
        bytes.clear();
        if (offset >= total) return false;
        const DWORD want = static_cast<DWORD>(std::min<uint64_t>({ length, total - offset, 0x7FFFFFFF }));
        LARGE_INTEGER at;
        at.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(file.get(), at, nullptr, FILE_BEGIN)) return false;
        bytes.resize(want);
        DWORD got = 0;
        if (!ReadFile(file.get(), bytes.data(), want, &got, nullptr)) got = 0;
        bytes.resize(got);
        return got > 0;
    };
    return true;
}

inline bool IsDjVu(const Storage& file) {
    std::vector<uint8_t> head;
    return file.read && file.read(0, 8, head) && head.size() == 8 && std::memcmp(head.data(), "AT&TFORM", 8) == 0;
}

// The pages of a book in many files lie in the folder of its index file, never anywhere else
inline Document::OpenPart PartsBeside(const std::wstring& indexPath) {
    const size_t slash = indexPath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    return [folder = indexPath.substr(0, slash + 1)](const std::string& name, Storage& out) {
        const std::wstring wide = PathUtils::Utf8ToWide(name);
        if (wide.empty() || wide[0] == L'.' || wide.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) return false;
        return OpenStorage(folder + wide, out);
    };
}

} // namespace DjVu
} // namespace Formats
