#pragma once
// Mp3Audio.h — MPEG Audio + ID3v1/v2 + Xing/VBRI (.mp3) Inspector

namespace Formats {
namespace DetailMediaAndScoreDoc {

// ============================================================================
// 2. MPEG Audio + ID3v2.2 / v2.3 / v2.4 + ID3v1 + Xing/VBRI (.mp3)
// ============================================================================
inline std::wstring DecodeId3String(uint8_t enc, const uint8_t* p, size_t len) {
    if (len == 0) return {};
    if (enc == 0) {
        return Latin1OrCp1252ToWide(p, len);
    }
    if (enc == 1) {
        bool be = false;
        size_t off = 0;
        if (len >= 2) {
            if (p[0] == 0xFE && p[1] == 0xFF) { be = true; off = 2; }
            else if (p[0] == 0xFF && p[1] == 0xFE) { be = false; off = 2; }
        }
        return Utf16BytesToWide(p + off, len - off, be);
    }
    if (enc == 2) {
        return Utf16BytesToWide(p, len, true);
    }
    // enc == 3 (UTF-8) or fallback
    size_t actual = 0;
    while (actual < len && p[actual] != 0) ++actual;
    return PathUtils::Trim(PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(p), actual)));
}

inline size_t FindId3Terminator(uint8_t enc, const uint8_t* p, size_t len, size_t& outTermBytes) {
    if (enc == 1 || enc == 2) {
        outTermBytes = 2;
        for (size_t i = 0; i + 2 <= len; i += 2) {
            if (p[i] == 0 && p[i + 1] == 0) return i;
        }
        outTermBytes = 0;
        return len;
    }
    outTermBytes = 1;
    for (size_t i = 0; i < len; ++i) {
        if (p[i] == 0) return i;
    }
    outTermBytes = 0;
    return len;
}

struct Id3TagRow { std::wstring id; std::wstring label; std::wstring value; };

// ID3v1 genre numbers (0-79) and the Winamp additions up to 125, as TCON "(17)" / "17" and the ID3v1 byte use them
inline const wchar_t* Id3GenreName(int g) {
    static const wchar_t* const kNames[] = {
        L"Blues", L"Classic Rock", L"Country", L"Dance", L"Disco", L"Funk", L"Grunge", L"Hip-Hop", L"Jazz", L"Metal",
        L"New Age", L"Oldies", L"Other", L"Pop", L"R&B", L"Rap", L"Reggae", L"Rock", L"Techno", L"Industrial",
        L"Alternative", L"Ska", L"Death Metal", L"Pranks", L"Soundtrack", L"Euro-Techno", L"Ambient", L"Trip-Hop", L"Vocal", L"Jazz+Funk",
        L"Fusion", L"Trance", L"Classical", L"Instrumental", L"Acid", L"House", L"Game", L"Sound Clip", L"Gospel", L"Noise",
        L"Alternative Rock", L"Bass", L"Soul", L"Punk", L"Space", L"Meditative", L"Instrumental Pop", L"Instrumental Rock", L"Ethnic", L"Gothic",
        L"Darkwave", L"Techno-Industrial", L"Electronic", L"Pop-Folk", L"Eurodance", L"Dream", L"Southern Rock", L"Comedy", L"Cult", L"Gangsta",
        L"Top 40", L"Christian Rap", L"Pop/Funk", L"Jungle", L"Native American", L"Cabaret", L"New Wave", L"Psychedelic", L"Rave", L"Showtunes",
        L"Trailer", L"Lo-Fi", L"Tribal", L"Acid Punk", L"Acid Jazz", L"Polka", L"Retro", L"Musical", L"Rock & Roll", L"Hard Rock",
        L"Folk", L"Folk-Rock", L"National Folk", L"Swing", L"Fast Fusion", L"Bebop", L"Latin", L"Revival", L"Celtic", L"Bluegrass",
        L"Avantgarde", L"Gothic Rock", L"Progressive Rock", L"Psychedelic Rock", L"Symphonic Rock", L"Slow Rock", L"Big Band", L"Chorus", L"Easy Listening", L"Acoustic",
        L"Humour", L"Speech", L"Chanson", L"Opera", L"Chamber Music", L"Sonata", L"Symphony", L"Booty Bass", L"Primus", L"Porn Groove",
        L"Satire", L"Slow Jam", L"Club", L"Tango", L"Samba", L"Folklore", L"Ballad", L"Power Ballad", L"Rhythmic Soul", L"Freestyle",
        L"Duet", L"Punk Rock", L"Drum Solo", L"A Cappella", L"Euro-House", L"Dance Hall",
    };
    return (g >= 0 && g < static_cast<int>(sizeof(kNames) / sizeof(kNames[0]))) ? kNames[g] : nullptr;
}

