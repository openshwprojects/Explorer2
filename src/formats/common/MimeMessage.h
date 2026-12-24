#pragma once
// MimeMessage.h — MIME entities (RFC 2045-2047, 2231) and one e-mail message as a document
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailMediaAndScoreDoc {

// ---- MIME (RFC 2045-2047, 2231) ----

// Header block / body of an entity, split at the first empty line
inline void SplitMimeEntity(std::string_view entity, std::string_view& headers, std::string_view& body) {
    size_t crlf = entity.find("\r\n\r\n"), lf = entity.find("\n\n");
    size_t end = crlf, sep = 4;
    if (lf != std::string_view::npos && (crlf == std::string_view::npos || lf < crlf)) { end = lf; sep = 2; }
    if (entity.rfind("\r\n", 0) == 0 || entity.rfind("\n", 0) == 0) { // no headers at all
        headers = {};
        body = entity.substr(entity[0] == '\r' ? 2 : 1);
        return;
    }
    headers = (end == std::string_view::npos) ? entity : entity.substr(0, end);
    body = (end == std::string_view::npos) ? std::string_view() : entity.substr(end + sep);
}

// Header fields (lower-case names), folded lines unfolded
inline std::vector<std::pair<std::string, std::string>> ParseMimeHeaders(std::string_view block) {
    std::vector<std::pair<std::string, std::string>> headers;
    size_t ls = 0;
    while (ls < block.size() && headers.size() < 512) {
        size_t le = block.find('\n', ls);
        if (le == std::string_view::npos) le = block.size();
        std::string_view line = block.substr(ls, le - ls);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        ls = (le < block.size()) ? (le + 1) : block.size();
        if (line.empty()) continue;
        if ((line[0] == ' ' || line[0] == '\t') && !headers.empty()) {
            headers.back().second.push_back(' ');
            size_t t = 0;
            while (t < line.size() && (line[t] == ' ' || line[t] == '\t')) ++t;
            headers.back().second.append(line.substr(t));
            continue;
        }
        size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0 || colon > 64) continue;
        bool validKey = true;
        for (size_t k = 0; k < colon; ++k) {
            unsigned char ch = static_cast<unsigned char>(line[k]);
            if (ch <= 32 || ch >= 127) { validKey = false; break; }
        }
        if (!validKey) continue;
        std::string_view val = line.substr(colon + 1);
        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.remove_prefix(1);
        headers.push_back({ PathUtils::ToLowerAscii(line.substr(0, colon)), std::string(val) });
    }
    return headers;
}

inline std::string MimeHeader(const std::vector<std::pair<std::string, std::string>>& headers, std::string_view name) {
    for (const auto& kv : headers) {
        if (kv.first == name) return kv.second;
    }
    return {};
}

// A parameter of a structured field ("text/plain; charset=utf-8; name=\"a b.txt\""); RFC 2231 "name*=utf-8''a%20b"
// values are percent-decoded and their charset applied. Empty when absent.
inline std::wstring MimeParam(std::string_view value, std::string_view name) {
    size_t i = 0;
    bool inQuote = false;
    // walk the ';'-separated parameters after the first item
    while (i < value.size()) {
        if (value[i] == '"') inQuote = !inQuote;
        if (value[i] != ';' || inQuote) { ++i; continue; }
        ++i;
        while (i < value.size() && (value[i] == ' ' || value[i] == '\t')) ++i;
        size_t eq = value.find('=', i);
        if (eq == std::string_view::npos) break;
        std::string key = PathUtils::ToLowerAscii(PathUtils::TrimAscii(value.substr(i, eq - i)));
        size_t v = eq + 1;
        while (v < value.size() && (value[v] == ' ' || value[v] == '\t')) ++v;
        std::string val;
        if (v < value.size() && value[v] == '"') {
            ++v;
            while (v < value.size() && value[v] != '"') {
                if (value[v] == '\\' && v + 1 < value.size()) ++v;
                val.push_back(value[v++]);
            }
            if (v < value.size()) ++v;
        } else {
            while (v < value.size() && value[v] != ';' && value[v] != ' ' && value[v] != '\t') val.push_back(value[v++]);
        }
        i = v;
        if (key == name) return DecodeRfc2047Header(val); // (mailers often put encoded words in names)
        if (key.size() == name.size() + 1 && key.compare(0, name.size(), name) == 0 && key.back() == '*') {
            size_t q1 = val.find('\''), q2 = (q1 == std::string::npos) ? q1 : val.find('\'', q1 + 1);
            std::string charset = (q2 == std::string::npos) ? std::string() : val.substr(0, q1);
            std::string enc = (q2 == std::string::npos) ? val : val.substr(q2 + 1), bytes;
            auto hexv = [](char ch) {
                return (ch >= '0' && ch <= '9') ? ch - '0' : (ch >= 'a' && ch <= 'f') ? ch - 'a' + 10
                     : (ch >= 'A' && ch <= 'F') ? ch - 'A' + 10 : -1;
            };
            for (size_t k = 0; k < enc.size(); ++k) {
                int h1 = (enc[k] == '%' && k + 2 < enc.size()) ? hexv(enc[k + 1]) : -1;
                int h2 = (h1 >= 0) ? hexv(enc[k + 2]) : -1;
                if (h1 >= 0 && h2 >= 0) { bytes.push_back(static_cast<char>(h1 * 16 + h2)); k += 2; }
                else bytes.push_back(enc[k]);
            }
            return DecodeCharsetText(bytes, charset);
        }
    }
    return {};
}

