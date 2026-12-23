#pragma once
// UnixMbox.h - Unix Mailbox Archive (.mbox): every message of the file is counted and listed (date, sender, subject,
// size), reading on from the file itself past the bytes handed to the reader (up to 1 GB); the first 64 messages
// follow in full (headers, MIME parts, attachments). A message starts at a "From " envelope line followed by a
// header line, so a body line "From ..." that mboxo left unescaped does not split a message.

namespace Formats {

namespace DetailMbox {

// A header field line: a name of printable characters other than ':' and space, then ':'
inline bool LooksLikeHeaderLine(std::string_view ln) {
    size_t i = 0;
    while (i < ln.size() && i < 80) {
        const unsigned char c = static_cast<unsigned char>(ln[i]);
        if (c == ':') return i > 0;
        if (c <= 32 || c >= 127) return false;
        ++i;
    }
    return false;
}

// Is the line starting at p (just after a line break, or at 0) a message's "From " envelope?
inline bool IsEnvelopeAt(std::string_view sv, size_t p) {
    if (sv.compare(p, 5, "From ") != 0) return false;
    const size_t nl = sv.find('\n', p);
    if (nl == std::string_view::npos) return true; // the chunk ends here: trust the envelope
    if (nl - p < 7) return false;                     // "From x": an envelope has a sender and a date
    const size_t next = nl + 1;
    if (next >= sv.size()) return true;
    size_t e = sv.find('\n', next);
    if (e == std::string_view::npos) e = sv.size();
    std::string_view ln = sv.substr(next, e - next);
    if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
    return LooksLikeHeaderLine(ln);
}

} // namespace DetailMbox

inline bool ParseUnixMboxDoc(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 8) return false;
    size_t checkLen = std::min<size_t>(raw.size(), 4096);
    size_t nulCount = 0;
    for (size_t i = 0; i < checkLen; ++i) if (raw[i] == 0) ++nulCount;
    if (nulCount * 50 > checkLen) return false;

    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    out.kind = OfficeFileKind::WordDocx;
    out.isSpreadsheet = false;
    out.formatTitle = L"Unix Mailbox Archive (.mbox)";

    // A single message without an envelope: shown as one e-mail
    if (!DetailMbox::IsEnvelopeAt(sv, 0) && sv.find("\nFrom ") == std::string_view::npos) {
        if (!DetailMediaAndScoreDoc::ParseSingleEmailMessage(sv, 0, out) || out.paragraphs.empty()) return false;
        DetailMediaAndScoreDoc::ComputeDocCounts(out);
        out.valid = true;
        return true;
    }

    // 1. Message starts over the whole file (in 8 MB windows overlapping by one line's worth)
    SourceBytes src(raw, out);
    constexpr uint64_t kScanLimit = 1ULL << 30;
    constexpr size_t kMaxMessages = 200000;
    const uint64_t scanEnd = std::min<uint64_t>(src.Size(), kScanLimit);
    std::vector<uint64_t> starts;
    {
        constexpr size_t kWindow = 8u << 20, kOverlap = 4096;
        std::vector<uint8_t> buf;
        uint64_t off = 0;
        while (off < scanEnd && starts.size() < kMaxMessages) {
            size_t got = 0;
            const uint8_t* p = src.ReadSome(off, kWindow, kWindow, buf, got);
            if (!p || got == 0) break;
            const std::string_view w(reinterpret_cast<const char*>(p), got);
            if (off == 0 && DetailMbox::IsEnvelopeAt(w, 0)) starts.push_back(0);
            // Only boundaries before the overlap count here (the next window sees the rest with their next line)
            const bool lastWindow = off + got >= scanEnd;
            const size_t limit = lastWindow ? got : got - std::min<size_t>(got, kOverlap);
            for (size_t q = w.find("\nFrom "); q != std::string_view::npos && q < limit && starts.size() < kMaxMessages;
                 q = w.find("\nFrom ", q + 1)) {
                if (DetailMbox::IsEnvelopeAt(w, q + 1) && off + q + 1 < scanEnd) {
                    if (starts.empty() || starts.back() < off + q + 1) starts.push_back(off + q + 1);
                }
            }
            if (lastWindow) break;
            off += limit;
        }
    }
    if (starts.empty()) return false;
    const bool cutShort = scanEnd < src.Size() || starts.size() >= kMaxMessages;