inline bool AllDigits(const std::wstring& s) {
    if (s.empty() || s.size() > 3) return false;
    for (wchar_t c : s) if (c < L'0' || c > L'9') return false;
    return true;
}

// A TCON value: "17", "(17)", "(17)Rock" (ID3v2.3 refinement), "(RX)" remix, "(CR)" cover, or plain text
inline std::wstring Id3GenreText(const std::wstring& v) {
    std::vector<std::wstring> parts;
    size_t i = 0;
    while (i < v.size() && v[i] == L'(') {
        const size_t close = v.find(L')', i);
        if (close == std::wstring::npos || (i + 1 < v.size() && v[i + 1] == L'(')) break; // "((": text that starts with '('
        const std::wstring inner = v.substr(i + 1, close - i - 1);
        if (inner == L"RX") parts.push_back(L"Remix");
        else if (inner == L"CR") parts.push_back(L"Cover");
        else if (AllDigits(inner)) {
            const wchar_t* nm = Id3GenreName(std::stoi(inner));
            parts.push_back(nm ? nm : (L"Genre " + inner));
        } else {
            break;
        }
        i = close + 1;
    }
    std::wstring rest = PathUtils::Trim(v.substr(i));
    if (!rest.empty() && rest[0] == L'(' && rest.size() > 1 && rest[1] == L'(') rest.erase(0, 1);
    if (AllDigits(rest)) {
        const wchar_t* nm = Id3GenreName(std::stoi(rest));
        rest = nm ? nm : (L"Genre " + rest);
    }
    if (!rest.empty() && (parts.empty() || parts.back() != rest)) parts.push_back(rest);
    std::wstring outS;
    for (const auto& p : parts) outS += (outS.empty() ? L"" : L" / ") + p;
    return outS;
}

// Undoes ID3 unsynchronisation: a 0x00 written after every 0xFF
inline std::vector<uint8_t> Id3Resync(const uint8_t* p, size_t n) {
    std::vector<uint8_t> r;
    r.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        r.push_back(p[i]);
        if (p[i] == 0xFF && i + 1 < n && p[i + 1] == 0x00) ++i;
    }
    return r;
}

// The NUL-separated values of an ID3v2.4 text frame (v2.3 frames hold one)
inline std::vector<std::wstring> DecodeId3TextList(uint8_t enc, const uint8_t* p, size_t len) {
    std::vector<std::wstring> vals;
    size_t pos = 0;
    while (pos < len && vals.size() < 64) {
        size_t termBytes = 0;
        const size_t n = FindId3Terminator(enc, p + pos, len - pos, termBytes);
        std::wstring v = DecodeId3String(enc, p + pos, n);
        if (!v.empty()) vals.push_back(std::move(v));
        if (termBytes == 0) break;
        pos += n + termBytes;
        // UTF-16 values after the first carry their own BOM
    }
    return vals;
}

