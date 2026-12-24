#pragma once
// PrefixedFileStream.h — a read-only COM stream that serves bytes held in memory and, after them, a file on disk.
// The player uses it to hand Media Foundation an FLV file as an MP4 file: the MP4 header is made in memory
// (FlvAsMp4.h), the media bytes stay in the file. The file is opened so that others may still read, write, rename
// and delete it.
#ifdef _WIN32
#include <windows.h>
#include <objidl.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace Explorer2 {

class PrefixedFileStream final : public IStream {
public:
    // nullptr when the file cannot be opened. The caller owns the one reference of the returned stream.
    static PrefixedFileStream* Create(std::vector<uint8_t> prefix, const std::wstring& path) {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (file == INVALID_HANDLE_VALUE) return nullptr;
        LARGE_INTEGER size = {};
        GetFileSizeEx(file, &size);
        return new PrefixedFileStream(std::move(prefix), file, static_cast<uint64_t>(size.QuadPart));
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ISequentialStream) || riid == __uuidof(IStream)) {
            *ppv = static_cast<IStream*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_refs); }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG left = InterlockedDecrement(&m_refs);
        if (left == 0) delete this;
        return left;
    }

    STDMETHODIMP Read(void* into, ULONG count, ULONG* outRead) override {
        if (!into) return STG_E_INVALIDPOINTER;
        std::lock_guard<std::mutex> lock(m_mutex);
        ULONG done = 0;
        auto* dest = static_cast<uint8_t*>(into);
        while (done < count && m_pos < TotalSize()) {
            if (m_pos < m_prefix.size()) {
                const ULONG part = static_cast<ULONG>(std::min<uint64_t>(count - done, m_prefix.size() - m_pos));
                std::memcpy(dest + done, m_prefix.data() + m_pos, part);
                done += part;
                m_pos += part;
                continue;
            }
            LARGE_INTEGER at;
            at.QuadPart = static_cast<LONGLONG>(m_pos - m_prefix.size());
            DWORD got = 0;
            if (!SetFilePointerEx(m_file, at, nullptr, FILE_BEGIN) || !ReadFile(m_file, dest + done, count - done, &got, nullptr) || got == 0) break;
            done += got;
            m_pos += got;
        }
        if (outRead) *outRead = done;
        return done == count ? S_OK : S_FALSE;
    }
    STDMETHODIMP Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* outPos) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        int64_t base = 0;
        if (origin == STREAM_SEEK_CUR) base = static_cast<int64_t>(m_pos);
        else if (origin == STREAM_SEEK_END) base = static_cast<int64_t>(TotalSize());
        else if (origin != STREAM_SEEK_SET) return STG_E_INVALIDFUNCTION;
        const int64_t target = base + move.QuadPart;
        if (target < 0) return STG_E_INVALIDFUNCTION;
        m_pos = static_cast<uint64_t>(target);
        if (outPos) outPos->QuadPart = m_pos;
        return S_OK;
    }
    STDMETHODIMP Stat(STATSTG* stat, DWORD) override {
        if (!stat) return STG_E_INVALIDPOINTER;
        *stat = STATSTG{};
        stat->type = STGTY_STREAM;
        stat->cbSize.QuadPart = TotalSize();
        stat->grfMode = STGM_READ;
        return S_OK;
    }

    // A stream to read from, and nothing else
    STDMETHODIMP Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    STDMETHODIMP Commit(DWORD) override { return S_OK; }
    STDMETHODIMP Revert() override { return E_NOTIMPL; }
    STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    STDMETHODIMP Clone(IStream**) override { return E_NOTIMPL; }

private:
    PrefixedFileStream(std::vector<uint8_t> prefix, HANDLE file, uint64_t fileSize)
        : m_prefix(std::move(prefix)), m_file(file), m_fileSize(fileSize) {}
    ~PrefixedFileStream() { CloseHandle(m_file); }
    uint64_t TotalSize() const { return m_prefix.size() + m_fileSize; }

    ULONG m_refs = 1;
    std::mutex m_mutex;
    std::vector<uint8_t> m_prefix;
    HANDLE m_file;
    uint64_t m_fileSize;
    uint64_t m_pos = 0;
};

} // namespace Explorer2
#endif // _WIN32
