#pragma once
// X509Asn1Common.h — The ASN.1 DER walk, known OIDs and the fields of X.509 certificates
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailX509 {

inline bool DecodeBase64Clean(std::string_view b64, std::vector<uint8_t>& outBytes) {
    ::Explorer2::Base64::Decode(b64, outBytes);
    return !outBytes.empty();
}

inline std::wstring MapKnownOid(const std::string& oid) {
    if (oid == "2.5.4.3")  return L"commonName (CN)";
    if (oid == "2.5.4.6")  return L"countryName (C)";
    if (oid == "2.5.4.7")  return L"localityName (L)";
    if (oid == "2.5.4.8")  return L"stateOrProvinceName (ST)";
    if (oid == "2.5.4.10") return L"organizationName (O)";
    if (oid == "2.5.4.11") return L"organizationalUnitName (OU)";
    if (oid == "1.2.840.113549.1.9.1")  return L"emailAddress";
    if (oid == "1.2.840.113549.1.1.1")  return L"rsaEncryption";
    if (oid == "1.2.840.113549.1.1.5")  return L"sha1WithRSAEncryption";
    if (oid == "1.2.840.113549.1.1.11") return L"sha256WithRSAEncryption";
    if (oid == "1.2.840.113549.1.1.12") return L"sha384WithRSAEncryption";
    if (oid == "1.2.840.113549.1.1.13") return L"sha512WithRSAEncryption";
    if (oid == "1.2.840.10045.2.1")     return L"ecPublicKey";
    if (oid == "1.2.840.10045.3.1.7")   return L"prime256v1 (secp256r1)";
    if (oid == "1.3.132.0.34")          return L"secp384r1";
    if (oid == "1.2.840.10045.4.3.2")   return L"ecdsa-with-SHA256";
    if (oid == "1.2.840.10045.4.3.3")   return L"ecdsa-with-SHA384";
    if (oid == "1.3.101.112")           return L"Ed25519";
    if (oid == "1.2.840.113549.1.7.1")  return L"pkcs7-data";
    if (oid == "1.2.840.113549.1.7.2")  return L"pkcs7-signedData";
    if (oid == "1.2.840.113549.1.7.6")  return L"pkcs7-encryptedData";
    if (oid == "1.2.840.113549.1.12.10.1.1") return L"keyBag";
    if (oid == "1.2.840.113549.1.12.10.1.2") return L"pkcs8ShroudedKeyBag";
    if (oid == "1.2.840.113549.1.12.10.1.3") return L"certBag";
    if (oid == "1.2.840.113549.1.12.10.1.4") return L"crlBag";
    if (oid == "1.2.840.113549.1.12.10.1.5") return L"secretBag";
    if (oid == "1.2.840.113549.1.12.10.1.6") return L"safeContentsBag";
    if (oid == "1.2.840.113549.1.12.1.1") return L"pbeWithSHAAnd128BitRC4";
    if (oid == "1.2.840.113549.1.12.1.3") return L"pbeWithSHAAnd3-KeyTripleDES-CBC";
    if (oid == "1.2.840.113549.1.12.1.6") return L"pbeWithSHAAnd40BitRC2-CBC";
    if (oid == "1.2.840.113549.1.5.12")  return L"PBKDF2";
    if (oid == "1.2.840.113549.1.5.13")  return L"PBES2";
    if (oid == "1.2.840.113549.2.7")     return L"hmacWithSHA1";
    if (oid == "1.2.840.113549.2.9")     return L"hmacWithSHA256";
    if (oid == "1.2.840.113549.2.10")    return L"hmacWithSHA384";
    if (oid == "1.2.840.113549.2.11")    return L"hmacWithSHA512";
    if (oid == "1.3.14.3.2.26")          return L"SHA-1";
    if (oid == "2.16.840.1.101.3.4.2.1") return L"SHA-256";
    if (oid == "2.16.840.1.101.3.4.2.2") return L"SHA-384";
    if (oid == "2.16.840.1.101.3.4.2.3") return L"SHA-512";
    if (oid == "2.16.840.1.101.3.4.1.2") return L"AES-128-CBC";
    if (oid == "2.16.840.1.101.3.4.1.42") return L"AES-256-CBC";
    if (oid == "1.2.840.113549.1.9.14")  return L"extensionRequest";
    if (oid == "1.2.840.113549.1.9.20")  return L"friendlyName";
    if (oid == "1.2.840.113549.1.9.21")  return L"localKeyId";
    if (oid == "1.2.840.113549.1.9.22.1") return L"x509Certificate";
    if (oid == "1.3.132.0.35")           return L"secp521r1";
    if (oid == "1.3.132.0.10")           return L"secp256k1";
    if (oid == "1.3.101.110")            return L"X25519";
    if (oid == "1.3.101.113")            return L"Ed448";
    if (oid == "2.5.29.17") return L"subjectAltName";
    if (oid == "2.5.29.19") return L"basicConstraints";
    if (oid == "2.5.29.15") return L"keyUsage";
    if (oid == "2.5.29.37") return L"extKeyUsage";
    return PathUtils::Utf8ToWide(oid);
}

inline std::string DecodeDerOid(const uint8_t* p, size_t len) {
    if (len == 0) return {};
    std::string out = std::to_string(p[0] / 40) + "." + std::to_string(p[0] % 40);
    uint64_t arc = 0;
    for (size_t i = 1; i < len; ++i) {
        arc = (arc << 7) | (p[i] & 0x7Fu);
        if ((p[i] & 0x80u) == 0) {
            out += "." + std::to_string(arc);
            arc = 0;
        }
    }
    return out;
}

inline bool ReadDerTlv(const uint8_t* p, size_t maxLen, uint8_t& tag, size_t& hdrLen, size_t& valLen) {
    if (maxLen < 2) return false;
    tag = p[0];
    if ((p[1] & 0x80u) == 0) {
        valLen = p[1];
        hdrLen = 2;
    } else {
        const size_t nBytes = p[1] & 0x7Fu;
        if (nBytes == 0 || nBytes > 4 || 2 + nBytes > maxLen) return false;
        valLen = 0;
        for (size_t i = 0; i < nBytes; ++i) valLen = (valLen << 8) | p[2 + i];
        hdrLen = 2 + nBytes;
    }
    return hdrLen + valLen <= maxLen;
}

inline void WalkAsn1Der(const uint8_t* p, size_t len, int depth, std::wstring& lastOidLabel, std::vector<std::vector<std::wstring>>& rows) {
    if (depth > 16 || rows.size() > 500) return;
    size_t pos = 0;
    while (pos < len && rows.size() <= 500) {
        uint8_t tag = 0;
        size_t hdrLen = 0, valLen = 0;
        if (!ReadDerTlv(p + pos, len - pos, tag, hdrLen, valLen)) break;
        const uint8_t* val = p + pos + hdrLen;

        if ((tag & 0x20u) != 0) { // Constructed (SEQUENCE / SET / explicit context tag)
            WalkAsn1Der(val, valLen, depth + 1, lastOidLabel, rows);
        } else if (tag == 0x06) { // OBJECT IDENTIFIER
            std::string oid = DecodeDerOid(val, valLen);
            std::wstring mapped = MapKnownOid(oid);
            lastOidLabel = mapped;
            rows.push_back({ L"ASN.1 OID", mapped + L" (" + PathUtils::Utf8ToWide(oid) + L")" });
        } else if (tag == 0x0C || tag == 0x13 || tag == 0x16 || tag == 0x14 || tag == 0x17 || tag == 0x18 ||
                   tag == 0x81 || tag == 0x82 || tag == 0x86) {
            bool printableOk = true;
            if ((tag & 0x80u) != 0) {
                if (valLen == 0 || valLen > 512) printableOk = false;
                for (size_t k = 0; k < valLen && printableOk; ++k) {
                    if (val[k] < 0x20u || val[k] > 0x7Eu) printableOk = false;
                }
            }
            if (printableOk) {
                std::wstring s = PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(val), valLen));
                std::wstring key = lastOidLabel.empty() ? L"ASN.1 String" : lastOidLabel;
                if ((tag & 0x80u) == 0) lastOidLabel.clear();
                rows.push_back({ key, s });
            }
        } else if (tag == 0x1E && (valLen % 2 == 0)) { // BMPString (UTF-16BE)
            std::wstring s;
            for (size_t i = 0; i + 2 <= valLen; i += 2) {
                wchar_t wc = static_cast<wchar_t>(DetailBinarySysDoc::RdU16BE(val + i));
                if (wc != 0) s.push_back(wc);
            }
            rows.push_back({ lastOidLabel.empty() ? L"ASN.1 BMPString" : lastOidLabel, s });
            lastOidLabel.clear();
        } else if (tag == 0x02 && valLen > 0) { // INTEGER
            if (valLen <= 4) {
                uint32_t iv = 0;
                for (size_t i = 0; i < valLen; ++i) iv = (iv << 8) | val[i];
                rows.push_back({ L"ASN.1 Integer", std::to_wstring(iv) });
            } else {
                rows.push_back({ L"ASN.1 BigInteger (" + std::to_wstring(valLen * 8) + L"-bit)",
                    DetailBinarySysDoc::HexBytes(val, std::min<size_t>(valLen, 24), L':') + (valLen > 24 ? L"..." : L"") });
            }
        } else if (tag == 0x03 && valLen > 1) { // BIT STRING
            rows.push_back({ L"ASN.1 BitString", std::to_wstring((valLen - 1) * 8) + L" bits (" + DetailBinarySysDoc::HexBytes(val + 1, std::min<size_t>(valLen - 1, 16)) + L"...)" });
        } else if (tag == 0x04 && valLen > 0) { // OCTET STRING
            // Check if encapsulated ASN.1 SEQUENCE inside OCTET STRING
            uint8_t innerTag = 0; size_t ih = 0, iv = 0;
            if (val[0] == 0x30 && ReadDerTlv(val, valLen, innerTag, ih, iv) && ih + iv == valLen) {
                WalkAsn1Der(val, valLen, depth + 1, lastOidLabel, rows);
            } else {
                rows.push_back({ L"ASN.1 OctetString (" + std::to_wstring(valLen) + L" B)",
                    DetailBinarySysDoc::HexBytes(val, std::min<size_t>(valLen, 20), L':') + (valLen > 20 ? L"..." : L"") });
            }
        }
        pos += hdrLen + valLen;
    }
}