struct MimeContent {
    std::wstring plain, html;
    std::vector<std::wstring> attachments;
};

// One entity: a multipart's parts are walked (8 levels at most); inline text/plain and text/html parts are
// collected, everything else (and text marked as an attachment) is listed with its name and size
inline void WalkMimeEntity(const std::vector<std::pair<std::string, std::string>>& headers, std::string_view body,
                           int depth, MimeContent& mc) {
    const std::string ctype = MimeHeader(headers, "content-type");
    std::string media = PathUtils::ToLowerAscii(PathUtils::TrimAscii(std::string_view(ctype).substr(0, ctype.find(';'))));
    if (media.empty()) media = "text/plain";
    const std::string disp = MimeHeader(headers, "content-disposition");
    const bool asAttachment = PathUtils::ToLowerAscii(disp).rfind("attachment", 0) == 0;

    if (media.rfind("multipart/", 0) == 0 && depth < 8) {
        const std::string boundary = PathUtils::WideToUtf8(MimeParam(ctype, "boundary"));
        if (boundary.empty()) return;
        const std::string delim = "--" + boundary;
        // delimiter lines start a line; the closing one ends with "--"
        size_t pos = 0;
        auto nextDelim = [&](size_t from) {
            size_t p = body.find(delim, from);
            while (p != std::string_view::npos && p > 0 && body[p - 1] != '\n') p = body.find(delim, p + 1);
            return p;
        };
        pos = nextDelim(0);
        while (pos != std::string_view::npos) {
            size_t after = pos + delim.size();
            if (body.compare(after, 2, "--") == 0) break; // closing delimiter
            size_t partStart = body.find('\n', after);
            if (partStart == std::string_view::npos) break;
            ++partStart;
            size_t next = nextDelim(partStart);
            size_t partEnd = (next == std::string_view::npos) ? body.size() : next;
            // the line break before a delimiter belongs to the delimiter
            if (partEnd > partStart && body[partEnd - 1] == '\n') --partEnd;
            if (partEnd > partStart && body[partEnd - 1] == '\r') --partEnd;
            std::string_view partHeaders, partBody;
            SplitMimeEntity(body.substr(partStart, partEnd - partStart), partHeaders, partBody);
            WalkMimeEntity(ParseMimeHeaders(partHeaders), partBody, depth + 1, mc);
            pos = next;
        }
        return;
    }

    const std::string cte = PathUtils::ToLowerAscii(PathUtils::TrimAscii(MimeHeader(headers, "content-transfer-encoding")));
    auto decoded = [&]() {
        if (cte == "base64") {
            auto b = DecodeBase64Media(body);
            return std::string(reinterpret_cast<const char*>(b.data()), b.size());
        }
        if (cte == "quoted-printable") return DecodeQuotedPrintable(body);
        return std::string(body);
    };
    const bool isText = media == "text/plain" || media == "text/html";
    if (isText && !asAttachment) {
        std::wstring text = DecodeCharsetText(decoded(), PathUtils::WideToUtf8(MimeParam(ctype, "charset")));
        std::wstring& dst = (media == "text/plain") ? mc.plain : mc.html;
        if (media == "text/html") {
            std::wstring joined;
            for (const auto& p : StripHtmlToParagraphs(text, 400)) {
                if (!joined.empty()) joined += L"\n";
                joined += p;
            }
            text = std::move(joined);
        } else {
            text = PathUtils::Trim(text);
        }
        constexpr size_t kMaxPartChars = 1u << 20; // one paragraph in the view: keep it to the first million characters
        if (text.size() > kMaxPartChars) {
            text.resize(kMaxPartChars);
            text += L"\n[…]";
        }
        if (!text.empty() && dst.size() < 4 * kMaxPartChars) {
            if (!dst.empty()) dst += L"\n\n";
            dst += text;
        }
        return;
    }
    std::wstring name = MimeParam(disp, "filename");
    if (name.empty()) name = MimeParam(ctype, "name");
    if (media == "message/rfc822") {
        std::string_view innerHeaders, innerBody;
        SplitMimeEntity(body, innerHeaders, innerBody);
        std::wstring subject = DecodeRfc2047Header(MimeHeader(ParseMimeHeaders(innerHeaders), "subject"));
        if (name.empty()) name = L"(attached message) " + subject;
    }
    if (name.empty()) name = L"(unnamed " + PathUtils::Utf8ToWide(media) + L")";
    if (mc.attachments.size() < 256) mc.attachments.push_back(name + L" (" + PathUtils::FormatByteSize(decoded().size()) + L")");
}


