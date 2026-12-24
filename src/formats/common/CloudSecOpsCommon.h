#pragma once
// CloudSecOpsCommon.h — Cell and JSON path helpers and the software bill of materials tables (CycloneDX, SPDX)
// Part of DocFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailCloudSecOps {

using JVal = ::Explorer2::Json::Value;
using JParser = ::Explorer2::Json::Parser;
constexpr size_t kMaxRows = 5000;

inline std::wstring W(std::string_view s) { return PathUtils::Utf8ToWide(s); }

// A value as cell text: strings as they are, numbers / booleans as written, arrays and objects compacted
inline std::wstring Cell(const JVal* v) {
    if (!v || v->IsNull()) return {};
    if (v->IsString() || v->IsNumber()) return W(v->strVal);
    if (v->IsBool()) return v->boolVal ? L"true" : L"false";
    return W(::Explorer2::Json::Compact(*v, 200));
}

inline const JVal* Path(const JVal* v, std::initializer_list<std::string_view> keys) {
    for (std::string_view k : keys) {
        if (!v) return nullptr;
        v = v->Find(k);
    }
    return v;
}

inline std::string Str(const JVal* v) { return (v && v->IsString()) ? v->strVal : std::string(); }

inline ::Explorer2::Json::Limits StreamLimits() {
    ::Explorer2::Json::Limits limits;
    limits.maxNodes = 4000000; // per streamed element, and for the members kept whole
    return limits;
}

inline void NoteIncomplete(SpreadsheetSheet& summary, bool complete, const wchar_t* what) {
    if (!complete) {
        summary.rows.push_back({ L"Document", std::wstring(L"incomplete (cut short or damaged); the ") + what +
                                              L" before that point are listed" });
    }
}

inline void FinishSheet(SpreadsheetSheet& sh) {
    sh.maxCols = 0;
    for (const auto& r : sh.rows) sh.maxCols = std::max(sh.maxCols, r.size());
}


// ---- Software bills of materials: CycloneDX (JSON / XML) and SPDX (JSON / tag-value) ----
struct SbomRow {
    std::string name, version, type, license, locator, supplier;
};

inline void PushSbomRow(SpreadsheetSheet& sh, const SbomRow& r) {
    if (sh.rows.size() > kMaxRows) return;
    sh.rows.push_back({ W(r.name), W(r.version), W(r.type), W(r.license), W(r.locator), W(r.supplier) });
}

inline SpreadsheetSheet NewSbomSheet() {
    SpreadsheetSheet sh;
    sh.name = L"SBOM_Inventory";
    sh.rows.push_back({ L"Component / Package", L"Version", L"Type", L"License", L"PURL / Source", L"Supplier" });
    return sh;
}

inline void AppendJoined(std::string& dst, const std::string& part, const char* sep) {
    if (part.empty()) return;
    if (!dst.empty()) dst += sep;
    dst += part;
}

// CycloneDX component (JSON); nested components follow it
inline void CycloneDxJsonComponent(const JVal& c, SpreadsheetSheet& sh, size_t& count, int depth) {
    if (!c.IsObject() || depth > 16) return;
    ++count;
    SbomRow r;
    std::string group = c.GetString("group");
    r.name = group.empty() ? c.GetString("name") : group + "/" + c.GetString("name");
    r.version = c.GetString("version");
    r.type = c.GetString("type");
    if (const JVal* lics = c.Find("licenses"); lics && lics->IsArray()) {
        for (const auto& l : lics->arrVal) {
            std::string one = l.GetString("expression");
            if (one.empty()) {
                const JVal* lic = l.Find("license");
                one = lic ? lic->GetString("id", lic->GetString("name")) : std::string();
            }
            AppendJoined(r.license, one, ", ");
        }
    }
    r.locator = c.GetString("purl");
    r.supplier = Str(Path(&c, { "supplier", "name" }));
    if (r.supplier.empty()) r.supplier = c.GetString("publisher", c.GetString("author"));
    PushSbomRow(sh, r);
    if (const JVal* nested = c.Find("components"); nested && nested->IsArray()) {
        for (const auto& n : nested->arrVal) CycloneDxJsonComponent(n, sh, count, depth + 1);
    }
}

// SPDX 2.x package (JSON)
inline void SpdxJsonPackage(const JVal& p, SpreadsheetSheet& sh, size_t& count) {
    if (!p.IsObject()) return;
    ++count;
    SbomRow r;
    r.name = p.GetString("name");
    r.version = p.GetString("versionInfo");
    r.type = p.GetString("primaryPackagePurpose");
    r.license = p.GetString("licenseConcluded");
    if (r.license.empty() || r.license == "NOASSERTION" || r.license == "NONE") {
        std::string declared = p.GetString("licenseDeclared");
        if (!declared.empty() && declared != "NOASSERTION") r.license = declared;
    }
    if (const JVal* refs = p.Find("externalRefs"); refs && refs->IsArray()) {
        for (const auto& ref : refs->arrVal) {
            if (ref.GetString("referenceType") == "purl") {
                r.locator = ref.GetString("referenceLocator");
                break;
            }
        }
    }
    if (r.locator.empty()) {
        std::string dl = p.GetString("downloadLocation");
        if (dl != "NOASSERTION" && dl != "NONE") r.locator = dl;
    }
    r.supplier = p.GetString("supplier");
    PushSbomRow(sh, r);
}