#ifdef _WIN32   // CryptoAPI: the Linux build of the readers shows certificates as their ASN.1 structure instead
inline void AppendCertContextRows(PCCERT_CONTEXT pCert, const std::wstring& prefix, std::vector<std::vector<std::wstring>>& rows) {
    if (!pCert || !pCert->pCertInfo) return;

    wchar_t subjBuf[512] = {}, issBuf[512] = {};
    CertNameToStrW(X509_ASN_ENCODING, &pCert->pCertInfo->Subject, CERT_X500_NAME_STR, subjBuf, 512);
    CertNameToStrW(X509_ASN_ENCODING, &pCert->pCertInfo->Issuer,  CERT_X500_NAME_STR, issBuf,  512);

    rows.push_back({ prefix + L"X.509 Version", L"v" + std::to_wstring(pCert->pCertInfo->dwVersion + 1) });
    rows.push_back({ prefix + L"Subject DN", subjBuf });
    rows.push_back({ prefix + L"Issuer DN", issBuf });

    // SerialNumber is stored little-endian in CERT_INFO
    std::vector<uint8_t> serRev(pCert->pCertInfo->SerialNumber.cbData);
    for (size_t i = 0; i < serRev.size(); ++i) {
        serRev[i] = pCert->pCertInfo->SerialNumber.pbData[serRev.size() - 1 - i];
    }
    rows.push_back({ prefix + L"Serial Number", DetailBinarySysDoc::HexBytes(serRev.data(), serRev.size(), L':') });

    if (pCert->pCertInfo->SignatureAlgorithm.pszObjId) {
        std::string sigOid = pCert->pCertInfo->SignatureAlgorithm.pszObjId;
        rows.push_back({ prefix + L"Signature Algorithm", MapKnownOid(sigOid) + L" (" + PathUtils::Utf8ToWide(sigOid) + L")" });
    }
    if (pCert->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId) {
        std::string pkOid = pCert->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId;
        const DWORD keyBits = CertGetPublicKeyLength(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, &pCert->pCertInfo->SubjectPublicKeyInfo);
        rows.push_back({ prefix + L"Public Key", MapKnownOid(pkOid) + L" (" + std::to_wstring(keyBits) + L"-bit)" });
    }

    uint64_t ftBefore = (static_cast<uint64_t>(pCert->pCertInfo->NotBefore.dwHighDateTime) << 32) | pCert->pCertInfo->NotBefore.dwLowDateTime;
    uint64_t ftAfter  = (static_cast<uint64_t>(pCert->pCertInfo->NotAfter.dwHighDateTime)  << 32) | pCert->pCertInfo->NotAfter.dwLowDateTime;
    rows.push_back({ prefix + L"Valid Not Before", DetailBinarySysDoc::FormatFileTimeUtc(ftBefore) });
    rows.push_back({ prefix + L"Valid Not After",  DetailBinarySysDoc::FormatFileTimeUtc(ftAfter) });

    // Subject Alternative Names (SAN)
    PCERT_EXTENSION pSanExt = CertFindExtension(szOID_SUBJECT_ALT_NAME2, pCert->pCertInfo->cExtension, pCert->pCertInfo->rgExtension);
    if (pSanExt) {
        CERT_ALT_NAME_INFO* pAltInfo = nullptr;
        DWORD cbAltInfo = 0;
        if (CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2,
                pSanExt->Value.pbData, pSanExt->Value.cbData, CRYPT_DECODE_ALLOC_FLAG, nullptr, &pAltInfo, &cbAltInfo) && pAltInfo)
        {
            std::wstring sanStr;
            for (DWORD i = 0; i < pAltInfo->cAltEntry; ++i) {
                const auto& e = pAltInfo->rgAltEntry[i];
                std::wstring item;
                if (e.dwAltNameChoice == CERT_ALT_NAME_DNS_NAME && e.pwszDNSName) item = std::wstring(L"DNS:") + e.pwszDNSName;
                else if (e.dwAltNameChoice == CERT_ALT_NAME_RFC822_NAME && e.pwszRfc822Name) item = std::wstring(L"Email:") + e.pwszRfc822Name;
                else if (e.dwAltNameChoice == CERT_ALT_NAME_URL && e.pwszURL) item = std::wstring(L"URI:") + e.pwszURL;
                else if (e.dwAltNameChoice == CERT_ALT_NAME_IP_ADDRESS && e.IPAddress.cbData == 4) {
                    wchar_t ipb[32] = {};
                    swprintf_s(ipb, L"IP:%u.%u.%u.%u", e.IPAddress.pbData[0], e.IPAddress.pbData[1], e.IPAddress.pbData[2], e.IPAddress.pbData[3]);
                    item = ipb;
                }
                if (!item.empty()) {
                    if (!sanStr.empty()) sanStr += L", ";
                    sanStr += item;
                }
            }
            if (!sanStr.empty()) rows.push_back({ prefix + L"Subject Alt Names (SAN)", sanStr });
            LocalFree(pAltInfo);
        }
    }

    uint8_t sha256[32] = {};
    DWORD cbSha256 = sizeof(sha256);
    if (CertGetCertificateContextProperty(pCert, CERT_SHA256_HASH_PROP_ID, sha256, &cbSha256) && cbSha256 == 32) {
        rows.push_back({ prefix + L"SHA-256 Thumbprint", DetailBinarySysDoc::HexBytes(sha256, 32, L':') });
    } else {
        uint8_t sha1[20] = {};
        DWORD cbSha1 = sizeof(sha1);
        if (CertGetCertificateContextProperty(pCert, CERT_SHA1_HASH_PROP_ID, sha1, &cbSha1) && cbSha1 == 20) {
            rows.push_back({ prefix + L"SHA-1 Thumbprint", DetailBinarySysDoc::HexBytes(sha1, 20, L':') });
        }
    }
}
#endif // _WIN32


