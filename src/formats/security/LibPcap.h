#pragma once
// LibPcap.h — Wireshark / tcpdump Classic, Nanosecond & Kuznetsov Modified libpcap (.pcap) Inspector

namespace Formats {

inline bool ParseLibPcapDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 24) return false;

    const uint32_t magicLE = DetailBinarySysDoc::RdU32LE(raw.data());

    // Microsecond (0xA1B2C3D4), Nanosecond (0xA1B23C4D), and Alexey Kuznetsov Modified 24B-hdr (0xA1B2CD34)
    const bool pcapLE = (magicLE == 0xA1B2C3D4u || magicLE == 0xA1B23C4Du || magicLE == 0xA1B2CD34u);
    const bool pcapBE = (magicLE == 0xD4C3B2A1u || magicLE == 0x4D3CB2A1u || magicLE == 0x34CDB2A1u);
    if (!pcapLE && !pcapBE) return false;

    const bool isNano      = (magicLE == 0xA1B23C4Du || magicLE == 0x4D3CB2A1u);
    const bool isKuznetsov = (magicLE == 0xA1B2CD34u || magicLE == 0x34CDB2A1u);
    const size_t pktHdrLen = isKuznetsov ? 24u : 16u;

    auto rd16 = [&](size_t o) -> uint16_t {
        return pcapBE ? DetailBinarySysDoc::RdU16BE(raw.data() + o) : DetailBinarySysDoc::RdU16LE(raw.data() + o);
    };
    auto rd32 = [&](size_t o) -> uint32_t {
        return pcapBE ? DetailBinarySysDoc::RdU32BE(raw.data() + o) : DetailBinarySysDoc::RdU32LE(raw.data() + o);
    };

    const uint16_t verMaj   = rd16(4);
    const uint16_t verMin   = rd16(6);
    if (verMaj == 0 || verMaj > 4) return false;
    const uint32_t snapLen  = rd32(16);
    const uint16_t linkType = static_cast<uint16_t>(rd32(20) & 0xFFFFu);

    SpreadsheetSheet pktSh;
    pktSh.name = L"Packets";
    pktSh.maxCols = 8;
    pktSh.rows.push_back({ L"No.", L"Timestamp (s)", L"Interface", L"Protocol", L"Source", L"Destination", L"Length", L"Info" });

    size_t pos = 24u;
    int pktNo = 1;
    uint64_t totalCapBytes = 0ULL;
    uint64_t totalWireBytes = 0ULL;

    while (raw.size() - pos >= pktHdrLen && pktNo <= 5000) {
        const uint32_t tsSec   = rd32(pos + 0u);
        const uint32_t tsSub   = rd32(pos + 4u);
        const uint32_t inclLen = rd32(pos + 8u);
        const uint32_t origLen = rd32(pos + 12u);

        std::wstring ifName = L"pcap0";
        if (isKuznetsov) {
            const uint32_t ifIndex = rd32(pos + 16u);
            ifName = L"if" + std::to_wstring(ifIndex);
        }

        pos += pktHdrLen;
        // 32-bit overflow-safe packet payload check (also cap absurd single packet > 64 MiB)
        if (inclLen > raw.size() - pos || inclLen > 64u * 1024u * 1024u) break;

        wchar_t tsBuf[48] = {};
        if (isNano) {
            swprintf_s(tsBuf, L"%u.%09u", tsSec, tsSub);
        } else {
            swprintf_s(tsBuf, L"%u.%06u", tsSec, tsSub);
        }

        std::wstring proto, src, dst, info;
        DetailPcap::DissectPacketL2L4(linkType, raw.data() + pos, inclLen, proto, src, dst, info);
        pktSh.rows.push_back({
            std::to_wstring(pktNo++), tsBuf, ifName, proto, src, dst, std::to_wstring(origLen), info
        });
        totalCapBytes  += inclLen;
        totalWireBytes += origLen;
        pos += inclLen;
    }

    if (pktSh.rows.size() <= 1) return false;

    SpreadsheetSheet sumSh;
    sumSh.name = L"Capture_Summary";
    sumSh.maxCols = 2;
    sumSh.rows.push_back({ L"Property", L"Value" });
    sumSh.rows.push_back({ L"PCAP Version", std::to_wstring(verMaj) + L"." + std::to_wstring(verMin) });
    sumSh.rows.push_back({ L"Byte Order", pcapBE ? L"Big-Endian" : L"Little-Endian" });
    sumSh.rows.push_back({ L"Timestamp Resolution", isNano ? L"Nanoseconds (1e-9 s)" : L"Microseconds (1e-6 s)" });
    sumSh.rows.push_back({ L"Packet Header Variant", isKuznetsov ? L"Kuznetsov Modified (24-byte)" : L"Standard libpcap (16-byte)" });
    sumSh.rows.push_back({ L"Snap Length", std::to_wstring(snapLen) });
    sumSh.rows.push_back({ L"Link-Layer Type (DLT)", std::to_wstring(linkType) });
    sumSh.rows.push_back({ L"Captured Packets", std::to_wstring(pktNo - 1) });
    sumSh.rows.push_back({ L"Captured / Wire Bytes", std::to_wstring(totalCapBytes) + L" / " + std::to_wstring(totalWireBytes) });

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = isNano ? L"libpcap Nanosecond Packet Capture (.pcap)"
                             : (isKuznetsov ? L"libpcap Modified Packet Capture (.pcap)"
                                            : L"libpcap Network Packet Capture (.pcap)");
    out.sheets.push_back(std::move(pktSh));
    out.sheets.push_back(std::move(sumSh));
    out.valid = true;
    return true;
}

} // namespace Formats
