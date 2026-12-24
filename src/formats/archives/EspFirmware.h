#pragma once
// EspFirmware.h — Espressif ESP8266 and ESP32 firmware (.bin): single images with their memory segments, partition
// tables, and complete flash dumps taken apart by partition.

#include "../common/Digest.h"
#include "../common/FirmwareTree.h"

namespace Explorer2::Formats {

namespace DetailEsp {

using DetailFirmware::FixedText;
using DetailFirmware::HexText;
using DetailFirmware::InfoText;
using DetailFirmware::IsPrintableField;
using DetailFirmware::PathPart;
using DetailFirmware::Printf;

enum class ImageKind { Esp8266, Esp8266V2, Esp32 };

struct Segment {
    uint32_t address = 0;
    size_t   offset = 0;      // of the data, from the start of the image
    size_t   length = 0;
};

struct Image {
    ImageKind kind = ImageKind::Esp32;
    uint16_t  chip = 0;
    uint8_t   mode = 0, sizeFreq = 0;
    uint32_t  entry = 0;
    uint16_t  minRevision = 0, maxRevision = 0;
    std::vector<Segment> segments;
    size_t length = 0;        // all of it, with the checksums behind the segments
    bool checksumOk = false;
    bool hashed = false, hashOk = false;
};

struct Region { uint32_t from, to; const char* name; };

inline const char* ChipName(uint16_t id) {
    switch (id) {
    case 0:  return "ESP32";
    case 2:  return "ESP32-S2";
    case 5:  return "ESP32-C3";
    case 9:  return "ESP32-S3";
    case 12: return "ESP32-C2";
    case 13: return "ESP32-C6";
    case 16: return "ESP32-H2";
    case 17: return "ESP32-C5 (beta 3)";
    case 18: return "ESP32-P4";
    case 20: return "ESP32-C61";
    case 23: return "ESP32-C5";
    case 25: return "ESP32-H21";
    case 28: return "ESP32-H4";
    default: return nullptr;
    }
}

// What lies at an address: the memory maps of esptool, shortened to what an image loads
inline const char* RegionName(const Image& img, uint32_t address) {
    static constexpr Region k8266[] = { { 0x3FFE8000, 0x40000000, "dram" }, { 0x40100000, 0x40108000, "iram" }, { 0x40200000, 0x40300000, "irom" } };
    static constexpr Region k32[]   = { { 0x3F400000, 0x3F800000, "drom" }, { 0x3FF80000, 0x3FF82000, "rtc" }, { 0x3FFAE000, 0x40000000, "dram" },
                                        { 0x40070000, 0x400C0000, "iram" }, { 0x400C0000, 0x400C2000, "rtc" }, { 0x400D0000, 0x40400000, "irom" }, { 0x50000000, 0x50002000, "rtc" } };
    static constexpr Region kS2[]   = { { 0x3F000000, 0x3FF80000, "drom" }, { 0x3FF9E000, 0x3FFA0000, "rtc" }, { 0x3FFB0000, 0x40000000, "dram" },
                                        { 0x40020000, 0x40070000, "iram" }, { 0x40070000, 0x40072000, "rtc" }, { 0x40080000, 0x40800000, "irom" }, { 0x50000000, 0x50002000, "rtc" } };
    static constexpr Region kC3[]   = { { 0x3C000000, 0x3E000000, "drom" }, { 0x3FC80000, 0x3FD00000, "dram" }, { 0x40370000, 0x403E0000, "iram" },
                                        { 0x42000000, 0x44000000, "irom" }, { 0x50000000, 0x50002000, "rtc" }, { 0x600FE000, 0x60100000, "rtc" } };
    static constexpr Region kP4[]   = { { 0x30100000, 0x30102000, "tcm" }, { 0x40000000, 0x4C000000, "flash" }, { 0x4FF00000, 0x4FFC0000, "ram" }, { 0x50108000, 0x50110000, "rtc" } };
    static constexpr Region kC6[]   = { { 0x40800000, 0x40880000, "ram" }, { 0x41000000, 0x44000000, "flash" }, { 0x50000000, 0x50004000, "rtc" }, { 0x600FE000, 0x60100000, "rtc" } };
    const auto find = [address](const Region* r, size_t n) -> const char* {
        for (size_t i = 0; i < n; ++i) {
            if (address >= r[i].from && address < r[i].to) return r[i].name;
        }
        return nullptr;
    };
    if (address < 0x10000u) return "padding";
    if (img.kind != ImageKind::Esp32) return find(k8266, std::size(k8266));
    switch (img.chip) {
    case 0:  return find(k32, std::size(k32));
    case 2:  return find(kS2, std::size(kS2));
    case 5: case 9: case 12: return find(kC3, std::size(kC3));
    case 18: return find(kP4, std::size(kP4));
    default: return find(kC6, std::size(kC6));
    }
}

inline uint8_t XorOf(const uint8_t* p, size_t n) {
    uint64_t x = 0;
    size_t i = 0;
    for (; i + 8u <= n; i += 8u) {
        uint64_t v;
        std::memcpy(&v, p + i, 8u);
        x ^= v;
    }
    x ^= x >> 32;
    x ^= x >> 16;
    x ^= x >> 8;
    uint8_t r = static_cast<uint8_t>(x);
    for (; i < n; ++i) r ^= p[i];
    return r;
}

// `strict`: only an image whose segments go to memory the chip has
inline bool ReadImageAs(const uint8_t* p, size_t n, ImageKind kind, Image& img) {
    img = {};
    img.kind = kind;
    size_t at = 0;
    if (kind == ImageKind::Esp8266V2) {
        // The code that stays in the flash comes first, with a header of its own
        if (n < 24u || p[0] != 0xEAu || p[1] != 4u) return false;
        const uint32_t len = ByteIO::RdU32LE(p + 12u);
        if (len == 0u || len > n - 16u) return false;
        img.segments.push_back({ 0x40200000u, 16u, len });
        at = 16u + static_cast<size_t>(len);
    }
    const size_t head = kind == ImageKind::Esp32 ? 24u : 8u;
    if (n - at < head || p[at] != 0xE9u) return false;
    const uint8_t count = p[at + 1u];
    if (count == 0u || count > 16u || p[at + 2u] > 5u) return false;
    img.mode     = p[at + 2u];
    img.sizeFreq = p[at + 3u];
    img.entry    = ByteIO::RdU32LE(p + at + 4u);
    if (kind == ImageKind::Esp32) {
        img.chip = ByteIO::RdU16LE(p + 12u);
        if (!ChipName(img.chip) || p[23] > 1u) return false;
        img.hashed      = p[23] == 1u;
        img.minRevision = ByteIO::RdU16LE(p + 15u);
        img.maxRevision = ByteIO::RdU16LE(p + 17u);
    }
    at += head;
    uint8_t sum = 0xEFu;
    for (uint8_t i = 0; i < count; ++i) {
        if (n - at < 8u) return false;
        const uint32_t address = ByteIO::RdU32LE(p + at);
        const uint32_t len     = ByteIO::RdU32LE(p + at + 4u);
        at += 8u;
        if (len > n - at || (len > 0u && !RegionName(img, address))) return false;
        img.segments.push_back({ address, at, len });
        sum ^= XorOf(p + at, len);
        at += len;
    }
    // The checksum is the last byte of a block of 16
    at |= 15u;
    if (at >= n) return false;
    img.checksumOk = p[at] == sum;
    ++at;
    if (img.hashed) {
        if (n - at < 32u) return false;
        const auto hash = Digest::Sha256(p, at);
        img.hashOk = std::memcmp(hash.data(), p + at, 32u) == 0;
        at += 32u;
    } else if (kind == ImageKind::Esp8266V2 && n - at >= 4u &&
               ByteIO::RdU32LE(p + at) == static_cast<uint32_t>(0xFFFFFFFFu - Checksum::Crc32(p, at) + 1u)) {
        at += 4u;       // the boot loader's CRC-32
    }
    img.length = at;
    return true;
}

inline bool ReadImage(const uint8_t* p, size_t n, Image& img) {
    if (n < 32u) return false;
    if (p[0] == 0xEAu) return ReadImageAs(p, n, ImageKind::Esp8266V2, img);
    if (p[0] != 0xE9u) return false;
    Image other;
    const bool is32 = ReadImageAs(p, n, ImageKind::Esp32, img);
    if (is32 && img.checksumOk) return true;
    if (ReadImageAs(p, n, ImageKind::Esp8266, other) && (!is32 || other.checksumOk)) {
        img = std::move(other);
        return true;
    }
    return is32;
}

inline std::string KindName(const Image& img) {
    return img.kind == ImageKind::Esp32 ? ChipName(img.chip) : "ESP8266";
}

inline std::string FlashSettings(const Image& img) {
    static const char* const modes[] = { "QIO", "QOUT", "DIO", "DOUT", "fast read", "slow read" };
    std::string s = modes[std::min<int>(img.mode, 5)];
    const int size = img.sizeFreq >> 4;
    const int freq = img.sizeFreq & 15;
    if (img.kind == ImageKind::Esp32) {
        if (size < 8) s += Printf(", %d MB", 1 << size);
    } else {
        static const char* const sizes[] = { "512 KB", "256 KB", "1 MB", "2 MB", "4 MB", "2 MB (two halves)", "4 MB (two halves)", "", "8 MB", "16 MB" };
        if (size < 10 && *sizes[size]) s += std::string(", ") + sizes[size];
    }
    // The newer chips divide other clocks
    if (img.kind != ImageKind::Esp32 || img.chip == 0u || img.chip == 2u || img.chip == 5u || img.chip == 9u) {
        s += freq == 15 ? ", 80 MHz" : freq == 0 ? ", 40 MHz" : freq == 1 ? ", 26 MHz" : freq == 2 ? ", 20 MHz" : "";
    }
    return s;
}

struct AppInfo {
    std::string project, version, built, idf, elfHash;
    bool found = false;
};

// The application's description lies at the start of its first segment
inline AppInfo ReadAppInfo(const uint8_t* p, const Image& img) {
    AppInfo a;
    for (const auto& s : img.segments) {
        const uint8_t* d = p + s.offset;
        if (s.length < 256u || ByteIO::RdU32LE(d) != 0xABCD5432u) continue;
        a.found   = true;
        a.version = FixedText(d + 16u, 32u);
        a.project = FixedText(d + 48u, 32u);
        a.built   = FixedText(d + 96u, 16u) + " " + FixedText(d + 80u, 16u);
        a.idf     = FixedText(d + 112u, 32u);
        a.elfHash = HexText(d + 144u, 32u);
        return a;
    }
    // A boot loader has a shorter one, since IDF 5
    if (img.kind == ImageKind::Esp32 && !img.segments.empty() && img.segments[0].length >= 80u) {
        const uint8_t* d = p + img.segments[0].offset;
        if (d[0] == 80u && (d[8] == 'v' || (d[8] >= '0' && d[8] <= '9')) && IsPrintableField(d + 8u, 32u) && IsPrintableField(d + 40u, 24u)) {
            a.found   = true;
            a.project = "boot loader";
            a.version = Printf("%u", ByteIO::RdU32LE(d + 4u));
            a.idf     = FixedText(d + 8u, 32u);
            a.built   = FixedText(d + 40u, 24u);
        }
    }
    return a;
}

inline void DescribeImage(const uint8_t* p, const Image& img, InfoText& info) {
    info.Row("Chip", KindName(img));
    const AppInfo app = ReadAppInfo(p, img);
    if (app.found) {
        info.Row("Project", app.project);
        info.Row("Version", app.version);
        info.Row("Built", app.built);
        info.Row("ESP-IDF", app.idf);
        if (!app.elfHash.empty()) info.Row("ELF SHA-256", app.elfHash);
    }
    if (img.kind == ImageKind::Esp32 && img.maxRevision != 0u) {
        info.Row("Chip revision", Printf("%u.%u to %u.%u", img.minRevision / 100u, img.minRevision % 100u, img.maxRevision / 100u, img.maxRevision % 100u));
    }
    info.Row("Flash", FlashSettings(img));
    info.Row("Entry point", Printf("0x%08X", img.entry));
    info.Row("Size", Printf("%zu bytes", img.length));
    info.Row("Checksum", img.checksumOk ? "correct" : "wrong");
    if (img.hashed) info.Row("SHA-256", img.hashOk ? "correct" : "wrong");
    for (size_t i = 0; i < img.segments.size(); ++i) {
        const auto& s = img.segments[i];
        const char* region = RegionName(img, s.address);
        info.Row(Printf("Segment %zu", i), Printf("%-7s 0x%08X, %zu bytes at 0x%zX", region ? region : "", s.address, s.length, s.offset));
    }
}

inline std::wstring ImageTitle(const uint8_t* p, const Image& img) {
    const AppInfo app = ReadAppInfo(p, img);
    std::string s = KindName(img) + " firmware";
    if (app.found && !app.project.empty()) s += ", " + app.project + (app.version.empty() ? "" : " " + app.version);
    return PathUtils::Utf8ToWide(s);
}

// ------------------------------------------------------------------------------------------------ partition table

struct Partition {
    uint8_t type = 0, subtype = 0;
    uint32_t offset = 0, size = 0, flags = 0;
    std::string label;
};

struct PartitionTable {
    size_t at = 0;
    size_t length = 0;
    std::vector<Partition> parts;
    bool hasMd5 = false, md5Ok = false;
};

inline bool ReadPartitionTable(const uint8_t* p, size_t n, size_t at, PartitionTable& t) {
    t = {};
    t.at = at;
    size_t q = at;
    while (t.parts.size() < 128u && n >= 32u && q <= n - 32u) {
        const uint8_t* e = p + q;
        if (e[0] == 0xEBu && e[1] == 0xEBu) {
            t.hasMd5 = true;
            const auto md5 = Digest::Md5(p + at, q - at);
            t.md5Ok = std::memcmp(md5.data(), e + 16u, 16u) == 0;
            q += 32u;
            break;
        }
        if (e[0] != 0xAAu || e[1] != 0x50u) break;
        Partition part;
        part.type    = e[2];
        part.subtype = e[3];
        part.offset  = ByteIO::RdU32LE(e + 4u);
        part.size    = ByteIO::RdU32LE(e + 8u);
        part.label   = FixedText(e + 12u, 16u);
        part.flags   = ByteIO::RdU32LE(e + 28u);
        if (part.size == 0u || part.size > 0x40000000u || part.offset > 0x40000000u || (part.offset & 0xFFFu) != 0u ||
            !IsPrintableField(e + 12u, 16u)) {
            return false;
        }
        t.parts.push_back(std::move(part));
        q += 32u;
    }
    t.length = q - at;
    return !t.parts.empty() && (t.hasMd5 ? t.md5Ok || t.parts.size() >= 2u : t.parts.size() >= 2u);
}

// The table is at 0x8000 unless the project moved it behind a larger boot loader
inline bool FindPartitionTable(const uint8_t* p, size_t n, PartitionTable& t) {
    if (n > 0x8040u && ReadPartitionTable(p, n, 0x8000u, t)) return true;
    for (size_t at = 0x1000u; at < 0x40000u && n > 64u && at < n - 64u; at += 0x1000u) {
        if (p[at] == 0xAAu && p[at + 1u] == 0x50u && ReadPartitionTable(p, n, at, t)) return true;
    }
    return false;
}

inline std::string TypeName(uint8_t type) {
    return type == 0u ? "app" : type == 1u ? "data" : Printf("0x%02x", type);
}

inline std::string SubtypeName(uint8_t type, uint8_t sub) {
    if (type == 0u) {
        if (sub == 0u) return "factory";
        if (sub == 0x20u) return "test";
        if (sub >= 0x10u && sub < 0x20u) return Printf("ota_%d", sub - 0x10);
    } else if (type == 1u) {
        static const char* const low[] = { "ota", "phy", "nvs", "coredump", "nvs_keys", "efuse", "undefined" };
        if (sub < std::size(low)) return low[sub];
        if (sub == 0x80u) return "esphttpd";
        if (sub == 0x81u) return "fat";
        if (sub == 0x82u) return "spiffs";
        if (sub == 0x83u) return "littlefs";
    }
    return Printf("0x%02x", sub);
}

// The table as gen_esp32part.py writes and reads it
inline std::string PartitionCsv(const PartitionTable& t) {
    std::string s = "# ESP-IDF Partition Table\n# Name, Type, SubType, Offset, Size, Flags\n";
    for (const auto& part : t.parts) {
        const std::string size = part.size % 0x100000u == 0u ? Printf("%uM", part.size / 0x100000u)
                               : part.size % 0x400u == 0u    ? Printf("%uK", part.size / 0x400u)
                                                             : Printf("0x%x", part.size);
        std::string flags;
        if (part.flags & 1u) flags = "encrypted";
        if (part.flags & 2u) flags += flags.empty() ? "readonly" : ":readonly";
        s += part.label + "," + TypeName(part.type) + "," + SubtypeName(part.type, part.subtype) + Printf(",0x%x,", part.offset) + size + "," + flags + "\n";
    }
    return s;
}

// Which of the OTA slots the boot loader starts: the higher of the two counters whose checksum is right
inline int ActiveOtaSlot(const uint8_t* p, size_t n, int slots) {
    uint32_t best = 0;
    for (size_t at : { size_t(0), size_t(0x1000) }) {
        if (slots <= 0 || n < at + 32u) break;
        const uint32_t seq = ByteIO::RdU32LE(p + at);
        const uint32_t state = ByteIO::RdU32LE(p + at + 24u);
        if (seq == 0xFFFFFFFFu || seq == 0u || state == 3u || state == 4u) continue;     // empty, invalid, aborted
        if (Checksum::Crc32(p + at, 4u, 0xFFFFFFFFu) != ByteIO::RdU32LE(p + at + 28u)) continue;
        best = std::max(best, seq);
    }
    return best == 0u ? -1 : static_cast<int>((best - 1u) % static_cast<uint32_t>(slots));
}

inline bool IsBlank(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != 0xFFu) return false;
    }
    return true;
}