struct DerBlock { std::wstring label; std::vector<uint8_t> der; };

inline bool ExtractPemOrDerBlocks(const std::vector<uint8_t>& raw, std::vector<DerBlock>& blocks, bool& isPem) {
    blocks.clear();
    isPem = false;
    if (raw.size() < 4) return false;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
    size_t searchPos = 0;
    while (blocks.size() < 32) {
        const size_t bPos = sv.find("-----BEGIN ", searchPos);
        if (bPos == std::string_view::npos) break;
        const size_t bEnd = sv.find("-----", bPos + 11);
        if (bEnd == std::string_view::npos || bEnd - (bPos + 11) > 64) break;
        const std::string_view labelSv = sv.substr(bPos + 11, bEnd - (bPos + 11));
        const std::string endMarker = "-----END " + std::string(labelSv) + "-----";
        const size_t ePos = sv.find(endMarker, bEnd + 5);
        if (ePos == std::string_view::npos) break;

        std::string_view payloadSv = sv.substr(bEnd + 5, ePos - (bEnd + 5));
        // Strip optional RFC 1421 Proc-Type / DEK-Info armor headers before blank line
        if (payloadSv.find(':') != std::string_view::npos) {
            size_t blank = payloadSv.find("\r\n\r\n");
            if (blank != std::string_view::npos) payloadSv = payloadSv.substr(blank + 4);
            else {
                blank = payloadSv.find("\n\n");
                if (blank != std::string_view::npos) payloadSv = payloadSv.substr(blank + 2);
            }
        }

        std::vector<uint8_t> decoded;
#ifdef _WIN32
        DWORD cbDecoded = 0;
        if (CryptStringToBinaryA(payloadSv.data(), static_cast<DWORD>(payloadSv.size()), CRYPT_STRING_BASE64, nullptr, &cbDecoded, nullptr, nullptr) && cbDecoded > 0) {
            decoded.resize(cbDecoded);
            if (!CryptStringToBinaryA(payloadSv.data(), static_cast<DWORD>(payloadSv.size()), CRYPT_STRING_BASE64, decoded.data(), &cbDecoded, nullptr, nullptr)) {
                decoded.clear();
            } else {
                decoded.resize(cbDecoded);
            }
        }
#endif
        if (decoded.empty()) {
            DetailX509::DecodeBase64Clean(payloadSv, decoded);
        }
        if (!decoded.empty()) {
            isPem = true;
            blocks.push_back({ PathUtils::Utf8ToWide(labelSv), std::move(decoded) });
        }
        searchPos = ePos + endMarker.size();
    }

    if (!isPem) {
        uint8_t outerTag = 0;
        size_t hdrLen = 0, valLen = 0;
        if (raw[0] != 0x30 || !DetailX509::ReadDerTlv(raw.data(), raw.size(), outerTag, hdrLen, valLen) || valLen == 0) {
            return false;
        }
        blocks.push_back({ L"DER ASN.1 Binary", raw });
    }
    return !blocks.empty();
}

