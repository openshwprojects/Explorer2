// FormatTestsArchivesFirmware.cpp — Stage 15 self-tests for firmware images and flash dumps, and the file systems in them
#include "SelfTestCommon.h"
#include "TestBytes.h"
#include "ArchiveReaders.h"
#include "ReaderGuard.h"
#include "PathUtils.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace Explorer2::SelfTestSuite {

namespace {

using namespace ::Explorer2::TestBytes;
using Bytes = std::vector<uint8_t>;

const ArchiveItemEntry* FindEntry(const ArchiveSummaryInfo& info, std::wstring_view path) {
    for (const auto& e : info.entries) {
        if (e.pathInArchive == path) return &e;
    }
    return nullptr;
}

// Every file the listing names can be unpacked and has the size it says
bool AllEntriesUnpack(const std::wstring& path, const ArchiveSummaryInfo& info) {
    for (const auto& e : info.entries) {
        Bytes b;
        if (!e.isDirectory && (!ArchiveReaders::ExtractSingleEntryToMemory(path, e.pathInArchive, b) || b.size() != e.uncompressedSize)) return false;
    }
    return !info.entries.empty();
}

Bytes Unpack(const std::wstring& path, const std::wstring& entry) {
    Bytes b;
    if (!ArchiveReaders::ExtractSingleEntryToMemory(path, entry, b)) b.clear();
    return b;
}

std::string UnpackText(const std::wstring& path, const std::wstring& entry) {
    const Bytes b = Unpack(path, entry);
    return std::string(b.begin(), b.end());
}

std::wstring Join(const std::wstring& dir, const wchar_t* name) { return dir + L"\\" + name; }

bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

Bytes Load(const std::wstring& path) {
    Bytes b;
    PathUtils::ReadFileBytes(path, 64u << 20, b);
    return b;
}

// The same generator as filler() in tools/generate_samples_firmware.py
Bytes Filler(size_t n, uint32_t x) {
    Bytes out;
    while (out.size() < n) {
        x = (x * 1103515245u + 12345u) & 0x7FFFFFFFu;
        for (int i = 0; i < 3 && out.size() < n; ++i) out.push_back(static_cast<uint8_t>(x >> (8 * i)));
    }
    return out;
}

struct FirmwareTests {
    TestCounter& tc;
    std::wstring samples;
    std::wstring work;
    std::vector<std::wstring> made;

