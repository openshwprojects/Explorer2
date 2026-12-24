#pragma once
// ZigbeeOtaUpdate.h — Zigbee over-the-air upgrade files (.ota, .zigbee; Zigbee document 095264: header 0x0BEEF11E and
// tagged elements), the Silicon Labs GBL images most of them carry (.gbl), and the container Sonoff/eWeLink put them in.

#include "../common/FirmwareTree.h"

namespace Explorer2::Formats {

namespace DetailZigbeeOta {

using DetailFirmware::FixedText;
using DetailFirmware::InfoText;
using DetailFirmware::Printf;

inline constexpr uint32_t kOtaMagic = 0x0BEEF11Eu;
inline constexpr uint32_t kGblHeaderTag = 0x03A617EBu;
inline constexpr uint32_t kGblEndTag = 0xFC0404FCu;

inline const char* ManufacturerName(uint16_t code) {
    switch (code) {
    case 0x100B: return "Signify (Philips Hue)";
    case 0x1021: return "Legrand";
    case 0x1049: return "Silicon Labs";
    case 0x105E: return "Schneider Electric";
    case 0x10F2: return "Ubisys";
    case 0x110C: return "Osram";
    case 0x1141: return "Telink";
    case 0x115F: return "Lumi (Aqara)";
    case 0x1166: return "Innr";
    case 0x117C: return "IKEA";
    case 0x1189: return "Ledvance";
    case 0x1286: return "Coolkit (Sonoff, eWeLink)";
    default:     return "";
    }
}

inline const char* StackName(uint16_t version) {
    switch (version) {
    case 0: return "ZigBee 2006";
    case 1: return "ZigBee 2007";
    case 2: return "ZigBee Pro";
    case 3: return "ZigBee IP";
    default: return "";
    }
}

struct OtaHeader {
    uint16_t length = 0, control = 0, manufacturer = 0, imageType = 0, stack = 0;
    uint32_t fileVersion = 0, totalSize = 0;
};

inline bool ReadHeader(const uint8_t* p, size_t n, OtaHeader& h) {
    if (n < 56u || ByteIO::RdU32LE(p) != kOtaMagic) return false;
    h.length       = ByteIO::RdU16LE(p + 6u);
    h.control      = ByteIO::RdU16LE(p + 8u);
    h.manufacturer = ByteIO::RdU16LE(p + 10u);
    h.imageType    = ByteIO::RdU16LE(p + 12u);
    h.fileVersion  = ByteIO::RdU32LE(p + 14u);
    h.stack        = ByteIO::RdU16LE(p + 18u);
    h.totalSize    = ByteIO::RdU32LE(p + 52u);
    const size_t optional = ((h.control & 1u) ? 1u : 0u) + ((h.control & 2u) ? 8u : 0u) + ((h.control & 4u) ? 4u : 0u);
    return p[5] == 1u && h.length >= 56u + optional && h.length <= n && h.totalSize >= h.length;
}

// A Gecko bootloader image: a chain of tag, length, data from the header tag to the end tag
inline bool GblLength(const uint8_t* p, size_t n, size_t& length) {
    if (n < 16u || ByteIO::RdU32LE(p) != kGblHeaderTag) return false;
    size_t at = 0;
    for (int i = 0; i < 100000 && n - at >= 8u; ++i) {
        const uint32_t tag = ByteIO::RdU32LE(p + at);
        const uint32_t len = ByteIO::RdU32LE(p + at + 4u);
        if (len > n - at - 8u) return false;
        at += 8u + len;
        if (tag == kGblEndTag) {
            length = at;
            return true;
        }
    }
    return false;
}

inline const char* GblTagName(uint32_t tag) {
    switch (tag) {
    case kGblHeaderTag: return "header";
    case 0xF40A0AF4u:   return "application-info";
    case 0xF50909F5u:   return "bootloader";
    case 0x5EA617EBu:   return "secure-element-upgrade";
    case 0xFE0101FEu:
    case 0xFD0303FDu:   return "program";
    case 0xFD0505FDu:   return "program-lz4";
    case 0xFD0707FDu:   return "program-lzma";
    case 0xF60808F6u:   return "metadata";
    case 0xFA0606FAu:   return "encryption-init";
    case 0xF90707F9u:   return "encrypted-data";
    case 0xF70A0AF7u:   return "signature";
    case 0xF30B0BF3u:   return "certificate";
    case kGblEndTag:    return "end";
    default:            return "";
    }
}

inline void AddGbl(const uint8_t* p, size_t length, const std::wstring& folder, FirmwareTree& tree, InfoText& info) {
    info.Gap();
    info.Line("Silicon Labs GBL image");
    size_t at = 0;
    for (int i = 0; length - at >= 8u; ++i) {
        const uint32_t tag = ByteIO::RdU32LE(p + at);
        const uint32_t len = ByteIO::RdU32LE(p + at + 4u);
        const uint8_t* body = p + at + 8u;
        uint32_t partLen = len;
        std::string name = GblTagName(tag);
        if (name.empty()) name = Printf("tag-%08X", tag);
        std::string note = Printf("%u bytes", len);
        if (tag == kGblHeaderTag && len >= 8u) {
            const uint32_t type = ByteIO::RdU32LE(body + 4u);
            note = Printf("version 0x%08X, ", ByteIO::RdU32LE(body)) +
                   (type == 0u ? "plain" : (type & 1u) ? "encrypted" : "") + ((type & 0x100u) ? (type & 1u ? ", signed" : "signed") : "");
        } else if (tag == 0xF40A0AF4u && len >= 12u) {
            note = Printf("type 0x%X, version 0x%08X (%u), capabilities 0x%X", ByteIO::RdU32LE(body), ByteIO::RdU32LE(body + 4u),
                          ByteIO::RdU32LE(body + 4u), ByteIO::RdU32LE(body + 8u));
        } else if ((tag == 0xF50909F5u || tag == 0xFE0101FEu || tag == 0xFD0303FDu || tag == 0xFD0505FDu || tag == 0xFD0707FDu) && len >= 4u) {
            // The bootloader's tag starts with its version, then the address
            const uint32_t skip = tag == 0xF50909F5u && len >= 8u ? 8u : 4u;
            const uint32_t address = ByteIO::RdU32LE(body + skip - 4u);
            name += Printf("-%08X", address);
            note = Printf("%u bytes for address 0x%08X", len - skip, address);
            body += skip;
            partLen -= skip;
        }
        if (partLen > 0u && tag != kGblEndTag) {
            tree.AddPart(folder + PathUtils::Utf8ToWide(Printf("%02d-", i) + name + ".bin"), body, partLen);
        }
        info.Row("  " + name, note);
        at += 8u + len;
    }
}

// IKEA signs its files: "NGIS", a header, then the upgrade file as it is, then the signature
inline size_t IkeaOtaOffset(const uint8_t* p, size_t n) {
    if (n < 64u || std::memcmp(p, "NGIS", 4) != 0) return 0u;
    for (size_t at = 4u; at < std::min<size_t>(n - 56u, 4096u); ++at) {
        OtaHeader h;
        if (ReadHeader(p + at, n - at, h)) return at;
    }
    return 0u;
}

inline const wchar_t* ElementName(uint16_t tag) {
    switch (tag) {
    case 0: return L"upgrade-image";
    case 1: return L"signature";
    case 2: return L"signing-certificate";
    case 3: return L"integrity-code";
    case 4: return L"picture-data";
    default: return L"";
    }
}

// One upgrade file; `folder` is empty or ends in a slash
inline bool AddOta(const uint8_t* p, size_t n, const std::wstring& folder, FirmwareTree& tree, std::wstring& title) {
    OtaHeader h;
    if (!ReadHeader(p, n, h)) return false;
    const size_t end = std::min<size_t>(n, h.totalSize);
    // The elements fill the rest of the file. Telink's encrypted updates have two more bytes, which belong to no element.
    size_t at = h.length;
    size_t elements = 0;
    while (at < end && end - at >= 6u) {
        const uint32_t len = ByteIO::RdU32LE(p + at + 2u);
        if (len > n - at - 6u) return false;
        at += 6u + static_cast<size_t>(len);
        if (++elements > 4096u) return false;
    }
    if (elements == 0u || h.totalSize > n) return false;

    InfoText info;
    const std::string name = FixedText(p + 20u, 32u);
    const char* maker = ManufacturerName(h.manufacturer);
    info.Line("Zigbee OTA upgrade file");
    info.Row("Name", name);
    info.Row("Manufacturer", Printf("0x%04X", h.manufacturer) + (*maker ? std::string(", ") + maker : std::string()));
    info.Row("Image type", Printf("0x%04X", h.imageType));
    info.Row("File version", Printf("0x%08X (%u)", h.fileVersion, h.fileVersion));
    info.Row("Zigbee stack", Printf("%u", h.stack) + (*StackName(h.stack) ? std::string(", ") + StackName(h.stack) : std::string()));
    size_t opt = 56u;
    if (h.control & 1u) info.Row("Security credential", Printf("%u", p[opt])), opt += 1u;
    if (h.control & 2u) {
        info.Row("Only for the device", Printf("%016llX", static_cast<unsigned long long>(ByteIO::RdU64LE(p + opt))));
        opt += 8u;
    }
    if (h.control & 4u) {
        info.Row("Hardware versions", Printf("0x%04X to 0x%04X", ByteIO::RdU16LE(p + opt), ByteIO::RdU16LE(p + opt + 2u)));
    }
    info.Row("Size", Printf("%u bytes", h.totalSize));

    at = h.length;
    while (at < end && end - at >= 6u) {
        const uint16_t tag = ByteIO::RdU16LE(p + at);
        const uint32_t len = ByteIO::RdU32LE(p + at + 2u);
        const uint8_t* body = p + at + 6u;
        std::wstring part = ElementName(tag);
        if (part.empty()) part = PathUtils::Utf8ToWide(Printf("element-%04X", tag));
        info.Row("Element", Printf("0x%04X, %u bytes", tag, len) + (*ElementName(tag) ? " (" + PathUtils::WideToUtf8(ElementName(tag)) + ")" : std::string()));
        size_t gbl = 0;
        const bool isGbl = GblLength(body, len, gbl);
        tree.AddPart(folder + part + (isGbl ? L".gbl" : L".bin"), body, len);
        if (isGbl) {
            AddGbl(body, gbl, folder + part + L"/", tree, info);
            info.Gap();
        } else if (len >= 32u && std::memcmp(body + 8u, "KNLT", 4) == 0) {
            info.Row("  Telink image", Printf("version 0x%08X, manufacturer 0x%04X, type 0x%04X, %u bytes", ByteIO::RdU32LE(body + 2u),
                                              ByteIO::RdU16LE(body + 0x12u), ByteIO::RdU16LE(body + 0x14u), ByteIO::RdU32LE(body + 0x18u)));
        }
        at += 6u + static_cast<size_t>(len);
    }
    if (h.length > 0u) tree.AddPart(folder + L"header.bin", p, h.length);
    tree.AddText(folder + L"info.txt", info.Text());
    title = L"Zigbee OTA upgrade";
    if (*maker) title += L", " + PathUtils::Utf8ToWide(maker);
    title += PathUtils::Utf8ToWide(Printf(", type 0x%04X, version 0x%08X", h.imageType, h.fileVersion));
    return true;
}

// Sonoff/eWeLink: a 24 byte header, a record of 76 bytes for each image, then the images. The numbers are big endian.
inline constexpr size_t kEweHeader = 24u;
inline constexpr size_t kEweRecord = 76u;

inline bool IsEweLink(const uint8_t* p, size_t n) {
    if (n < kEweHeader + kEweRecord + 16u || p[0] != 3u || p[1] == 0u || p[1] > 8u) return false;
    const size_t table = kEweHeader + kEweRecord * p[1];
    if (n <= table || p[2] == 0u || !DetailFirmware::IsPrintableField(p + 2u, 18u)) return false;
    for (size_t i = 0; i < p[1]; ++i) {
        const uint8_t* r = p + kEweHeader + kEweRecord * i;
        const uint32_t off = ByteIO::RdU32BE(r + 48u);
        const uint32_t len = ByteIO::RdU32BE(r + 52u);
        if (r[0] == 0u || !DetailFirmware::IsPrintableField(r, 32u) || !DetailFirmware::IsPrintableField(r + 32u, 16u)) return false;
        if (off < table || len == 0u || off > n || len > n - off) return false;
    }
    return true;
}

inline bool AddEweLink(const uint8_t* p, size_t n, FirmwareTree& tree) {
    if (!IsEweLink(p, n)) return false;
    InfoText info;
    info.Line("Sonoff/eWeLink update");
    info.Row("Version", FixedText(p + 2u, 18u));
    for (size_t i = 0; i < p[1]; ++i) {
        const uint8_t* r = p + kEweHeader + kEweRecord * i;
        const uint32_t off = ByteIO::RdU32BE(r + 48u);
        const uint32_t len = ByteIO::RdU32BE(r + 52u);
        const std::string name = FixedText(r, 32u);
        const bool good = Checksum::Crc32(p + off, len) == ByteIO::RdU32BE(r + 56u);
        const std::wstring part = DetailFirmware::PathPart(name);
        info.Gap();
        info.Row("Image", name);
        info.Row("Version", FixedText(r + 32u, 16u));
        info.Row("Position", Printf("0x%X, %u bytes", off, len));
        info.Row("Checksum", good ? "correct" : "wrong: the file is damaged");
        OtaHeader h;
        std::wstring inner;
        const bool ota = ReadHeader(p + off, len, h);
        tree.AddPart(part + (ota ? L".ota" : L".bin"), p + off, len);
        if (ota) AddOta(p + off, len, part + L"/", tree, inner);
    }
    tree.AddText(L"info.txt", info.Text());
    tree.title = L"Sonoff/eWeLink update " + PathUtils::Utf8ToWide(FixedText(p + 2u, 18u));
    return true;
}

} // namespace DetailZigbeeOta

inline bool SniffZigbeeOta(const uint8_t* data, size_t size) {
    DetailZigbeeOta::OtaHeader h;
    size_t gbl = 0;
    return data && (DetailZigbeeOta::IkeaOtaOffset(data, size) != 0u || DetailZigbeeOta::ReadHeader(data, size, h) || DetailZigbeeOta::GblLength(data, size, gbl) ||
                    DetailZigbeeOta::IsEweLink(data, size));
}

inline bool ReadZigbeeOtaUpdate(const uint8_t* data, size_t size, FirmwareTree& tree) {
    using namespace DetailZigbeeOta;
    const size_t ikea = IkeaOtaOffset(data, size);
    if (AddOta(data + ikea, size - ikea, L"", tree, tree.title)) return true;
    size_t gbl = 0;
    if (GblLength(data, size, gbl)) {
        InfoText info;
        AddGbl(data, gbl, L"", tree, info);
        tree.AddText(L"info.txt", info.Text());
        tree.title = L"Silicon Labs GBL image";
        return true;
    }
    return AddEweLink(data, size, tree);
}

} // namespace Explorer2::Formats