inline std::vector<std::vector<std::wstring>> InitPkiHeaderRows(bool isPem, size_t blockCount, const std::wstring& extLower) {
    return {
        { L"Certificate / PKI Field", L"Decoded Value" },
        { L"Container Encoding", isPem ? (L"PEM Base64 Armored (" + std::to_wstring(blockCount) + L" block(s))") : L"ASN.1 DER Binary" },
        { L"File Extension", extLower }
    };
}

inline bool FinalizePkiDoc(const std::wstring& title, std::vector<std::vector<std::wstring>>&& rows, ParsedOfficeDocument& out) {
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = title;
    SpreadsheetSheet sh;
    sh.name = L"X509_PKI_Info";
    sh.maxCols = 2;
    sh.rows = std::move(rows);
    out.sheets.push_back(std::move(sh));
    out.valid = true;
    return true;
}

inline std::wstring DecodeDerAnyString(uint8_t tag, const uint8_t* val, size_t valLen) {
    if (tag == 0x1E && (valLen % 2u) == 0u) { // BMPString (UTF-16BE)
        std::wstring s;
        s.reserve(valLen / 2u);
        for (size_t i = 0; i + 2 <= valLen; i += 2) {
            uint16_t cu = DetailBinarySysDoc::RdU16BE(val + i);
            if (cu != 0) s.push_back(static_cast<wchar_t>(cu));
        }
        return s;
    }
    if (tag == 0x1C && (valLen % 4u) == 0u) { // UniversalString (UTF-32BE)
        std::wstring s;
        for (size_t i = 0; i + 4 <= valLen; i += 4) {
            uint32_t cp = DetailBinarySysDoc::RdU32BE(val + i);
            if (cp == 0) continue;
            if (cp <= 0xFFFFu) {
                s.push_back(static_cast<wchar_t>(cp));
            } else if (cp <= 0x10FFFFu) {
                if constexpr (sizeof(wchar_t) == 2) {
                    uint32_t u = cp - 0x10000u;
                    s.push_back(static_cast<wchar_t>(0xD800u | (u >> 10)));
                    s.push_back(static_cast<wchar_t>(0xDC00u | (u & 0x3FFu)));
                } else {
                    s.push_back(static_cast<wchar_t>(cp));
                }
            }
        }
        return s;
    }
    return PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(val), valLen));
}