// One ID3v2.2 / 2.3 / 2.4 tag ("ID3" header at d; avail bytes of it at hand) as rows of frame id, field and value.
// Unsynchronisation (tag-wide, and per frame in 2.4) is undone and zlib-compressed frames are inflated; encrypted
// frames show their size. Returns the major version, 0 for no tag.
inline uint8_t ParseId3v2Tag(const uint8_t* d, size_t avail, std::vector<Id3TagRow>& rows) {
    if (!d || avail < 10 || std::memcmp(d, "ID3", 3) != 0 || d[3] < 2 || d[3] > 4 || d[4] == 0xFF ||
        (d[6] & 0x80) != 0 || (d[7] & 0x80) != 0 || (d[8] & 0x80) != 0 || (d[9] & 0x80) != 0) {
        return 0;
    }
    const uint8_t major = d[3];
    const uint8_t tagFlags = d[5];
    const uint32_t tagSize = (static_cast<uint32_t>(d[6] & 0x7F) << 21) | (static_cast<uint32_t>(d[7] & 0x7F) << 14) |
                             (static_cast<uint32_t>(d[8] & 0x7F) << 7) | static_cast<uint32_t>(d[9] & 0x7F);
    const size_t tagEnd = static_cast<size_t>(std::min<uint64_t>(avail, 10ULL + tagSize));
    const uint8_t* body = d + 10;
    size_t bodyLen = tagEnd - 10;
    std::vector<uint8_t> resynced;
    if ((tagFlags & 0x80) != 0 && major < 4) { // 2.2 / 2.3: the whole tag body is unsynchronised
        resynced = Id3Resync(body, bodyLen);
        body = resynced.data();
        bodyLen = resynced.size();
    }

    size_t pos = 0;
    if ((tagFlags & 0x40) != 0 && major >= 3 && pos + 4 <= bodyLen) {
        const uint32_t extSz = (major == 4)
            ? ((static_cast<uint32_t>(body[0] & 0x7F) << 21) | (static_cast<uint32_t>(body[1] & 0x7F) << 14) |
               (static_cast<uint32_t>(body[2] & 0x7F) << 7) | static_cast<uint32_t>(body[3] & 0x7F))
            : DetailBinarySysDoc::RdU32BE(body);
        pos += (major == 4) ? extSz : (4ULL + extSz);
    }

    auto mapFrameName = [](const std::string& id) -> std::wstring {
        if (id == "TIT2" || id == "TT2") return L"Title";
        if (id == "TIT3" || id == "TT3") return L"Subtitle";
        if (id == "TPE1" || id == "TP1") return L"Artist";
        if (id == "TPE2" || id == "TP2") return L"Album Artist";
        if (id == "TPE3" || id == "TP3") return L"Conductor";
        if (id == "TALB" || id == "TAL") return L"Album";
        if (id == "TYER" || id == "TYE" || id == "TDRC") return L"Year / Date";
        if (id == "TCON" || id == "TCO") return L"Genre";
        if (id == "TRCK" || id == "TRK") return L"Track Number";
        if (id == "TPOS" || id == "TPA") return L"Disc Number";
        if (id == "TCOM" || id == "TCM") return L"Composer";
        if (id == "TEXT" || id == "TXT") return L"Lyricist";
        if (id == "TBPM" || id == "TBP") return L"BPM";
        if (id == "TKEY" || id == "TKE") return L"Initial Key";
        if (id == "TLEN" || id == "TLE") return L"Length (ms)";
        if (id == "TPUB" || id == "TPB") return L"Publisher";
        if (id == "TCOP" || id == "TCR") return L"Copyright";
        if (id == "TSRC" || id == "TRC") return L"ISRC";
        if (id == "TENC" || id == "TEN") return L"Encoded By";
        if (id == "TSSE" || id == "TSS") return L"Encoder";
        if (id == "COMM" || id == "COM") return L"Comment";
        if (id == "USLT" || id == "ULT") return L"Lyrics";
        if (id == "TXXX" || id == "TXX") return L"User Text";
        if (id == "APIC" || id == "PIC") return L"Cover Art";
        if (id == "POPM" || id == "POP") return L"Rating";
        if (id == "PCNT" || id == "CNT") return L"Play Count";
        if (id == "WXXX" || id == "WXX") return L"User URL";
        if (id == "WOAR" || id == "WAR") return L"Artist URL";
        if (id == "WOAF" || id == "WAF") return L"Audio File URL";
        if (id == "WOAS" || id == "WAS") return L"Source URL";
        if (id == "WCOM" || id == "WCM") return L"Commercial URL";
        if (id == "WCOP" || id == "WCP") return L"Copyright URL";
        if (id == "WPUB" || id == "WPB") return L"Publisher URL";
        return PathUtils::Utf8ToWide(id);
    };

    const size_t hdrLen = (major == 2) ? 6 : 10;
    while (pos + hdrLen <= bodyLen && rows.size() < 256) {
        const uint8_t* fp = body + pos;
        if (fp[0] == 0) break; // padding
        const size_t idLen = (major == 2) ? 3 : 4;
        bool validId = true;
        for (size_t k = 0; k < idLen; ++k) {
            if (!((fp[k] >= 'A' && fp[k] <= 'Z') || (fp[k] >= '0' && fp[k] <= '9'))) { validId = false; break; }
        }
        if (!validId) break;

        const std::string fid(reinterpret_cast<const char*>(fp), idLen);
        uint32_t fSize = 0;
        uint16_t fFlags = 0;
        if (major == 2) {
            fSize = (static_cast<uint32_t>(fp[3]) << 16) | (static_cast<uint32_t>(fp[4]) << 8) | fp[5];
        } else if (major == 4) {
            if ((fp[4] & 0x80) == 0 && (fp[5] & 0x80) == 0 && (fp[6] & 0x80) == 0 && (fp[7] & 0x80) == 0) {
                fSize = (static_cast<uint32_t>(fp[4] & 0x7F) << 21) | (static_cast<uint32_t>(fp[5] & 0x7F) << 14) |
                        (static_cast<uint32_t>(fp[6] & 0x7F) << 7) | static_cast<uint32_t>(fp[7] & 0x7F);
            } else {
                fSize = DetailBinarySysDoc::RdU32BE(fp + 4); // some writers put plain sizes into 2.4 frames
            }
            fFlags = DetailBinarySysDoc::RdU16BE(fp + 8);
        } else {
            fSize = DetailBinarySysDoc::RdU32BE(fp + 4);
            fFlags = DetailBinarySysDoc::RdU16BE(fp + 8);
        }
        pos += hdrLen;
        if (fSize == 0 || fSize > bodyLen - pos) break;
        const uint8_t* payload = body + pos;
        size_t pLen = fSize;
        pos += fSize;

        // Frame format flags: 2.3 compression 0x0080 (+4-byte size), encryption 0x0040 (+1), grouping 0x0020 (+1);
        // 2.4 grouping 0x0040 (+1), compression 0x0008, encryption 0x0004 (+1), unsynchronisation 0x0002, data
        // length indicator 0x0001 (+4)
        bool compressed = false, encrypted = false, unsync = false;
        size_t skip = 0;
        if (major == 3) {
            compressed = (fFlags & 0x0080u) != 0;
            encrypted = (fFlags & 0x0040u) != 0;
            skip = (compressed ? 4u : 0u) + (encrypted ? 1u : 0u) + ((fFlags & 0x0020u) ? 1u : 0u);
        } else if (major == 4) {
            compressed = (fFlags & 0x0008u) != 0;
            encrypted = (fFlags & 0x0004u) != 0;
            unsync = (fFlags & 0x0002u) != 0 || (tagFlags & 0x80) != 0;
            skip = ((fFlags & 0x0040u) ? 1u : 0u) + (encrypted ? 1u : 0u) + ((fFlags & 0x0001u) ? 4u : 0u);
        }
        const std::wstring wId = PathUtils::Utf8ToWide(fid);
        const std::wstring label = mapFrameName(fid);
        if (skip >= pLen) continue;
        payload += skip;
        pLen -= skip;
        if (encrypted) {
            rows.push_back({ wId, label, L"(encrypted, " + PathUtils::FormatByteSize(pLen) + L")" });
            continue;
        }
        std::vector<uint8_t> frameBuf;
        if (unsync) {
            frameBuf = Id3Resync(payload, pLen);
            payload = frameBuf.data();
            pLen = frameBuf.size();
        }
        if (compressed) {
            std::vector<uint8_t> inflated;
            if (!ZipDeflate::InflateZlib(payload, pLen, inflated, 16u << 20) || inflated.empty()) {
                rows.push_back({ wId, label, L"(compressed, " + PathUtils::FormatByteSize(pLen) + L")" });
                continue;
            }
            frameBuf.swap(inflated);
            payload = frameBuf.data();
            pLen = frameBuf.size();
        }
        if (pLen == 0) continue;

        if (fid == "TXXX" || fid == "TXX") {
            const uint8_t enc = payload[0];
            size_t termBytes = 0;
            const size_t descLen = FindId3Terminator(enc, payload + 1, pLen - 1, termBytes);
            const std::wstring desc = DecodeId3String(enc, payload + 1, descLen);
            const size_t valOff = 1 + descLen + termBytes;
            const std::wstring val = (valOff < pLen) ? DecodeId3String(enc, payload + valOff, pLen - valOff) : L"";
            rows.push_back({ wId, desc.empty() ? label : (L"TXXX:" + desc), val });
        } else if (fid == "COMM" || fid == "COM" || fid == "USLT" || fid == "ULT") {
            if (pLen >= 4) {
                const uint8_t enc = payload[0];
                const std::wstring lang = FixedAsciiField(payload + 1, 3);
                size_t termBytes = 0;
                const size_t descLen = FindId3Terminator(enc, payload + 4, pLen - 4, termBytes);
                const std::wstring desc = DecodeId3String(enc, payload + 4, descLen);
                const size_t txtOff = 4 + descLen + termBytes;
                std::wstring txt = (txtOff < pLen) ? DecodeId3String(enc, payload + txtOff, pLen - txtOff) : desc;
                if (txt.size() > 4000) { txt.resize(4000); txt += L"..."; }
                std::wstring lbl = label;
                if (!lang.empty()) lbl += L" [" + lang + L"]";
                if (!desc.empty() && txt != desc) lbl += L" (" + desc + L")";
                rows.push_back({ wId, lbl, txt });
            }
        } else if (fid == "APIC" || fid == "PIC") {
            const uint8_t enc = payload[0];
            std::wstring mime;
            size_t cursor = 1;
            if (fid == "PIC") {
                if (pLen < 6) continue;
                mime = L"image/" + PathUtils::ToLower(FixedAsciiField(payload + 1, 3));
                cursor = 4;
            } else {
                size_t nul = 0;
                while (cursor + nul < pLen && payload[cursor + nul] != 0) ++nul;
                mime = FixedAsciiField(payload + cursor, nul);
                cursor += nul + ((cursor + nul < pLen) ? 1 : 0);
            }
            const uint8_t picType = (cursor < pLen) ? payload[cursor++] : 0;
            size_t termBytes = 0;
            const size_t descLen = (cursor < pLen) ? FindId3Terminator(enc, payload + cursor, pLen - cursor, termBytes) : 0;
            const size_t imgOff = cursor + descLen + termBytes;
            const size_t imgBytes = (imgOff <= pLen) ? (pLen - imgOff) : 0;
            rows.push_back({ wId, label,
                (mime.empty() ? L"image/binary" : mime) + L", type=" + std::to_wstring(picType) + L", " + PathUtils::FormatByteSize(imgBytes) });
        } else if (fid == "WXXX" || fid == "WXX") {
            const uint8_t enc = payload[0];
            size_t termBytes = 0;
            const size_t descLen = FindId3Terminator(enc, payload + 1, pLen - 1, termBytes);
            const std::wstring desc = DecodeId3String(enc, payload + 1, descLen);
            const size_t urlOff = 1 + descLen + termBytes;
            const std::wstring url = (urlOff < pLen) ? Latin1OrCp1252ToWide(payload + urlOff, pLen - urlOff) : L"";
            rows.push_back({ wId, desc.empty() ? label : (label + L" (" + desc + L")"), url });
        } else if (fid[0] == 'W') {
            rows.push_back({ wId, label, Latin1OrCp1252ToWide(payload, pLen) });
        } else if (fid == "POPM" || fid == "POP") {
            size_t nul = 0;
            while (nul < pLen && payload[nul] != 0) ++nul;
            if (nul + 1 < pLen) {
                const std::wstring who = Latin1OrCp1252ToWide(payload, nul);
                rows.push_back({ wId, label, std::to_wstring(payload[nul + 1]) + L" / 255" + (who.empty() ? L"" : L" (" + who + L")") });
                uint64_t plays = 0;
                for (size_t k = nul + 2; k < pLen && k < nul + 10; ++k) plays = (plays << 8) | payload[k];
                if (pLen > nul + 2) rows.push_back({ wId, L"Play Count", std::to_wstring(plays) });
            }
        } else if (fid == "PCNT" || fid == "CNT") {
            uint64_t plays = 0;
            for (size_t k = 0; k < pLen && k < 8; ++k) plays = (plays << 8) | payload[k];
            rows.push_back({ wId, label, std::to_wstring(plays) });
        } else if (fid[0] == 'T') {
            const uint8_t enc = payload[0];
            std::vector<std::wstring> vals = DecodeId3TextList(enc, payload + 1, pLen - 1);
            std::wstring val;
            for (auto& v : vals) {
                if (fid == "TCON" || fid == "TCO") v = Id3GenreText(v);
                if (!v.empty()) val += (val.empty() ? L"" : L" / ") + v;
            }
            if (!val.empty()) rows.push_back({ wId, label, val });
        } else {
            rows.push_back({ wId, label, PathUtils::FormatByteSize(pLen) });
        }
    }
    return major;
}