inline void AddDump(const uint8_t* p, size_t n, const PartitionTable& t, FirmwareTree& tree) {
    InfoText info;
    std::string chip;
    int slots = 0;
    for (const auto& part : t.parts) {
        if (part.type == 0u && part.subtype >= 0x10u && part.subtype < 0x20u) ++slots;
    }

    // The boot loader: at 0, 0x1000 or 0x2000, depending on the chip
    InfoText details;
    for (size_t at = 0; at < t.at; at += 0x1000u) {
        Image boot;
        if ((p[at] != 0xE9u) || !ReadImage(p + at, t.at - at, boot)) continue;
        chip = KindName(boot);
        tree.AddPart(L"bootloader.bin", p + at, boot.length);
        details.Gap();
        details.Line(Printf("bootloader, at 0x%zX", at));
        DescribeImage(p + at, boot, details);
        break;
    }
    tree.AddPart(L"partition-table.bin", p + t.at, t.length);
    tree.AddText(L"partitions.csv", PartitionCsv(t));

    int active = -1;
    for (const auto& part : t.parts) {
        if (part.type == 1u && part.subtype == 0u && part.offset < n) {
            active = ActiveOtaSlot(p + part.offset, std::min<size_t>(part.size, n - part.offset), slots);
        }
    }
    InfoText table;
    std::string firstApp;
    for (const auto& part : t.parts) {
        const std::wstring name = PathPart(part.label.empty() ? Printf("partition-%08x", part.offset) : part.label);
        std::string note;
        if (part.offset >= n) {
            note = "not in this file";
        } else {
            const uint8_t* d = p + part.offset;
            const size_t len = std::min<size_t>(part.size, n - part.offset);
            if (len < part.size) note = "cut off";
            Image img;
            if (IsBlank(d, len)) {
                note = "empty";
            } else if (part.type == 0u && ReadImage(d, len, img)) {
                // Without the empty rest, so that it can be flashed or compared
                tree.AddPart(name + L".bin", d, img.length);
                if (chip.empty()) chip = KindName(img);
                const AppInfo app = ReadAppInfo(d, img);
                note = app.found ? app.project + " " + app.version : "application";
                if (part.subtype == 0x10u + active) note += ", started";
                if (firstApp.empty() || part.subtype == 0x10u + active) firstApp = app.found ? app.project + " " + app.version : "";
                details.Gap();
                details.Line(part.label + Printf(", at 0x%X", part.offset));
                DescribeImage(d, img, details);
            } else {
                tree.AddPart(name + L".bin", d, len);
                if (part.flags & 1u) note = "encrypted";
            }
        }
        table.Line(Printf("  %-16s %-5s %-9s 0x%07X %9u  ", part.label.c_str(), TypeName(part.type).c_str(),
                          SubtypeName(part.type, part.subtype).c_str(), part.offset, part.size) + note);
    }

    if (chip.empty()) chip = "ESP32";
    info.Line(chip + " flash dump");
    info.Row("Size", Printf("%zu bytes", n));
    info.Row("Partition table", Printf("at 0x%zX", t.at) + (!t.hasMd5 ? "" : t.md5Ok ? ", MD5 correct" : ", MD5 wrong"));
    info.Gap();
    info.Line("Partitions");
    tree.AddText(L"info.txt", info.Text() + table.Text() + "\n" + details.Text());
    tree.title = PathUtils::Utf8ToWide(chip + " flash dump" + (firstApp.empty() ? "" : ", " + firstApp));
}