inline std::wstring ParseDerTimeUtc(uint8_t tag, const uint8_t* val, size_t valLen) {
    std::string_view sv(reinterpret_cast<const char*>(val), valLen);
    auto digits = [&](size_t off, size_t n) -> bool {
        if (off + n > sv.size()) return false;
        for (size_t i = 0; i < n; ++i) {
            if (sv[off + i] < '0' || sv[off + i] > '9') return false;
        }
        return true;
    };
    if (tag == 0x17 && digits(0, 10)) { // UTCTime YYMMDDHHMM[SS]Z
        int yy = (sv[0] - '0') * 10 + (sv[1] - '0');
        int year = (yy >= 50) ? (1900 + yy) : (2000 + yy);
        std::string sec = digits(10, 2) ? std::string(sv.substr(10, 2)) : "00";
        wchar_t buf[64] = {};
        swprintf_s(buf, L"%04d-%c%c-%c%c %c%c:%c%c:%c%c UTC",
            year, sv[2], sv[3], sv[4], sv[5], sv[6], sv[7], sv[8], sv[9], sec[0], sec[1]);
        return buf;
    }
    if (tag == 0x18 && digits(0, 12)) { // GeneralizedTime YYYYMMDDHHMM[SS]Z
        std::string sec = digits(12, 2) ? std::string(sv.substr(12, 2)) : "00";
        wchar_t buf[64] = {};
        swprintf_s(buf, L"%c%c%c%c-%c%c-%c%c %c%c:%c%c:%c%c UTC",
            sv[0], sv[1], sv[2], sv[3], sv[4], sv[5], sv[6], sv[7],
            sv[8], sv[9], sv[10], sv[11], sec[0], sec[1]);
        return buf;
    }
    return PathUtils::Utf8ToWide(sv);
}

inline std::wstring ParseDerDistinguishedName(const uint8_t* p, size_t len) {
    std::wstring dn;
    size_t pos = 0;
    while (pos < len) {
        uint8_t setTag = 0; size_t sh = 0, sv = 0;
        if (!ReadDerTlv(p + pos, len - pos, setTag, sh, sv)) break;
        const uint8_t* setVal = p + pos + sh;
        pos += sh + sv;
        if (setTag != 0x31) continue;
        size_t sp = 0;
        while (sp < sv) {
            uint8_t seqTag = 0; size_t qh = 0, qv = 0;
            if (!ReadDerTlv(setVal + sp, sv - sp, seqTag, qh, qv)) break;
            const uint8_t* seqVal = setVal + sp + qh;
            sp += qh + qv;
            if (seqTag != 0x30) continue;
            uint8_t oidTag = 0; size_t oh = 0, ov = 0;
            if (!ReadDerTlv(seqVal, qv, oidTag, oh, ov) || oidTag != 0x06 || oh + ov >= qv) continue;
            std::string oid = DecodeDerOid(seqVal + oh, ov);
            uint8_t valTag = 0; size_t vh = 0, vv = 0;
            if (!ReadDerTlv(seqVal + oh + ov, qv - (oh + ov), valTag, vh, vv)) continue;
            std::wstring attrVal = DecodeDerAnyString(valTag, seqVal + oh + ov + vh, vv);
            std::wstring shortKey;
            if (oid == "2.5.4.3") shortKey = L"CN";
            else if (oid == "2.5.4.6") shortKey = L"C";
            else if (oid == "2.5.4.7") shortKey = L"L";
            else if (oid == "2.5.4.8") shortKey = L"ST";
            else if (oid == "2.5.4.10") shortKey = L"O";
            else if (oid == "2.5.4.11") shortKey = L"OU";
            else if (oid == "2.5.4.5") shortKey = L"serialNumber";
            else if (oid == "1.2.840.113549.1.9.1") shortKey = L"emailAddress";
            else if (oid == "0.9.2342.19200300.100.1.25") shortKey = L"DC";
            else shortKey = PathUtils::Utf8ToWide(oid);
            if (!dn.empty()) dn += L", ";
            dn += shortKey + L"=" + attrVal;
        }
    }
    return dn;
}

inline bool ParseDerAlgorithmIdentifier(const uint8_t* p, size_t len, std::string& outOid, std::string& outParamOid, const uint8_t*& outParamsRaw, size_t& outParamsRawLen) {
    outOid.clear();
    outParamOid.clear();
    outParamsRaw = nullptr;
    outParamsRawLen = 0;
    uint8_t oidTag = 0; size_t oh = 0, ov = 0;
    if (!ReadDerTlv(p, len, oidTag, oh, ov) || oidTag != 0x06) return false;
    outOid = DecodeDerOid(p + oh, ov);
    if (oh + ov < len) {
        outParamsRaw = p + oh + ov;
        outParamsRawLen = len - (oh + ov);
        uint8_t pTag = 0; size_t ph = 0, pv = 0;
        if (ReadDerTlv(outParamsRaw, outParamsRawLen, pTag, ph, pv) && pTag == 0x06) {
            outParamOid = DecodeDerOid(outParamsRaw + ph, pv);
        }
    }
    return true;
}