inline bool ParseSingleEmailMessage(std::string_view msgSv, int msgIndex, ParsedOfficeDocument& out) {
        // Skip optional "From " mbox envelope line
        std::wstring mboxEnvelope;
        if (msgSv.size() >= 5 && msgSv.substr(0, 5) == "From ") {
            size_t nl = msgSv.find('\n');
            if (nl == std::string_view::npos) return false;
            mboxEnvelope = PathUtils::Trim(PathUtils::Utf8ToWide(msgSv.substr(0, nl)));
            msgSv.remove_prefix(nl + 1);
        }

        std::string_view hdrBlock, bodyBlock;
        SplitMimeEntity(msgSv, hdrBlock, bodyBlock);

        const std::vector<std::pair<std::string, std::string>> headers = ParseMimeHeaders(hdrBlock);

        if (headers.empty() && mboxEnvelope.empty()) return false;
        bool hasKnownHdr = !mboxEnvelope.empty();
        for (const auto& kv : headers) {
            if (kv.first == "from" || kv.first == "to" || kv.first == "subject" || kv.first == "date" ||
                kv.first == "message-id" || kv.first == "mime-version" || kv.first == "content-type" || kv.first == "received")
            {
                hasKnownHdr = true;
                break;
            }
        }
        if (!hasKnownHdr) return false;

        auto getHdr = [&](const char* k) -> std::string {
            for (const auto& kv : headers) if (kv.first == k) return kv.second;
            return {};
        };

        std::wstring subject = DecodeRfc2047Header(getHdr("subject"));
        std::wstring from    = DecodeRfc2047Header(getHdr("from"));
        std::wstring to      = DecodeRfc2047Header(getHdr("to"));
        std::wstring cc      = DecodeRfc2047Header(getHdr("cc"));
        std::wstring date    = DecodeRfc2047Header(getHdr("date"));
        std::wstring msgId   = DecodeRfc2047Header(getHdr("message-id"));

        if (msgIndex > 0) {
            out.paragraphs.push_back({ L"────────────────────────────────────────", 2, false, false });
        }
        if (!subject.empty()) out.paragraphs.push_back({ L"Subject: " + subject, 1, false, false });
        else if (!mboxEnvelope.empty()) out.paragraphs.push_back({ mboxEnvelope, 1, false, false });
        if (!from.empty())  out.paragraphs.push_back({ L"From: " + from, 2, false, false });
        if (!to.empty())    out.paragraphs.push_back({ L"To: " + to, 2, false, false });
        if (!cc.empty())    out.paragraphs.push_back({ L"Cc: " + cc, 2, false, false });
        if (!date.empty())  out.paragraphs.push_back({ L"Date: " + date, 2, false, false });
        if (!msgId.empty()) out.paragraphs.push_back({ L"Message-ID: " + msgId, 3, false, false });

        MimeContent mc;
        WalkMimeEntity(headers, bodyBlock, 0, mc);
        for (const auto& a : mc.attachments) out.paragraphs.push_back({ L"Attachment: " + a, 3, true, false });
        const std::wstring& text = !mc.plain.empty() ? mc.plain : mc.html;
        if (!text.empty()) out.paragraphs.push_back({ text, 0, false, false });
        return true;
}

} // namespace DetailMediaAndScoreDoc
} // namespace Formats