// ESP8266 dumps have no table: the images start at sector boundaries
inline size_t AddImagesInDump(const uint8_t* p, size_t n, FirmwareTree& tree) {
    InfoText info;
    size_t found = 0;
    info.Line("ESP8266 flash dump");
    info.Row("Size", Printf("%zu bytes", n));
    for (size_t at = 0; at < n;) {
        Image img;
        if ((p[at] == 0xE9u || p[at] == 0xEAu) && ReadImage(p + at, n - at, img) && img.checksumOk) {
            ++found;
            tree.AddPart(PathUtils::Utf8ToWide(Printf("image-%08zX.bin", at)), p + at, img.length);
            info.Gap();
            info.Line(Printf("image at 0x%zX", at));
            DescribeImage(p + at, img, info);
            at += (img.length + 0xFFFu) & ~size_t(0xFFFu);
        } else {
            at += 0x1000u;
        }
    }
    tree.AddText(L"info.txt", info.Text());
    tree.title = L"ESP8266 flash dump";
    return found;
}

inline void AddImage(const uint8_t* p, const Image& img, FirmwareTree& tree) {
    for (size_t i = 0; i < img.segments.size(); ++i) {
        const auto& s = img.segments[i];
        const char* region = RegionName(img, s.address);
        if (s.length == 0u) continue;
        tree.AddPart(PathUtils::Utf8ToWide(Printf("segment-%zu-%s-%08X.bin", i, region ? region : "", s.address)), p + s.offset, s.length);
    }
    InfoText info;
    info.Line(KindName(img) + " firmware image");
    DescribeImage(p, img, info);
    tree.AddText(L"info.txt", info.Text());
    tree.title = ImageTitle(p, img);
}

} // namespace DetailEsp