inline bool ParseSbomJson(std::string_view text, ParsedOfficeDocument& out, bool wantCycloneDx) {
    SpreadsheetSheet sh = NewSbomSheet();
    size_t count = 0;
    JParser parser(text, StreamLimits());
    JVal root;
    root.kind = JVal::Kind::Object;
    bool sawComponents = false, sawPackages = false;
    bool complete = parser.StreamObject([&](const std::string& key) {
        if (wantCycloneDx && key == "components" && !sawComponents && parser.Peek() == '[') {
            sawComponents = true;
            return parser.StreamArray([&](JVal&& c) { CycloneDxJsonComponent(c, sh, count, 0); });
        }
        if (!wantCycloneDx && key == "packages" && !sawPackages && parser.Peek() == '[') {
            sawPackages = true;
            return parser.StreamArray([&](JVal&& p) { SpdxJsonPackage(p, sh, count); });
        }
        JVal v;
        if (!parser.ParseValue(v)) return false;
        root.objVal.emplace_back(key, std::move(v));
        return true;
    }) && parser.AtEnd();

    std::string bomFormat = root.GetString("bomFormat"), spdxVersion = root.GetString("spdxVersion");
    bool isCdx = bomFormat == "CycloneDX" || (bomFormat.empty() && spdxVersion.empty() && sawComponents && !complete);
    bool isSpdx = spdxVersion.rfind("SPDX-", 0) == 0 || (spdxVersion.empty() && bomFormat.empty() && sawPackages && !complete);
    if (wantCycloneDx) {
        if (!isCdx || isSpdx) return false;
    } else {
        if (!isSpdx || isCdx) return false;
    }
    if (!complete && count == 0) return false;

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = isCdx ? L"CycloneDX Software Bill of Materials (.cdx)" : L"Linux Foundation SPDX SBOM (.spdx)";
    FinishSheet(sh);
    out.sheets.push_back(std::move(sh));

    SpreadsheetSheet summary;
    summary.name = L"SBOM_Summary";
    summary.rows.push_back({ L"Property", L"Value" });
    if (isCdx) {
        summary.rows.push_back({ L"Specification", L"CycloneDX " + W(root.GetString("specVersion")) });
        summary.rows.push_back({ L"Serial number", W(root.GetString("serialNumber")) });
        if (const JVal* subject = Path(&root, { "metadata", "component" })) {
            summary.rows.push_back({ L"Subject", W(subject->GetString("name")) + L" " + W(subject->GetString("version")) });
        }
        std::string created = Str(Path(&root, { "metadata", "timestamp" }));
        if (!created.empty()) summary.rows.push_back({ L"Created", W(created) });
        // metadata.tools: an array of tools (1.4) or { components: [...] } (1.5+)
        if (const JVal* tools = Path(&root, { "metadata", "tools" })) {
            const JVal* list = tools->IsArray() ? tools : tools->Find("components");
            std::string names;
            if (list && list->IsArray()) {
                for (const auto& t : list->arrVal) AppendJoined(names, t.GetString("name") + (t.GetString("version").empty() ? "" : " " + t.GetString("version")), ", ");
            }
            if (!names.empty()) summary.rows.push_back({ L"Tools", W(names) });
        }
        summary.rows.push_back({ L"Components", std::to_wstring(count) });
        if (const JVal* deps = root.Find("dependencies"); deps && deps->IsArray()) {
            summary.rows.push_back({ L"Dependency entries", std::to_wstring(deps->arrVal.size()) });
        }
    } else {
        summary.rows.push_back({ L"Specification", W(spdxVersion) });
        summary.rows.push_back({ L"Document name", W(root.GetString("name")) });
        summary.rows.push_back({ L"Namespace", W(root.GetString("documentNamespace")) });
        summary.rows.push_back({ L"Data license", W(root.GetString("dataLicense")) });
        if (const JVal* ci = root.Find("creationInfo")) {
            summary.rows.push_back({ L"Created", W(ci->GetString("created")) });
            if (const JVal* creators = ci->Find("creators"); creators && creators->IsArray()) {
                std::string names;
                for (const auto& c : creators->arrVal) AppendJoined(names, Str(&c), ", ");
                summary.rows.push_back({ L"Creators", W(names) });
            }
        }
        summary.rows.push_back({ L"Packages", std::to_wstring(count) });
        if (const JVal* files = root.Find("files"); files && files->IsArray()) summary.rows.push_back({ L"Files", std::to_wstring(files->arrVal.size()) });
        if (const JVal* rel = root.Find("relationships"); rel && rel->IsArray()) summary.rows.push_back({ L"Relationships", std::to_wstring(rel->arrVal.size()) });
    }
    NoteIncomplete(summary, complete, isCdx ? L"components" : L"packages");
    FinishSheet(summary);
    out.sheets.push_back(std::move(summary));
    out.valid = true;
    return true;
}

} // namespace DetailCloudSecOps

} // namespace Formats
