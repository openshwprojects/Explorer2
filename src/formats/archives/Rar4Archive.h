#pragma once
// Rar4Archive.h - RAR 1.5 to 4.x ('Rar!\x1A\x07\x00'): block headers, packed UTF-16 names, and files stored or packed by RAR 2.0 or newer.
// The archive may be in several parts.
#include "../common/ArchiveFormatCommon.h"
#include "Rar4Unpack.h"
#include "RarVolumes.h"
#include "SolidProgress.h"

namespace Explorer2::Formats {

namespace DetailRar4 {

// Official RAR 3.x/4.x packed Unicode filename decoder (LHD_UNICODE = 0x0200, UnRAR encname.cpp)
inline std::wstring DecodeRar4UnicodeName(const uint8_t* nameBuf, size_t nameLen) {
    if (!nameBuf || nameLen == 0) return {};
    size_t zeroPos = 0;
    while (zeroPos < nameLen && nameBuf[zeroPos] != 0u) ++zeroPos;

    // No NUL separator: a name in UTF-8
    if (zeroPos >= nameLen || zeroPos + 1 >= nameLen) {
        return PathUtils::Utf8ToWide(std::string(reinterpret_cast<const char*>(nameBuf), zeroPos));
    }

    size_t encPos = zeroPos + 1u;
    const uint8_t highByte = nameBuf[encPos++];
    uint8_t flagBits = 0;
    int flags = 0;
    size_t namePos = 0;

    std::vector<uint8_t> u16Le;
    u16Le.reserve(nameLen * 2u);
    auto pushU16 = [&](uint16_t ch) {
        u16Le.push_back(static_cast<uint8_t>(ch & 0xFFu));
        u16Le.push_back(static_cast<uint8_t>((ch >> 8u) & 0xFFu));
    };

    while (encPos < nameLen && u16Le.size() < 8192u) {
        if (flags == 0) {
            flagBits = nameBuf[encPos++];
            flags = 8;
        }
        switch ((flagBits >> 6u) & 3u) {
        case 0: {
            if (encPos >= nameLen) { flags = 0; encPos = nameLen; break; }
            const uint16_t ch = nameBuf[encPos++];
            if (ch == 0u) { encPos = nameLen; break; }
            pushU16(ch);
            ++namePos;
            break;
        }
        case 1: {
            if (encPos >= nameLen) { flags = 0; encPos = nameLen; break; }
            const uint16_t ch = static_cast<uint16_t>(nameBuf[encPos++]) | (static_cast<uint16_t>(highByte) << 8u);
            if (ch == 0u) { encPos = nameLen; break; }
            pushU16(ch);
            ++namePos;
            break;
        }
        case 2: {
            if (nameLen - encPos < 2u) { flags = 0; encPos = nameLen; break; }
            const uint16_t ch = static_cast<uint16_t>(nameBuf[encPos]) |
                                (static_cast<uint16_t>(nameBuf[encPos + 1u]) << 8u);
            encPos += 2u;
            if (ch == 0u) { encPos = nameLen; break; }
            pushU16(ch);
            ++namePos;
            break;
        }
        case 3: {
            if (encPos >= nameLen) { flags = 0; encPos = nameLen; break; }
            const uint8_t length = nameBuf[encPos++];
            if ((length & 0x80u) != 0u) {
                if (encPos >= nameLen) { flags = 0; encPos = nameLen; break; }
                const uint8_t correction = nameBuf[encPos++];
                size_t count = static_cast<size_t>(length & 0x7Fu) + 2u;
                while (count-- > 0u && namePos < zeroPos && u16Le.size() < 8192u) {
                    const uint8_t low = static_cast<uint8_t>(nameBuf[namePos++] + correction);
                    pushU16(static_cast<uint16_t>(low) | (static_cast<uint16_t>(highByte) << 8u));
                }
            } else {
                size_t count = static_cast<size_t>(length) + 2u;
                while (count-- > 0u && namePos < zeroPos && u16Le.size() < 8192u) {
                    pushU16(static_cast<uint16_t>(nameBuf[namePos++]));
                }
            }
            break;
        }
        }
        flagBits = static_cast<uint8_t>(flagBits << 2u);
        flags -= 2;
    }

    if (u16Le.empty()) {
        return PathUtils::Utf8ToWide(std::string(reinterpret_cast<const char*>(nameBuf), zeroPos));
    }
    return ReaderText::DecodeUtf16Span(u16Le.data(), u16Le.size() / 2u, false);
}

struct FileBlock {
    ArchiveItemEntry item;
    uint8_t method = 0x30;  // 0x30 = stored, up to 0x35 = best
    uint8_t version = 0;    // needed to unpack: 15, 20, 26, 29, 36
    bool solid = false;     // goes on from the file before
    bool encrypted = false;
    bool splitBefore = false;   // goes on from the part before
    bool splitAfter = false;    // goes on in the next part
    RarPacked packed;