inline bool SniffEspFirmware(const uint8_t* data, size_t size) {
    using namespace DetailEsp;
    PartitionTable t;
    if (size < 64u) return false;
    if (data[0] == 0xAAu && data[1] == 0x50u) return ReadPartitionTable(data, size, 0u, t);
    if ((data[0] == 0xE9u || data[0] == 0xEAu) && data[1] >= 1u && data[1] <= 16u) {
        Image img;
        if (ReadImage(data, size, img)) return true;
    }
    return FindPartitionTable(data, size, t);
}

inline bool ReadEspFirmware(const uint8_t* data, size_t size, FirmwareTree& tree) {
    using namespace DetailEsp;
    PartitionTable t;
    if (size < 64u) return false;
    if (data[0] == 0xAAu && data[1] == 0x50u && ReadPartitionTable(data, size, 0u, t)) {
        tree.AddText(L"partitions.csv", PartitionCsv(t));
        tree.title = L"ESP32 partition table";
        return true;
    }
    if (FindPartitionTable(data, size, t)) {
        AddDump(data, size, t, tree);
        return true;
    }
    Image img;
    if (!ReadImage(data, size, img)) return false;
    // More behind the first image: a dump of an ESP8266's whole flash
    if (img.kind != ImageKind::Esp32 && size >= 0x40000u && size % 0x1000u == 0u && size - img.length >= 0x1000u &&
        img.checksumOk && AddImagesInDump(data, size, tree) > 0u) {
        return true;
    }
    AddImage(data, img, tree);
    return true;
}

} // namespace Explorer2::Formats