inline bool ParseDerSubjectPublicKeyInfo(const uint8_t* spkiVal, size_t spkiLen, std::wstring& outAlgSummary, uint32_t& outKeyBits) {
    outAlgSummary.clear();
    outKeyBits = 0;
    uint8_t algTag = 0; size_t ah = 0, av = 0;
    if (!ReadDerTlv(spkiVal, spkiLen, algTag, ah, av) || algTag != 0x30 || ah + av >= spkiLen) return false;
    std::string algOid, paramOid;
    const uint8_t* pRaw = nullptr; size_t pRawLen = 0;
    if (!ParseDerAlgorithmIdentifier(spkiVal + ah, av, algOid, paramOid, pRaw, pRawLen)) return false;

    uint8_t bsTag = 0; size_t bh = 0, bv = 0;
    if (!ReadDerTlv(spkiVal + ah + av, spkiLen - (ah + av), bsTag, bh, bv) || bsTag != 0x03 || bv < 1) return false;
    const uint8_t unusedBits = spkiVal[ah + av + bh];
    const uint8_t* keyBytes = spkiVal + ah + av + bh + 1;
    const size_t keyLen = bv - 1;

    if (algOid == "1.2.840.113549.1.1.1") { // RSA: RSAPublicKey ::= SEQUENCE { modulus INTEGER, publicExponent INTEGER }
        uint8_t rTag = 0; size_t rh = 0, rv = 0;
        if (ReadDerTlv(keyBytes, keyLen, rTag, rh, rv) && rTag == 0x30) {
            uint8_t mTag = 0; size_t mh = 0, mv = 0;
            if (ReadDerTlv(keyBytes + rh, rv, mTag, mh, mv) && mTag == 0x02 && mv > 0) {
                const uint8_t* modPtr = keyBytes + rh + mh;
                size_t modLen = mv;
                while (modLen > 1 && modPtr[0] == 0x00u) { ++modPtr; --modLen; }
                uint32_t topByte = modPtr[0];
                uint32_t leadBits = 0;
                while (topByte > 0) { ++leadBits; topByte >>= 1; }
                outKeyBits = static_cast<uint32_t>((modLen - 1) * 8u + leadBits);
            }
        }
        if (outKeyBits == 0) outKeyBits = static_cast<uint32_t>(keyLen * 8u);
        outAlgSummary = L"RSA (" + std::to_wstring(outKeyBits) + L"-bit)";
    } else if (algOid == "1.2.840.10045.2.1") { // ECDSA / ECDH
        if (paramOid == "1.2.840.10045.3.1.7" || paramOid == "1.3.132.0.10") outKeyBits = 256;
        else if (paramOid == "1.3.132.0.34") outKeyBits = 384;
        else if (paramOid == "1.3.132.0.35") outKeyBits = 521;
        else if (keyLen >= 1 && keyBytes[0] == 0x04u) outKeyBits = static_cast<uint32_t>(((keyLen - 1) / 2u) * 8u);
        std::wstring curve = paramOid.empty() ? L"EC" : MapKnownOid(paramOid);
        outAlgSummary = L"ECDSA / " + curve + (outKeyBits ? (L" (" + std::to_wstring(outKeyBits) + L"-bit)") : L"");
    } else if (algOid == "1.3.101.112" || algOid == "1.3.101.110") {
        outKeyBits = 256;
        outAlgSummary = MapKnownOid(algOid) + L" (256-bit)";
    } else if (algOid == "1.3.101.113") {
        outKeyBits = 448;
        outAlgSummary = L"Ed448 (448-bit)";
    } else {
        outKeyBits = static_cast<uint32_t>(keyLen * 8u - std::min<uint32_t>(unusedBits, 7u));
        outAlgSummary = MapKnownOid(algOid) + L" (" + std::to_wstring(outKeyBits) + L"-bit)";
    }
    return true;
}

