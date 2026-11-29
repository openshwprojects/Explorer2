#pragma once
// PuTTYPrivateKeyPpk.h — PuTTY Private Key v2 / v3 (.ppk) Cryptographic Metadata Inspector

namespace Formats {

inline bool ParsePuTTYPrivateKeyPpk(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    if (raw.size() < 40u) return false;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    size_t pos = 0u;
    std::string_view firstLine;
    if (!ReaderText::NextLineSv(sv, pos, firstLine)) return false;
    firstLine = ReaderText::TrimSv(firstLine);

    int ppkVer = 0;
    std::string_view keyAlg;
    if (firstLine.rfind("PuTTY-User-Key-File-2:", 0) == 0) {
        ppkVer = 2;
        keyAlg = ReaderText::TrimSv(firstLine.substr(22));
    } else if (firstLine.rfind("PuTTY-User-Key-File-3:", 0) == 0) {
        ppkVer = 3;
        keyAlg = ReaderText::TrimSv(firstLine.substr(22));
    } else {
        return false;
    }
    if (keyAlg.empty()) return false;

    std::string encryption, comment, kdfName, argonMem, argonPasses, argonPara, argonSalt, macHex;
    std::string pubB64;
    int privLineCount = 0;

    std::string_view ln;
    while (ReaderText::NextLineSv(sv, pos, ln)) {
        ln = ReaderText::TrimSv(ln);
        if (ln.empty()) continue;
        const size_t colon = ln.find(':');
        if (colon == std::string_view::npos) continue;
        std::string_view k = ReaderText::TrimSv(ln.substr(0, colon));
        std::string_view v = ReaderText::TrimSv(ln.substr(colon + 1u));

        if (ReaderText::AsciiEqCI(k, "Encryption"))          encryption.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Comment"))        comment.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Key-Derivation")) kdfName.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Argon2-Memory"))  argonMem.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Argon2-Passes"))  argonPasses.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Argon2-Parallelism")) argonPara.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Argon2-Salt"))    argonSalt.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Private-MAC") || ReaderText::AsciiEqCI(k, "Private-Hash")) macHex.assign(v);
        else if (ReaderText::AsciiEqCI(k, "Public-Lines")) {
            int nLines = 0;
            if (!ReaderText::ParseIntSv(v, nLines) || nLines <= 0 || nLines > 1024) return false;
            for (int i = 0; i < nLines; ++i) {
                std::string_view bln;
                if (!ReaderText::NextLineSv(sv, pos, bln)) return false;
                pubB64.append(ReaderText::TrimSv(bln));
            }
        } else if (ReaderText::AsciiEqCI(k, "Private-Lines")) {
            if (!ReaderText::ParseIntSv(v, privLineCount) || privLineCount < 0 || privLineCount > 4096) return false;
            for (int i = 0; i < privLineCount; ++i) {
                std::string_view skipLn;
                if (!ReaderText::NextLineSv(sv, pos, skipLn)) return false;
            }
        }
    }

    if (pubB64.empty() || encryption.empty()) return false;

    // Decode SSH wire public-key blob: [algLen:u32be][alg][key-specific mpints/strings...]
    std::vector<uint8_t> pubBlob;
    if (!Base64::Decode(pubB64, pubBlob, Base64::Mode::Strict, 65536u) || pubBlob.size() < 8u) return false;
    const uint32_t wireAlgLen = ByteIO::RdU32BE(pubBlob.data());
    if (wireAlgLen == 0u || wireAlgLen > pubBlob.size() - 4u) return false;
    std::string wireAlg(reinterpret_cast<const char*>(pubBlob.data() + 4u), wireAlgLen);

    std::wstring keyParamDesc = L"Public blob " + std::to_wstring(pubBlob.size()) + L" bytes";
    size_t wp = 4u + wireAlgLen;
    if (wireAlg == "ssh-rsa" && pubBlob.size() - wp >= 8u) {
        const uint32_t eLen = ByteIO::RdU32BE(pubBlob.data() + wp);
        wp += 4u;
        if (eLen <= pubBlob.size() - wp && pubBlob.size() - wp - eLen >= 4u) {
            wp += eLen;
            const uint32_t nLen = ByteIO::RdU32BE(pubBlob.data() + wp);
            wp += 4u;
            if (nLen > 0u && nLen <= pubBlob.size() - wp) {
                size_t sigBytes = nLen;
                if (pubBlob[wp] == 0u && sigBytes > 1u) --sigBytes;
                keyParamDesc = L"RSA-" + std::to_wstring(sigBytes * 8u) + L" modulus";
            }
        }
    } else if (wireAlg == "ssh-ed25519") {
        keyParamDesc = L"Ed25519 (256-bit Curve25519)";
    } else if (wireAlg.rfind("ecdsa-sha2-", 0) == 0) {
        keyParamDesc = L"ECDSA (" + PathUtils::Utf8ToWide(wireAlg.substr(11)) + L")";
    }

    SpreadsheetSheet sh;
    sh.name = L"PPK_Key_Audit";
    sh.rows.push_back({ L"Field", L"Value" });
    sh.rows.push_back({ L"PPK Format Version", L"v" + std::to_wstring(ppkVer) });
    sh.rows.push_back({ L"SSH Key Algorithm", PathUtils::Utf8ToWide(keyAlg) });
    sh.rows.push_back({ L"Wire Public Key Info", keyParamDesc });
    sh.rows.push_back({ L"Private Key Encryption", PathUtils::Utf8ToWide(encryption) });
    if (!kdfName.empty()) {
        sh.rows.push_back({ L"Key Derivation (KDF)",
            PathUtils::Utf8ToWide(kdfName + " (mem=" + argonMem + " KiB, passes=" + argonPasses + ", p=" + argonPara + ")") });
    }
    if (!argonSalt.empty()) sh.rows.push_back({ L"KDF Salt (Hex)", PathUtils::Utf8ToWide(argonSalt) });
    sh.rows.push_back({ L"Comment", PathUtils::Utf8ToWide(comment) });
    sh.rows.push_back({ L"Private Key Lines", std::to_wstring(privLineCount) + L" (redacted)" });
    if (!macHex.empty()) sh.rows.push_back({ L"Integrity MAC (" + std::wstring(ppkVer == 3 ? L"HMAC-SHA-256" : L"HMAC-SHA-1") + L")", PathUtils::Utf8ToWide(macHex) });

    FinalizeSheetCols(sh);
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = L"PuTTY Private Key (.ppk v" + std::to_wstring(ppkVer) + L" — " + PathUtils::Utf8ToWide(keyAlg) + L")";
    out.sheets.push_back(std::move(sh));
    out.valid = true;
    return true;
}

} // namespace Formats