    // Only the last piece has the checksum of the whole file
    void TakeEnd(const FileBlock& end) {
        item.crc32 = end.item.crc32;
        item.compressedSize += end.item.compressedSize;
    }
};

// False only for an archive with encrypted headers. `more`: another part follows this one
inline bool ListPart(const uint8_t* data, size_t size, std::vector<FileBlock>& files, bool& more) {
    more = false;
    if (!data || size < 14 || std::memcmp(data, "Rar!\x1A\x07\x00", 7) != 0) return true;
    size_t pos = 7;
    while (size - pos >= 7u) {
        const uint8_t  headType  = data[pos + 2];
        const uint16_t headFlags = ByteIO::RdU16LE(data + pos + 3);
        const uint16_t headSize  = ByteIO::RdU16LE(data + pos + 5);
        if (headSize < 7u || headSize > size - pos) break;

        // Reject -hp header-encrypted RAR4 archives (MAIN_HEAD 0x73 with MHD_PASSWORD = 0x0080)
        if (headType == 0x73u && (headFlags & 0x0080u) != 0u) {
            files.clear();
            return false;
        }

        uint64_t addSize = 0;
        if ((headFlags & 0x8000u) != 0u || headType == 0x74u) {
            if (headSize >= 11u) {
                addSize = ByteIO::RdU32LE(data + pos + 7);
            } else {
                break;
            }
        }

        if (headType == 0x74u) {
            if (headSize < 32u) break;
            uint32_t packLow = ByteIO::RdU32LE(data + pos + 7);
            uint32_t unpLow  = ByteIO::RdU32LE(data + pos + 11);
            uint32_t fileCrc = ByteIO::RdU32LE(data + pos + 16);
            uint32_t ftime   = ByteIO::RdU32LE(data + pos + 20);
            const uint8_t host = data[pos + 15];
            uint8_t  method  = data[pos + 25];
            uint16_t nameLen = ByteIO::RdU16LE(data + pos + 26);
            uint32_t attr    = ByteIO::RdU32LE(data + pos + 28);

            size_t nameOff = pos + 32u;
            const size_t hdrEnd = pos + headSize;
            uint64_t packHigh = 0, unpHigh = 0;
            if ((headFlags & 0x0100u) != 0u) {
                if (hdrEnd - nameOff < 8u) break;
                packHigh = ByteIO::RdU32LE(data + nameOff);
                unpHigh  = ByteIO::RdU32LE(data + nameOff + 4);
                nameOff += 8u;
            }
            const uint64_t packSize = (packHigh << 32u) | packLow;
            const uint64_t unpSize  = (unpHigh << 32u) | unpLow;
            addSize = packSize;

            if (addSize > size - hdrEnd) break;

            if (nameLen > 0u && nameLen <= hdrEnd - nameOff) {
                std::wstring decodedName;
                if ((headFlags & 0x0200u) != 0u) {
                    decodedName = DetailRar4::DecodeRar4UnicodeName(data + nameOff, nameLen);
                } else {
                    size_t asciiLen = 0;
                    while (asciiLen < nameLen && data[nameOff + asciiLen] != 0u) ++asciiLen;
                    const std::string narrow(reinterpret_cast<const char*>(data + nameOff), asciiLen);
                    decodedName = host == 3u ? PathUtils::Utf8ToWide(narrow) : PathUtils::OemNameToWide(narrow); // 3 = Unix
                }

                std::wstring normPath = ArchivePath::Normalize(decodedName);
                if (!normPath.empty()) {
                    FileBlock file;
                    file.method    = method;
                    file.version   = data[pos + 24];
                    file.solid     = (headFlags & 0x0010u) != 0u;
                    file.encrypted = (headFlags & 0x0004u) != 0u;
                    file.splitBefore = (headFlags & 0x0001u) != 0u;
                    file.splitAfter  = (headFlags & 0x0002u) != 0u;
                    file.packed.first = { data + hdrEnd, static_cast<size_t>(packSize) };
                    ArchiveItemEntry& item = file.item;
                    item.pathInArchive     = normPath;
                    item.name              = ArchivePath::BaseName(normPath);
                    item.uncompressedSize  = unpSize;
                    item.compressedSize    = packSize;
                    item.crc32             = fileCrc;
                    item.dosTime           = static_cast<uint16_t>(ftime & 0xFFFFu);
                    item.dosDate           = static_cast<uint16_t>((ftime >> 16u) & 0xFFFFu);
                    item.isDirectory       = ((headFlags & 0x00E0u) == 0x00E0u) || (host < 3u && (attr & 0x10u) != 0u); // from 3 on, 10h is a Unix permission
                    item.rawDataOffset     = hdrEnd;
                    item.compressionMethod = file.encrypted ? 99u : method;
                    files.push_back(std::move(file));
                }
            }
        } else if (headType == 0x7Bu) { // ENDARC_HEAD
            more = (headFlags & 0x0001u) != 0u;
            break;
        }

        if (addSize > size - pos - headSize) break;
        pos += headSize + static_cast<size_t>(addSize);
    }
    if (!files.empty() && files.back().splitAfter) more = true;     // RAR 2 wrote no end block
    return true;
}

inline bool ListFiles(std::span<const RarBytes> parts, std::vector<FileBlock>& files, bool& more) {
    files.clear();
    for (const RarBytes& part : parts) {
        std::vector<FileBlock> found;
        if (!ListPart(part.data, part.size, found, more)) {
            files.clear();
            return false;
        }
        AppendRarPart(files, std::move(found));
    }
    return true;
}

} // namespace DetailRar4

inline bool ParseRar4Headers(std::span<const RarBytes> parts, ArchiveSummaryInfo& outInfo, bool& more) {
    std::vector<DetailRar4::FileBlock> files;
    if (!DetailRar4::ListFiles(parts, files, more)) return false;
    outInfo.formatName = L"RAR4";
    for (DetailRar4::FileBlock& f : files) outInfo.entries.push_back(std::move(f.item));
    outInfo.valid = !outInfo.entries.empty();
    return outInfo.valid;
}

inline bool ExtractRar4EntryInProcess(const std::wstring& archivePath, std::span<const RarBytes> parts, const std::wstring& normTarget,
                                      std::vector<uint8_t>& outBytes) {
    using namespace DetailRar4;
    constexpr uint64_t kMaxOut = 128u * 1024u * 1024u; // as for RAR5 and 7z
    outBytes.clear();
    std::vector<FileBlock> files;
    bool more = false;
    if (!ListFiles(parts, files, more)) return false;
    size_t size = 0;
    for (const RarBytes& part : parts) size += part.size;
    const std::wstring want = ArchivePath::Normalize(normTarget);
    size_t hit = 0;
    while (hit < files.size() && (files[hit].item.isDirectory || _wcsicmp(files[hit].item.pathInArchive.c_str(), want.c_str()) != 0)) ++hit;
    if (hit == files.size()) return false;

    const FileBlock& target = files[hit];
    if (target.encrypted || target.splitBefore || target.splitAfter || target.item.uncompressedSize > kMaxOut) return false;
    if (target.item.uncompressedSize == 0u) return true;
    std::vector<uint8_t> joined;
    auto sound = [&] {
        if (Checksum::Crc32(outBytes.data(), outBytes.size()) == target.item.crc32) return true;
        outBytes.clear();
        return false;
    };
    if (target.method == 0x30u) {
        if (target.item.uncompressedSize != target.item.compressedSize) return false;
        const RarBytes stored = target.packed.Joined(joined);
        outBytes.assign(stored.data, stored.data + stored.size);
        return sound();
    }

    // A solid file needs all packed files before it, back to the first one that is not solid
    auto packed = [&](const FileBlock& f) { return !f.item.isDirectory && f.method != 0x30u && f.item.compressedSize != 0u; };
    size_t first = hit;
    for (size_t i = hit; files[first].solid && i-- > 0u;) {
        if (packed(files[i])) first = i;
    }
    auto progress = SolidProgress<Unpacker>::Take(archivePath, size, first, hit);
    auto unpackFrom = [&](size_t from) {
        for (size_t i = from; i <= hit; ++i) {
            const FileBlock& f = files[i];
            if (i != hit && !packed(f)) continue;
            if (f.encrypted || f.splitBefore || f.splitAfter || (f.version != 20u && f.version != 26u && f.version != 29u && f.version != 36u)) return false;
            const RarBytes bytes = f.packed.Joined(joined);
            if (!progress.unpacker->Unpack(bytes.data, bytes.size, f.item.uncompressedSize, f.version, f.solid, i == hit ? &outBytes : nullptr)) {
                outBytes.clear();
                return false;
            }
        }
        return sound();
    };
    // Goes on from the last extraction, or starts over if the archive has been replaced since
    if (!progress.unpacker || !unpackFrom(progress.next)) {
        progress.unpacker = std::make_unique<Unpacker>();
        if (!unpackFrom(first)) return false;
    }

    size_t after = hit + 1u;
    while (after < files.size() && !packed(files[after])) ++after;
    if (after < files.size() && files[after].solid && progress.unpacker->ModelMemory() <= 64u * 1024u * 1024u) {
        progress.next = after;
        progress.Keep(archivePath, size);
    }
    return true;
}

} // namespace Explorer2::Formats