inline void ParseDerX509Extensions(const uint8_t* extSeqVal, size_t extSeqLen, std::wstring& outSan, std::wstring& outKeyUsage, std::wstring& outBasicConstraints) {
    size_t pos = 0;
    while (pos < extSeqLen) {
        uint8_t eTag = 0; size_t eh = 0, ev = 0;
        if (!ReadDerTlv(extSeqVal + pos, extSeqLen - pos, eTag, eh, ev)) break;
        const uint8_t* eVal = extSeqVal + pos + eh;
        pos += eh + ev;
        if (eTag != 0x30) continue;
        size_t ep = 0;
        uint8_t oidTag = 0; size_t oh = 0, ov = 0;
        if (!ReadDerTlv(eVal, ev, oidTag, oh, ov) || oidTag != 0x06) continue;
        std::string oid = DecodeDerOid(eVal + oh, ov);
        ep = oh + ov;
        if (ep < ev && eVal[ep] == 0x01u) { // optional BOOLEAN critical
            uint8_t bTag = 0; size_t bh = 0, bv = 0;
            if (!ReadDerTlv(eVal + ep, ev - ep, bTag, bh, bv)) continue;
            ep += bh + bv;
        }
        uint8_t octTag = 0; size_t xh = 0, xv = 0;
        if (ep >= ev || !ReadDerTlv(eVal + ep, ev - ep, octTag, xh, xv) || octTag != 0x04) continue;
        const uint8_t* xVal = eVal + ep + xh;

        if (oid == "2.5.29.17") { // subjectAltName: GeneralNames ::= SEQUENCE OF GeneralName
            uint8_t gnTag = 0; size_t gh = 0, gv = 0;
            if (ReadDerTlv(xVal, xv, gnTag, gh, gv) && gnTag == 0x30) {
                size_t gp = 0;
                while (gp < gv) {
                    uint8_t nTag = 0; size_t nh = 0, nv = 0;
                    if (!ReadDerTlv(xVal + gh + gp, gv - gp, nTag, nh, nv)) break;
                    const uint8_t* nVal = xVal + gh + gp + nh;
                    gp += nh + nv;
                    std::wstring item;
                    if (nTag == 0x82u) item = L"DNS:" + PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(nVal), nv));
                    else if (nTag == 0x81u) item = L"Email:" + PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(nVal), nv));
                    else if (nTag == 0x86u) item = L"URI:" + PathUtils::Utf8ToWide(std::string_view(reinterpret_cast<const char*>(nVal), nv));
                    else if (nTag == 0x87u && nv == 4) {
                        wchar_t ipb[32] = {};
                        swprintf_s(ipb, L"IP:%u.%u.%u.%u", nVal[0], nVal[1], nVal[2], nVal[3]);
                        item = ipb;
                    } else if (nTag == 0x87u && nv == 16) {
                        item = L"IP6:" + DetailBinarySysDoc::HexBytes(nVal, 16, L':');
                    }
                    if (!item.empty()) {
                        if (!outSan.empty()) outSan += L", ";
                        outSan += item;
                    }
                }
            }
        } else if (oid == "2.5.29.15") { // keyUsage BIT STRING
            uint8_t kuTag = 0; size_t kh = 0, kv = 0;
            if (ReadDerTlv(xVal, xv, kuTag, kh, kv) && kuTag == 0x03 && kv >= 2) {
                uint16_t bits = static_cast<uint16_t>(xVal[kh + 1]) << 8;
                if (kv >= 3) bits |= xVal[kh + 2];
                static const wchar_t* const kNames[9] = {
                    L"DigitalSignature", L"NonRepudiation", L"KeyEncipherment", L"DataEncipherment",
                    L"KeyAgreement", L"KeyCertSign", L"CRLSign", L"EncipherOnly", L"DecipherOnly"
                };
                for (int b = 0; b < 9; ++b) {
                    if ((bits & (0x8000u >> b)) != 0) {
                        if (!outKeyUsage.empty()) outKeyUsage += L", ";
                        outKeyUsage += kNames[b];
                    }
                }
            }
        } else if (oid == "2.5.29.19") { // basicConstraints SEQUENCE { cA BOOLEAN OPTIONAL, pathLenConstraint INTEGER OPTIONAL }
            uint8_t bcTag = 0; size_t bh = 0, bv = 0;
            if (ReadDerTlv(xVal, xv, bcTag, bh, bv) && bcTag == 0x30) {
                bool isCa = false;
                if (bv >= 3 && xVal[bh] == 0x01u && xVal[bh + 1] == 0x01u && xVal[bh + 2] != 0) isCa = true;
                outBasicConstraints = isCa ? L"CA:TRUE" : L"CA:FALSE";
            }
        }
    }
}

struct ParsedX509CertSummary {
    uint32_t version = 1;
    std::wstring serialHex;
    std::wstring sigAlg;
    std::wstring issuerDn;
    std::wstring subjectDn;
    std::wstring notBefore;
    std::wstring notAfter;
    std::wstring pubKeySummary;
    std::wstring san;
    std::wstring keyUsage;
    std::wstring basicConstraints;
};