    // 2. The list: date, sender, subject and size of each message, from its header block only
    constexpr size_t kListed = 5000, kFull = 64;
    out.paragraphs.push_back({ L"Mailbox: " + std::to_wstring(starts.size()) + (cutShort ? L"+" : L"") + L" messages", 1, false, false });
    if (starts.size() > kFull) {
        out.paragraphs.push_back({ L"All listed below; the first " + std::to_wstring(kFull) + L" follow in full", 3, false, false });
    }
    if (cutShort) {
        out.paragraphs.push_back({ L"(only the first " + PathUtils::FormatByteSize(scanEnd) + L" of the file looked at)", 3, false, false });
    }
    std::vector<uint8_t> hbuf;
    for (size_t k = 0; k < starts.size() && k < kListed; ++k) {
        const uint64_t endOff = (k + 1 < starts.size()) ? starts[k + 1] : src.Size();
        size_t got = 0;
        const uint8_t* hp = src.ReadSome(starts[k], endOff - starts[k], 32u * 1024u, hbuf, got);
        if (!hp) break;
        std::string_view msg(reinterpret_cast<const char*>(hp), got);
        const size_t envEnd = msg.find('\n');
        msg = (envEnd == std::string_view::npos) ? std::string_view() : msg.substr(envEnd + 1);
        std::string_view hdrBlock, bodyBlock;
        DetailMediaAndScoreDoc::SplitMimeEntity(msg, hdrBlock, bodyBlock);
        const auto headers = DetailMediaAndScoreDoc::ParseMimeHeaders(hdrBlock);
        const std::wstring date = DetailMediaAndScoreDoc::DecodeRfc2047Header(DetailMediaAndScoreDoc::MimeHeader(headers, "date"));
        const std::wstring from = DetailMediaAndScoreDoc::DecodeRfc2047Header(DetailMediaAndScoreDoc::MimeHeader(headers, "from"));
        const std::wstring subj = DetailMediaAndScoreDoc::DecodeRfc2047Header(DetailMediaAndScoreDoc::MimeHeader(headers, "subject"));
        std::wstring line = L"#" + std::to_wstring(k + 1) + L"  " + (date.empty() ? L"-" : date) + L"  |  " +
                            (from.empty() ? L"-" : from) + L"  |  " + (subj.empty() ? L"(no subject)" : subj) +
                            L"  (" + PathUtils::FormatByteSize(endOff - starts[k]) + L")";
        out.paragraphs.push_back({ std::move(line), 3, false, false });
    }
    if (starts.size() > kListed) {
        out.paragraphs.push_back({ L"... and " + std::to_wstring(starts.size() - kListed) + L" more", 3, false, false });
    }

    // 3. The first messages in full
    std::vector<uint8_t> mbuf;
    int parsedCount = 0;
    for (size_t k = 0; k < starts.size() && k < kFull; ++k) {
        const uint64_t endOff = (k + 1 < starts.size()) ? starts[k + 1] : src.Size();
        size_t got = 0;
        const uint8_t* mp = src.ReadSome(starts[k], endOff - starts[k], 16u << 20, mbuf, got);
        if (!mp) break;
        // ParseSingleEmailMessage draws the separator line before every message but the first
        if (DetailMediaAndScoreDoc::ParseSingleEmailMessage(std::string_view(reinterpret_cast<const char*>(mp), got),
                                                            parsedCount + 1, out)) {
            ++parsedCount;
        }
    }
    if (parsedCount == 0) return false;
    if (!cutShort && !src.ReadFailed()) out.sourceReadFully = true;
    DetailMediaAndScoreDoc::ComputeDocCounts(out);
    out.valid = true;
    return true;
}

} // namespace Formats