// Bytes an ID3v2 tag at d takes in the file (header, body and a 2.4 footer); 0 for none
inline uint64_t Id3v2TagTotalSize(const uint8_t* d, size_t avail) {
    if (!d || avail < 10 || std::memcmp(d, "ID3", 3) != 0 || d[3] < 2 || d[3] > 4 ||
        (d[6] & 0x80) != 0 || (d[7] & 0x80) != 0 || (d[8] & 0x80) != 0 || (d[9] & 0x80) != 0) {
        return 0;
    }
    const uint32_t tagSize = (static_cast<uint32_t>(d[6] & 0x7F) << 21) | (static_cast<uint32_t>(d[7] & 0x7F) << 14) |
                             (static_cast<uint32_t>(d[8] & 0x7F) << 7) | static_cast<uint32_t>(d[9] & 0x7F);
    return 10ULL + tagSize + ((d[3] == 4 && (d[5] & 0x10) != 0) ? 10u : 0u);
}

inline bool ParseMp3Audio(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 4) return false;

    std::vector<Id3TagRow> tagRows;
    const uint8_t id3Major = ParseId3v2Tag(raw.data(), raw.size(), tagRows);
    const bool hasId3v2 = id3Major != 0;
    const uint8_t id3Minor = hasId3v2 ? raw[4] : 0;
    const uint64_t id3Total = hasId3v2 ? Id3v2TagTotalSize(raw.data(), raw.size()) : 0;
    const uint64_t id3Size = id3Total;
    const size_t audioStart = static_cast<size_t>(std::min<uint64_t>(raw.size(), id3Total));

    // Trailing 128-byte ID3v1 tag (in the file's tail when the reader was handed only its start)
    const std::vector<uint8_t>& tailBytes = out.sourceTail.empty() ? raw : out.sourceTail;
    const uint64_t fileSize = std::max<uint64_t>(out.sourceFileSize, raw.size());
    bool hasId3v1 = false;
    if (tailBytes.size() >= 128 && std::memcmp(tailBytes.data() + tailBytes.size() - 128, "TAG", 3) == 0) {
        hasId3v1 = true;
        const uint8_t* t1 = tailBytes.data() + tailBytes.size() - 128;
        std::wstring title1   = Latin1OrCp1252ToWide(t1 + 3, 30);
        std::wstring artist1  = Latin1OrCp1252ToWide(t1 + 33, 30);
        std::wstring album1   = Latin1OrCp1252ToWide(t1 + 63, 30);
        std::wstring year1    = Latin1OrCp1252ToWide(t1 + 93, 4);
        std::wstring comment1 = Latin1OrCp1252ToWide(t1 + 97, (t1[125] == 0 && t1[126] != 0) ? 28 : 30);
        if (!hasId3v2 || tagRows.empty()) {
            if (!title1.empty())   tagRows.push_back({ L"ID3v1", L"Title", title1 });
            if (!artist1.empty())  tagRows.push_back({ L"ID3v1", L"Artist", artist1 });
            if (!album1.empty())   tagRows.push_back({ L"ID3v1", L"Album", album1 });
            if (!year1.empty())    tagRows.push_back({ L"ID3v1", L"Year", year1 });
            if (!comment1.empty()) tagRows.push_back({ L"ID3v1", L"Comment", comment1 });
            if (t1[125] == 0 && t1[126] != 0) {
                tagRows.push_back({ L"ID3v1.1", L"Track Number", std::to_wstring(t1[126]) });
            }
            if (t1[127] != 0xFF) {
                const wchar_t* gname = Id3GenreName(t1[127]);
                tagRows.push_back({ L"ID3v1", L"Genre", gname ? std::wstring(gname) : (L"Genre " + std::to_wstring(t1[127])) });
            }
        }
    }

    // Scan for MPEG Audio Frame Sync
    static const int kBitratesMpeg1[3][16] = {
        { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0 }, // Layer I
        { 0, 32, 48, 56,  64,  80,  96, 112, 128, 160, 192, 224, 256, 320, 384, 0 }, // Layer II
        { 0, 32, 40, 48,  56,  64,  80,  96, 112, 128, 160, 192, 224, 256, 320, 0 }  // Layer III
    };
    static const int kBitratesMpeg2[3][16] = {
        { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0 },    // Layer I
        { 0,  8, 16, 24, 32, 40, 48,  56,  64,  80,  96, 112, 128, 144, 160, 0 },    // Layer II
        { 0,  8, 16, 24, 32, 40, 48,  56,  64,  80,  96, 112, 128, 144, 160, 0 }     // Layer III
    };
    static const int kSampleRatesMpeg1[4] = { 44100, 48000, 32000, 0 };

    auto decodeFrameAt = [&](size_t off, int& outVerBits, int& outLayerNum, int& outKbps, int& outHz, int& outChanMode, size_t& outFrameLen) -> bool {
        if (off + 4 > raw.size()) return false;
        uint32_t h = DetailBinarySysDoc::RdU32BE(raw.data() + off);
        if ((h & 0xFFE00000u) != 0xFFE00000u) return false;
        int verBits = static_cast<int>((h >> 19) & 3u);
        int layBits = static_cast<int>((h >> 17) & 3u);
        int brIdx   = static_cast<int>((h >> 12) & 0xFu);
        int srIdx   = static_cast<int>((h >> 10) & 3u);
        int pad     = static_cast<int>((h >> 9) & 1u);
        int chMode  = static_cast<int>((h >> 6) & 3u);
        if (verBits == 1 || layBits == 0 || brIdx == 0 || brIdx == 15 || srIdx == 3) return false;

        int layerNum = (layBits == 3) ? 1 : ((layBits == 2) ? 2 : 3);
        int kbps = (verBits == 3) ? kBitratesMpeg1[layerNum - 1][brIdx] : kBitratesMpeg2[layerNum - 1][brIdx];
        int hz = kSampleRatesMpeg1[srIdx];
        if (verBits == 2) hz /= 2;
        else if (verBits == 0) hz /= 4;
        if (kbps <= 0 || hz <= 0) return false;

        size_t fLen = 0;
        if (layerNum == 1) {
            fLen = (static_cast<size_t>(12 * kbps * 1000 / hz) + static_cast<size_t>(pad)) * 4;
        } else {
            int coef = (layerNum == 3 && verBits != 3) ? 72 : 144;
            fLen = static_cast<size_t>(coef * kbps * 1000 / hz) + static_cast<size_t>(pad);
        }
        if (fLen < 24) return false;

        outVerBits = verBits;
        outLayerNum = layerNum;
        outKbps = kbps;
        outHz = hz;
        outChanMode = chMode;
        outFrameLen = fLen;
        return true;
    };

    bool foundFrame = false;
    size_t frameOff = 0;
    int mpegVerBits = 3, layerNum = 3, bitrateKbps = 0, sampleRateHz = 0, chanMode = 0;
    size_t firstFrameLen = 0;

    // Frames are looked for in the bytes at hand; the audio itself runs to the end of the file (less an ID3v1 tag)
    const size_t audioLimit = (hasId3v1 && out.sourceTail.empty() && raw.size() >= 128) ? (raw.size() - 128) : raw.size();
    const uint64_t audioEnd = fileSize - (hasId3v1 ? 128u : 0u);
    const size_t scanMax = std::min<size_t>(audioLimit, audioStart + 131072);
    size_t fallbackOff = 0;
    bool hasFallback = false;

    for (size_t off = audioStart; off + 4 <= scanMax; ++off) {
        if (raw[off] != 0xFF || (raw[off + 1] & 0xE0) != 0xE0) continue;
        int vb = 0, ln = 0, kb = 0, hz = 0, cm = 0;
        size_t fl = 0;
        if (!decodeFrameAt(off, vb, ln, kb, hz, cm, fl)) continue;
        if (!hasFallback) {
            hasFallback = true;
            fallbackOff = off;
        }
        // Confirm next frame sync if file has room; otherwise accept at EOF or when ID3 tag already verified MP3
        if (off + fl + 4 <= audioLimit) {
            int vb2 = 0, ln2 = 0, kb2 = 0, hz2 = 0, cm2 = 0;
            size_t fl2 = 0;
            if (decodeFrameAt(off + fl, vb2, ln2, kb2, hz2, cm2, fl2) && vb2 == vb && ln2 == ln && hz2 == hz) {
                foundFrame = true;
                frameOff = off;
                mpegVerBits = vb; layerNum = ln; bitrateKbps = kb; sampleRateHz = hz; chanMode = cm; firstFrameLen = fl;
                break;
            }
        } else {
            foundFrame = true;
            frameOff = off;
            mpegVerBits = vb; layerNum = ln; bitrateKbps = kb; sampleRateHz = hz; chanMode = cm; firstFrameLen = fl;
            break;
        }
    }
    if (!foundFrame && hasFallback && (hasId3v2 || hasId3v1)) {
        foundFrame = decodeFrameAt(fallbackOff, mpegVerBits, layerNum, bitrateKbps, sampleRateHz, chanMode, firstFrameLen);
        frameOff = fallbackOff;
    }

    if (!hasId3v2 && !foundFrame) return false;

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"MPEG Audio / ID3 Inspector (.mp3)";

    SpreadsheetSheet info;
    info.name = L"Audio_&_Tags";
    info.rows.push_back({ L"Property", L"Value" });
    info.rows.push_back({ L"File Size", PathUtils::FormatByteSize(fileSize) });

    if (hasId3v2) {
        info.rows.push_back({ L"ID3v2 Tag", L"ID3v2." + std::to_wstring(id3Major) + L"." + std::to_wstring(id3Minor) +
            L" (" + PathUtils::FormatByteSize(id3Size) + L")" });
    }
    if (hasId3v1) {
        info.rows.push_back({ L"ID3v1 Footer", L"Present (128 B)" });
    }

    if (foundFrame) {
        std::wstring verStr = (mpegVerBits == 3) ? L"MPEG-1" : ((mpegVerBits == 2) ? L"MPEG-2" : L"MPEG-2.5");
        std::wstring layStr = (layerNum == 1) ? L"Layer I" : ((layerNum == 2) ? L"Layer II" : L"Layer III");
        std::wstring chStr  = (chanMode == 0) ? L"Stereo" : ((chanMode == 1) ? L"Joint Stereo" : ((chanMode == 2) ? L"Dual Channel" : L"Mono"));

        // Check Xing / Info / VBRI VBR header
        uint32_t vbrFrames = 0;
        uint32_t vbrBytes = 0;
        std::wstring rateMode = L"CBR";
        const size_t fEnd = std::min<size_t>(raw.size(), frameOff + firstFrameLen);
        for (size_t p = frameOff + 4; p + 16 <= fEnd && p <= frameOff + 64; ++p) {
            if (std::memcmp(raw.data() + p, "Xing", 4) == 0 || std::memcmp(raw.data() + p, "Info", 4) == 0) {
                rateMode = (std::memcmp(raw.data() + p, "Xing", 4) == 0) ? L"VBR (Xing)" : L"CBR (Info)";
                uint32_t xFlags = DetailBinarySysDoc::RdU32BE(raw.data() + p + 4);
                size_t xp = p + 8;
                if ((xFlags & 1u) != 0 && xp + 4 <= fEnd) { vbrFrames = DetailBinarySysDoc::RdU32BE(raw.data() + xp); xp += 4; }
                if ((xFlags & 2u) != 0 && xp + 4 <= fEnd) { vbrBytes = DetailBinarySysDoc::RdU32BE(raw.data() + xp); }
                break;
            }
            if (std::memcmp(raw.data() + p, "VBRI", 4) == 0 && p + 18 <= fEnd) {
                rateMode = L"VBR (Fraunhofer VBRI)";
                vbrBytes  = DetailBinarySysDoc::RdU32BE(raw.data() + p + 10);
                vbrFrames = DetailBinarySysDoc::RdU32BE(raw.data() + p + 14);
                break;
            }
        }

        double durationSec = 0.0;
        int samplesPerFrame = (layerNum == 1) ? 384 : ((layerNum == 3 && mpegVerBits != 3) ? 576 : 1152);
        if (vbrFrames > 0 && sampleRateHz > 0) {
            durationSec = (static_cast<double>(vbrFrames) * samplesPerFrame) / static_cast<double>(sampleRateHz);
            if (durationSec > 0.0) {
                uint64_t streamBytes = (vbrBytes > 0) ? vbrBytes : (audioEnd > frameOff ? (audioEnd - frameOff) : 0);
                bitrateKbps = static_cast<int>((static_cast<double>(streamBytes) * 8.0) / (durationSec * 1000.0) + 0.5);
            }
        } else if (bitrateKbps > 0 && audioEnd > frameOff) {
            durationSec = (static_cast<double>(audioEnd - frameOff) * 8.0) / (static_cast<double>(bitrateKbps) * 1000.0);
        }

        info.rows.push_back({ L"Codec Profile", verStr + L" " + layStr });
        info.rows.push_back({ L"Bitrate", std::to_wstring(bitrateKbps) + L" kbps (" + rateMode + L")" });
        info.rows.push_back({ L"Sample Rate", std::to_wstring(sampleRateHz) + L" Hz" });
        info.rows.push_back({ L"Channel Mode", chStr });
        info.rows.push_back({ L"Duration", FormatDurationSec(durationSec) });
        info.rows.push_back({ L"First Frame Offset", std::to_wstring(frameOff) + L" B (len " + std::to_wstring(firstFrameLen) + L" B)" });
        if (vbrFrames > 0) {
            info.rows.push_back({ L"VBR Frame Count", std::to_wstring(vbrFrames) });
        }
    }

    for (const auto& tr : tagRows) {
        info.rows.push_back({ tr.label + L" [" + tr.id + L"]", tr.value });
    }
    FinalizeSheetCols(info);
    out.sheets.push_back(std::move(info));

    if (!tagRows.empty()) {
        SpreadsheetSheet frames;
        frames.name = L"ID3_Frames";
        frames.rows.push_back({ L"Frame ID", L"Field", L"Value" });
        for (const auto& tr : tagRows) {
            frames.rows.push_back({ tr.id, tr.label, tr.value });
        }
        FinalizeSheetCols(frames);
        out.sheets.push_back(std::move(frames));
    }

    out.valid = true;
    return true;
}

} // namespace DetailMediaAndScoreDoc

inline bool ParseMp3AudioDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) { return DetailMediaAndScoreDoc::ParseMp3Audio(raw, out); }

} // namespace Formats