    std::wstring Sample(const wchar_t* name) const { return Join(samples, name); }
    std::wstring Write(const wchar_t* name, const Bytes& b) {
        const std::wstring p = Join(work, name);
        PathUtils::WriteFileBytes(p, b.data(), b.size());
        made.push_back(p);
        return p;
    }
    bool Refused(const wchar_t* name, const Bytes& b) {
        ArchiveSummaryInfo info;
        return !ArchiveReaders::InspectArchiveFile(Write(name, b), info);
    }
};

void TestZigbeeOta(FirmwareTests& t) {
    const std::wstring path = t.Sample(L"zigbee_lamp.ota");
    ArchiveSummaryInfo info;
    const bool ok = ArchiveReaders::InspectArchiveFile(path, info);
    const std::string text = UnpackText(path, L"info.txt");
    t.tc.Record(ok && info.formatName == L"Zigbee OTA upgrade, IKEA, type 0x2101, version 0x01020304" &&
                FindEntry(info, L"upgrade-image.gbl") && FindEntry(info, L"picture-data.bin") && FindEntry(info, L"element-F000.bin") &&
                FindEntry(info, L"header.bin") && FindEntry(info, L"header.bin")->uncompressedSize == 60u && AllEntriesUnpack(path, info),
                L"Stage15.Archives.ZigbeeOta.Elements");
    t.tc.Record(Has(text, "Lamp firmware") && Has(text, "0x117C, IKEA") && Has(text, "0x0001 to 0x0003") &&
                UnpackText(path, L"picture-data.bin") == "picture" && UnpackText(path, L"element-F000.bin") == "maker data",
                L"Stage15.Archives.ZigbeeOta.HeaderAndContents");
    t.tc.Record(Unpack(path, L"upgrade-image/02-program-00004000.bin") == Filler(600, 7) &&
                Unpack(path, L"upgrade-image/03-program-00006000.bin") == Filler(300, 8) &&
                Unpack(path, L"upgrade-image/04-signature.bin") == Filler(64, 9) &&
                Has(text, "version 0x01020304 (16909060)") && Has(text, "300 bytes for address 0x00006000") && Has(text, "signed"),
                L"Stage15.Archives.ZigbeeOta.GblImage");

    // The image alone is a .gbl file
    const std::wstring gbl = t.Write(L"lamp.gbl", Unpack(path, L"upgrade-image.gbl"));
    ArchiveSummaryInfo gblInfo;
    t.tc.Record(ArchiveReaders::InspectArchiveFile(gbl, gblInfo) && gblInfo.formatName == L"Silicon Labs GBL image" &&
                Unpack(gbl, L"02-program-00004000.bin") == Filler(600, 7), L"Stage15.Archives.ZigbeeOta.GblFile");

    const std::wstring two = t.Sample(L"zigbee_sonoff_two_images.bin");
    ArchiveSummaryInfo twoInfo;
    const std::string twoText = UnpackText(two, L"info.txt");
    t.tc.Record(ArchiveReaders::InspectArchiveFile(two, twoInfo) && twoInfo.formatName == L"Sonoff/eWeLink update 1.2.0" &&
                Unpack(two, L"METER-MCU.bin") == Filler(700, 3) && Unpack(two, L"END_DEVICE.ota") == Load(path) &&
                UnpackText(two, L"END_DEVICE/picture-data.bin") == "picture" && Has(twoText, "correct") && !Has(twoText, "wrong"),
                L"Stage15.Archives.ZigbeeOta.SonoffContainer");

    // IKEA signs its files: a header before the update and a signature after it
    Bytes ikea = { 'N', 'G', 'I', 'S' };
    ikea.resize(28, 1u);
    const Bytes plain = Load(path);
    ikea.insert(ikea.end(), plain.begin(), plain.end());
    ikea.insert(ikea.end(), 128, 0x5Au);
    t.tc.Record(UnpackText(t.Write(L"ikea.ota.signed.ota", ikea), L"picture-data.bin") == "picture", L"Stage15.Archives.ZigbeeOta.IkeaSigned");

    Bytes damaged = Load(two);
    if (damaged.size() > 100u) damaged[damaged.size() - 5u] ^= 1u;
    t.tc.Record(Has(UnpackText(t.Write(L"damaged.bin", damaged), L"info.txt"), "wrong"), L"Stage15.Archives.ZigbeeOta.SonoffChecksum");
    Bytes cut = plain;
    cut.resize(cut.size() - 8u);
    Bytes length = plain;
    if (length.size() > 70u) length[63] = 0xFFu;    // the first element is longer than the file
    t.tc.Record(t.Refused(L"cut.ota", cut) && t.Refused(L"length.ota", length), L"Stage15.Archives.ZigbeeOta.RejectDamaged");
}

// ".bin" is no archive extension: the start of the file decides
void TestBinByContent(FirmwareTests& t) {
    const std::wstring other = t.Write(L"other.bin", Filler(5000, 1));
    const std::wstring update = t.Sample(L"zigbee_sonoff_two_images.bin");
    ArchiveSummaryInfo info;
    std::wstring file, inner;
    t.tc.Record(!ArchiveReaders::IsArchiveExtension(L".bin") && ArchiveReaders::IsArchiveByContent(update, L".bin") &&
                !ArchiveReaders::IsArchiveByContent(other, L".bin") && !ArchiveReaders::IsArchiveByContent(update, L".txt") &&
                !ArchiveReaders::InspectArchiveFile(other, info), L"Stage15.Archives.BinByContent.Decided");
    t.tc.Record(ArchiveReaders::SplitVirtualArchivePath(update + L"\\END_DEVICE\\info.txt", file, inner) && file == update &&
                inner == L"END_DEVICE/info.txt", L"Stage15.Archives.BinByContent.PathInside");
}

} // namespace

void RunFormatTestsArchivesFirmware(TestCounter& tc) {
    FirmwareTests t{ tc, Join(TestDataDir(), L"archives"), Join(ScratchTestDir(), L"fmt_archives_firmware"), {} };
    CreateDirectoryW(t.work.c_str(), nullptr);
    const uint64_t guardBefore = ReaderGuard::StoppedCount();

    TestZigbeeOta(t);
    TestBinByContent(t);

    tc.Record(ReaderGuard::StoppedCount() == guardBefore, L"Stage15.Archives.Firmware.ZeroReaderFaults");
    for (const auto& f : t.made) DeleteFileW(f.c_str());
    RemoveDirectoryW(t.work.c_str());
}

} // namespace Explorer2::SelfTestSuite