inline bool ParseDerX509CertificateSummary(const uint8_t* der, size_t len, ParsedX509CertSummary& out) {
    out = {};
    uint8_t outerTag = 0; size_t oh = 0, ov = 0;
    if (!ReadDerTlv(der, len, outerTag, oh, ov) || outerTag != 0x30) return false;
    const uint8_t* certVal = der + oh;
    uint8_t tbsTag = 0; size_t th = 0, tv = 0;
    if (!ReadDerTlv(certVal, ov, tbsTag, th, tv) || tbsTag != 0x30) return false;
    const uint8_t* tbs = certVal + th;
    size_t tp = 0;

    // 1. Optional [0] EXPLICIT Version
    if (tp < tv && tbs[tp] == 0xA0u) {
        uint8_t vTag = 0; size_t vh = 0, vv = 0;
        if (!ReadDerTlv(tbs + tp, tv - tp, vTag, vh, vv)) return false;
        uint8_t iTag = 0; size_t ih = 0, iv = 0;
        if (ReadDerTlv(tbs + tp + vh, vv, iTag, ih, iv) && iTag == 0x02 && iv == 1) {
            out.version = static_cast<uint32_t>(tbs[tp + vh + ih]) + 1u;
        }
        tp += vh + vv;
    }
    // 2. serialNumber INTEGER
    uint8_t sTag = 0; size_t sh = 0, sv = 0;
    if (tp >= tv || !ReadDerTlv(tbs + tp, tv - tp, sTag, sh, sv) || sTag != 0x02 || sv == 0) return false;
    out.serialHex = DetailBinarySysDoc::HexBytes(tbs + tp + sh, sv, L':');
    tp += sh + sv;

    // 3. signature AlgorithmIdentifier
    uint8_t sigTag = 0; size_t sigh = 0, sigv = 0;
    if (tp >= tv || !ReadDerTlv(tbs + tp, tv - tp, sigTag, sigh, sigv) || sigTag != 0x30) return false;
    {
        std::string oid, pOid; const uint8_t* pr = nullptr; size_t prl = 0;
        if (ParseDerAlgorithmIdentifier(tbs + tp + sigh, sigv, oid, pOid, pr, prl)) {
            out.sigAlg = MapKnownOid(oid);
        }
    }
    tp += sigh + sigv;

    // 4. issuer Name (SEQUENCE)
    uint8_t issTag = 0; size_t issh = 0, issv = 0;
    if (tp >= tv || !ReadDerTlv(tbs + tp, tv - tp, issTag, issh, issv) || issTag != 0x30) return false;
    out.issuerDn = ParseDerDistinguishedName(tbs + tp + issh, issv);
    tp += issh + issv;

    // 5. validity Validity ::= SEQUENCE { notBefore Time, notAfter Time }
    uint8_t valTag = 0; size_t valh = 0, valv = 0;
    if (tp >= tv || !ReadDerTlv(tbs + tp, tv - tp, valTag, valh, valv) || valTag != 0x30) return false;
    {
        const uint8_t* vPtr = tbs + tp + valh;
        uint8_t t1Tag = 0; size_t t1h = 0, t1v = 0;
        if (ReadDerTlv(vPtr, valv, t1Tag, t1h, t1v)) {
            out.notBefore = ParseDerTimeUtc(t1Tag, vPtr + t1h, t1v);
            uint8_t t2Tag = 0; size_t t2h = 0, t2v = 0;
            if (t1h + t1v < valv && ReadDerTlv(vPtr + t1h + t1v, valv - (t1h + t1v), t2Tag, t2h, t2v)) {
                out.notAfter = ParseDerTimeUtc(t2Tag, vPtr + t1h + t1v + t2h, t2v);
            }
        }
    }
    tp += valh + valv;

    // 6. subject Name (SEQUENCE)
    uint8_t subTag = 0; size_t subh = 0, subv = 0;
    if (tp >= tv || !ReadDerTlv(tbs + tp, tv - tp, subTag, subh, subv) || subTag != 0x30) return false;
    out.subjectDn = ParseDerDistinguishedName(tbs + tp + subh, subv);
    tp += subh + subv;

    // 7. subjectPublicKeyInfo SubjectPublicKeyInfo (SEQUENCE)
    uint8_t pkTag = 0; size_t pkh = 0, pkv = 0;
    if (tp >= tv || !ReadDerTlv(tbs + tp, tv - tp, pkTag, pkh, pkv) || pkTag != 0x30) return false;
    uint32_t pkBits = 0;
    ParseDerSubjectPublicKeyInfo(tbs + tp + pkh, pkv, out.pubKeySummary, pkBits);
    tp += pkh + pkv;

    // 8. Optional issuerUniqueID [1], subjectUniqueID [2], extensions [3] EXPLICIT Extensions
    while (tp < tv) {
        uint8_t oTag = 0; size_t xh = 0, xv = 0;
        if (!ReadDerTlv(tbs + tp, tv - tp, oTag, xh, xv)) break;
        if (oTag == 0xA3u) {
            uint8_t esTag = 0; size_t esh = 0, esv = 0;
            if (ReadDerTlv(tbs + tp + xh, xv, esTag, esh, esv) && esTag == 0x30) {
                ParseDerX509Extensions(tbs + tp + xh + esh, esv, out.san, out.keyUsage, out.basicConstraints);
            }
        }
        tp += xh + xv;
    }
    return true;
}

inline void AppendPortableX509Rows(const uint8_t* der, size_t len, const std::wstring& prefix, std::vector<std::vector<std::wstring>>& rows) {
#ifdef _WIN32
    PCCERT_CONTEXT pCert = CertCreateCertificateContext(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, der, static_cast<DWORD>(len));
    if (pCert) {
        AppendCertContextRows(pCert, prefix, rows);
        CertFreeCertificateContext(pCert);
        return;
    }
#endif
    ParsedX509CertSummary s;
    if (ParseDerX509CertificateSummary(der, len, s)) {
        rows.push_back({ prefix + L"X.509 Version", L"v" + std::to_wstring(s.version) });
        if (!s.subjectDn.empty()) rows.push_back({ prefix + L"Subject DN", s.subjectDn });
        if (!s.issuerDn.empty())  rows.push_back({ prefix + L"Issuer DN", s.issuerDn });
        if (!s.serialHex.empty()) rows.push_back({ prefix + L"Serial Number", s.serialHex });
        if (!s.sigAlg.empty())    rows.push_back({ prefix + L"Signature Algorithm", s.sigAlg });
        if (!s.pubKeySummary.empty()) rows.push_back({ prefix + L"Public Key", s.pubKeySummary });
        if (!s.notBefore.empty()) rows.push_back({ prefix + L"Valid Not Before", s.notBefore });
        if (!s.notAfter.empty())  rows.push_back({ prefix + L"Valid Not After", s.notAfter });
        if (!s.san.empty())       rows.push_back({ prefix + L"Subject Alt Names (SAN)", s.san });
        if (!s.keyUsage.empty())  rows.push_back({ prefix + L"Key Usage", s.keyUsage });
    }
}
} // namespace DetailX509

} // namespace Formats
