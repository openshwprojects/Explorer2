// ArchiveReadersFirmware.cpp — Firmware images and flash dumps, shown as archives of the parts they consist of.
// The start of the file says what it is: most of them are simply called ".bin".

#include "ArchiveReaders.h"
#include "FormatSupport.h"
#include "PathUtils.h"
#include "formats/common/FirmwareTree.h"
#include "formats/archives/EspFirmware.h"
#include "formats/archives/ZigbeeOtaUpdate.h"

namespace Explorer2::ArchiveReaders {

namespace {

struct FirmwareEntry {
    bool (*sniff)(const uint8_t* data, size_t size);
    bool (*read)(const uint8_t* data, size_t size, Formats::FirmwareTree& tree);
};

constexpr FirmwareEntry kFirmwareTable[] = {
    { Formats::SniffZigbeeOta,   Formats::ReadZigbeeOtaUpdate },
    { Formats::SniffEspFirmware, Formats::ReadEspFirmware },
};

const FirmwareEntry* FindFirmware(const uint8_t* data, size_t size) {
    if (!data || size < 16u) return nullptr;
    for (const auto& e : kFirmwareTable) {
        if (e.sniff(data, size)) return &e;
    }
    return nullptr;
}

} // namespace

bool IsFirmwareExtension(const std::wstring& extLower) {
    return extLower == L".ota" || extLower == L".zigbee" || extLower == L".gbl";
}

bool IsFirmwareImage(const uint8_t* data, size_t size) {
    return FindFirmware(data, size) != nullptr;
}

bool TryInspectFirmware(const uint8_t* data, size_t size, ArchiveSummaryInfo& outInfo) {
    const FirmwareEntry* e = FindFirmware(data, size);
    if (!e) return false;
    Formats::FirmwareTree tree;
    return e->read(data, size, tree) && tree.List(outInfo);
}

bool TryExtractFirmware(const uint8_t* data, size_t size, const std::wstring& normTarget, std::vector<uint8_t>& outBytes) {
    const FirmwareEntry* e = FindFirmware(data, size);
    if (!e || normTarget.empty()) return false;
    Formats::FirmwareTree tree(&normTarget);
    return e->read(data, size, tree) && tree.Take(outBytes);
}

} // namespace Explorer2::ArchiveReaders
