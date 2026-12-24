#pragma once
// PacketDissect.h — Ethernet to TCP / UDP packet dissection for the capture file readers
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailPcap {

inline void DissectPacketL2L4(
    uint16_t linkType,
    const uint8_t* pkt,
    size_t capLen,
    std::wstring& outProto,
    std::wstring& outSrc,
    std::wstring& outDst,
    std::wstring& outInfo)
{
    outProto = L"RAW";
    outSrc   = L"-";
    outDst   = L"-";
    outInfo  = std::to_wstring(capLen) + L" bytes captured";

    size_t l3Off = 0;
    uint16_t ethType = 0;

    if (linkType == 1) { // Ethernet II
        if (capLen < 14) return;
        outSrc = DetailBinarySysDoc::HexBytes(pkt + 6, 6, L':');
        outDst = DetailBinarySysDoc::HexBytes(pkt + 0, 6, L':');
        ethType = DetailBinarySysDoc::RdU16BE(pkt + 12);
        l3Off = 14;
        if ((ethType == 0x8100 || ethType == 0x88A8) && capLen >= 18) { // 802.1Q VLAN
            ethType = DetailBinarySysDoc::RdU16BE(pkt + 16);
            l3Off = 18;
        }
        outProto = L"Ethernet";
    } else if (linkType == 113 && capLen >= 16) { // Linux SLL
        ethType = DetailBinarySysDoc::RdU16BE(pkt + 14);
        l3Off = 16;
    } else if (linkType == 101 || linkType == 228 || linkType == 229) { // Raw IP
        if (capLen < 1) return;
        const uint8_t v = pkt[0] >> 4;
        ethType = (v == 4) ? 0x0800 : ((v == 6) ? 0x86DD : 0);
        l3Off = 0;
    } else if (linkType == 0 && capLen >= 4) { // BSD Loopback
        const uint32_t af = DetailBinarySysDoc::RdU32LE(pkt);
        ethType = (af == 2) ? 0x0800 : 0x86DD;
        l3Off = 4;
    }

    if (ethType == 0x0806 && l3Off + 28 <= capLen) { // ARP
        const uint8_t* arp = pkt + l3Off;
        const uint16_t oper = DetailBinarySysDoc::RdU16BE(arp + 6);
        wchar_t sIp[32] = {}, tIp[32] = {};
        swprintf_s(sIp, L"%u.%u.%u.%u", arp[14], arp[15], arp[16], arp[17]);
        swprintf_s(tIp, L"%u.%u.%u.%u", arp[24], arp[25], arp[26], arp[27]);
        outProto = L"ARP";
        outSrc = sIp;
        outDst = tIp;
        if (oper == 1) outInfo = std::wstring(L"Who has ") + tIp + L"? Tell " + sIp;
        else if (oper == 2) outInfo = std::wstring(sIp) + L" is at " + DetailBinarySysDoc::HexBytes(arp + 8, 6, L':');
        return;
    }

    uint8_t ipProto = 0;
    size_t l4Off = 0;

    if (ethType == 0x0800 && l3Off + 20 <= capLen) { // IPv4
        const uint8_t* ip = pkt + l3Off;
        const size_t ihl = static_cast<size_t>(ip[0] & 0x0Fu) * 4;
        if (ihl < 20 || l3Off + ihl > capLen) return;
        ipProto = ip[9];
        wchar_t sBuf[32] = {}, dBuf[32] = {};
        swprintf_s(sBuf, L"%u.%u.%u.%u", ip[12], ip[13], ip[14], ip[15]);
        swprintf_s(dBuf, L"%u.%u.%u.%u", ip[16], ip[17], ip[18], ip[19]);
        outSrc = sBuf;
        outDst = dBuf;
        outProto = L"IPv4";
        l4Off = l3Off + ihl;
    } else if (ethType == 0x86DD && l3Off + 40 <= capLen) { // IPv6
        const uint8_t* ip6 = pkt + l3Off;
        ipProto = ip6[6];
        auto fmtIp6 = [](const uint8_t* a) -> std::wstring {
            wchar_t b[64] = {};
            swprintf_s(b, L"%x:%x:%x:%x:%x:%x:%x:%x",
                DetailBinarySysDoc::RdU16BE(a + 0), DetailBinarySysDoc::RdU16BE(a + 2),
                DetailBinarySysDoc::RdU16BE(a + 4), DetailBinarySysDoc::RdU16BE(a + 6),
                DetailBinarySysDoc::RdU16BE(a + 8), DetailBinarySysDoc::RdU16BE(a + 10),
                DetailBinarySysDoc::RdU16BE(a + 12), DetailBinarySysDoc::RdU16BE(a + 14));
            return b;
        };
        outSrc = fmtIp6(ip6 + 8);
        outDst = fmtIp6(ip6 + 24);
        outProto = L"IPv6";
        l4Off = l3Off + 40;
    } else {
        return;
    }

    if (ipProto == 6 && l4Off + 20 <= capLen) { // TCP
        const uint8_t* tcp = pkt + l4Off;
        const uint16_t sp = DetailBinarySysDoc::RdU16BE(tcp + 0);
        const uint16_t dp = DetailBinarySysDoc::RdU16BE(tcp + 2);
        const uint32_t seq = DetailBinarySysDoc::RdU32BE(tcp + 4);
        const size_t doff = static_cast<size_t>(tcp[12] >> 4) * 4;
        const uint8_t flg = tcp[13];
        const uint16_t win = DetailBinarySysDoc::RdU16BE(tcp + 14);

        outProto = L"TCP";
        std::wstring fstr;
        if (flg & 0x02u) fstr += L"SYN, ";
        if (flg & 0x10u) fstr += L"ACK, ";
        if (flg & 0x08u) fstr += L"PSH, ";
        if (flg & 0x01u) fstr += L"FIN, ";
        if (flg & 0x04u) fstr += L"RST, ";
        if (fstr.size() >= 2) fstr.resize(fstr.size() - 2);

        outInfo = std::to_wstring(sp) + L" -> " + std::to_wstring(dp) + L" [" + fstr + L"] Seq=" + std::to_wstring(seq) + L" Win=" + std::to_wstring(win);

        if (doff >= 20 && l4Off + doff < capLen) {
            const uint8_t* app = pkt + l4Off + doff;
            const size_t appLen = capLen - (l4Off + doff);
            if (appLen >= 5 && (std::memcmp(app, "GET ", 4) == 0 || std::memcmp(app, "POST ", 5) == 0 || std::memcmp(app, "HTTP/", 5) == 0)) {
                outProto = L"HTTP";
                size_t eol = 0;
                while (eol < appLen && eol < 96 && app[eol] != '\r' && app[eol] != '\n') ++eol;
                outInfo = PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(app), eol));
            } else if (appLen >= 6 && app[0] == 0x16 && app[1] == 0x03) {
                outProto = L"TLS";
                outInfo += L" (TLS Handshake)";
            }
        }
    } else if (ipProto == 17 && l4Off + 8 <= capLen) { // UDP
        const uint8_t* udp = pkt + l4Off;
        const uint16_t sp = DetailBinarySysDoc::RdU16BE(udp + 0);
        const uint16_t dp = DetailBinarySysDoc::RdU16BE(udp + 2);
        const uint16_t ulen = DetailBinarySysDoc::RdU16BE(udp + 4);
        outProto = L"UDP";
        outInfo = std::to_wstring(sp) + L" -> " + std::to_wstring(dp) + L" Len=" + std::to_wstring(ulen);

        if ((sp == 53 || dp == 53 || sp == 5353 || dp == 5353) && l4Off + 8 + 12 <= capLen) {
            const uint8_t* dns = udp + 8;
            const size_t dnsLen = capLen - (l4Off + 8);
            const uint16_t txId  = DetailBinarySysDoc::RdU16BE(dns + 0);
            const uint16_t flags = DetailBinarySysDoc::RdU16BE(dns + 2);
            const uint16_t qdCnt = DetailBinarySysDoc::RdU16BE(dns + 4);
            outProto = (sp == 5353 || dp == 5353) ? L"mDNS" : L"DNS";
            std::string qname;
            if (qdCnt > 0 && dnsLen > 12) {
                size_t qp = 12;
                while (qp < dnsLen && dns[qp] != 0 && (dns[qp] & 0xC0u) == 0 && qname.size() < 200) {
                    const uint8_t lblLen = dns[qp++];
                    if (qp + lblLen > dnsLen) break;
                    if (!qname.empty()) qname.push_back('.');
                    qname.append(reinterpret_cast<const char*>(dns + qp), lblLen);
                    qp += lblLen;
                }
            }
            wchar_t txb[24] = {};
            swprintf_s(txb, L"0x%04X", txId);
            outInfo = std::wstring((flags & 0x8000u) ? L"Standard query response " : L"Standard query ") + txb +
                      (qname.empty() ? L"" : (L" " + PathUtils::Utf8ToWide(qname)));
        }
    } else if ((ipProto == 1 || ipProto == 58) && l4Off + 4 <= capLen) { // ICMP / ICMPv6
        const uint8_t icmpType = pkt[l4Off];
        const uint8_t icmpCode = pkt[l4Off + 1];
        outProto = (ipProto == 58) ? L"ICMPv6" : L"ICMP";
        if ((ipProto == 1 && icmpType == 8) || (ipProto == 58 && icmpType == 128)) outInfo = L"Echo (ping) request";
        else if ((ipProto == 1 && icmpType == 0) || (ipProto == 58 && icmpType == 129)) outInfo = L"Echo (ping) reply";
        else outInfo = L"Type=" + std::to_wstring(icmpType) + L" Code=" + std::to_wstring(icmpCode);
    }
}

} // namespace DetailPcap

} // namespace Formats
