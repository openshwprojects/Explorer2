#pragma once
#include "../common/GpsTrackMap.h"
// Kml.h — OGC KML 2.2 (.kml; also the doc.kml inside .kmz): Placemarks with their Document / Folder path,
// geometry type (Point, LineString, LinearRing, Polygon, MultiGeometry, gx:Track, gx:MultiTrack) and every
// vertex of <coordinates> / <gx:coord>, read element by element. All vertices go to the map.

namespace Formats {

namespace DetailKml {

namespace X = ::Explorer2::XmlTagScan;

struct Coord {
    double lon = 0.0, lat = 0.0, alt = 0.0;
    bool hasAlt = false;
};

// <coordinates>: "lon,lat[,alt]" tuples separated by whitespace (spaces next to commas are tolerated)
inline void ParseCoordinates(std::string_view s, std::vector<Coord>& out, size_t cap) {
    size_t i = 0;
    const size_t n = s.size();
    auto isWs = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (i < n && out.size() < cap) {
        while (i < n && isWs(s[i])) ++i;
        if (i >= n) break;
        double vals[3] = {};
        int count = 0;
        bool bad = false;
        while (i < n && count < 3) {
            size_t st = i;
            while (i < n && s[i] != ',' && !isWs(s[i])) ++i;
            double v = 0.0;
            if (!ParseGeoNumber(s.substr(st, i - st), v)) { bad = true; break; }
            vals[count++] = v;
            size_t j = i;
            while (j < n && isWs(s[j])) ++j;
            if (j < n && s[j] == ',') {
                i = j + 1;
                while (i < n && isWs(s[i])) ++i;
                continue;
            }
            break; // whitespace not followed by a comma ends the tuple
        }
        if (bad) {
            while (i < n && !isWs(s[i])) ++i; // skip the damaged tuple
            continue;
        }
        if (count >= 2) out.push_back({ vals[0], vals[1], vals[2], count >= 3 });
    }
}

// <gx:coord>: "lon lat [alt]"
inline bool ParseGxCoord(std::string_view s, Coord& c) {
    double v[3] = {};
    int count = 0;
    size_t i = 0;
    while (i < s.size() && count < 3) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
        size_t st = i;
        while (i < s.size() && !(s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
        if (st == i) break;
        if (!ParseGeoNumber(s.substr(st, i - st), v[count])) return false;
        ++count;
    }
    if (count < 2) return false;
    c = { v[0], v[1], v[2], count >= 3 };
    return true;
}

inline std::string StripMarkup(std::string text, size_t maxLen) {
    std::string out;
    out.reserve(std::min(text.size(), maxLen));
    bool inTag = false, lastSpace = false;
    for (char c : text) {
        if (c == '<') { inTag = true; continue; }
        if (inTag) { if (c == '>') inTag = false; continue; }
        bool ws = (c == ' ' || c == '\t' || c == '\r' || c == '\n');
        if (ws) {
            if (!lastSpace && !out.empty()) out.push_back(' ');
            lastSpace = true;
        } else {
            out.push_back(c);
            lastSpace = false;
        }
        if (out.size() >= maxLen) break;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

inline bool IsGeometryName(std::string_view n) {
    return n == "Point" || n == "LineString" || n == "LinearRing" || n == "Polygon" || n == "MultiGeometry" ||
           n == "Track" || n == "MultiTrack" || n == "Model";
}

} // namespace DetailKml

inline bool ParseKmlGeography(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    using namespace DetailKml;
    std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());

    X::Element root;
    std::string_view top = sv;
    if (X::FindChild(sv, "kml", root, false)) {
        if (root.selfClosing) return false;
        top = root.body;
    }

    SpreadsheetSheet sheet;
    sheet.name = L"Placemarks";
    sheet.rows.push_back({ L"#", L"Placemark Name", L"Folder", L"Geometry", L"Vertices",
                           L"Coordinates (Lon,Lat,Alt)", L"Description" });
    constexpr size_t kMaxRows = 10000;
    out.geoPoints.clear();
    std::map<std::string, size_t> geomCounts;
    size_t placemarks = 0, folders = 0, vertices = 0, otherFeatures = 0;
    std::string docName;
    // Per row: its time (TimeStamp / TimeSpan) and attributes (ExtendedData), turned into columns at the end
    std::vector<std::string> rowTimes;
    std::vector<std::vector<std::pair<std::string, std::string>>> rowAttrs;
    std::vector<std::string> attrKeys; // first-seen order
    bool anyTime = false;
    auto padRow = [&]() { rowTimes.resize(sheet.rows.size()); rowAttrs.resize(sheet.rows.size()); };

    auto fmt = [](double v) -> std::wstring {
        if (!std::isfinite(v)) return L"0";
        wchar_t buf[64] = {};
        if (std::fabs(v) >= 1e12) { swprintf_s(buf, L"%.6g", v); return buf; }
        swprintf_s(buf, L"%.6f", v);
        std::wstring s = buf;
        while (!s.empty() && s.back() == L'0') s.pop_back();
        if (!s.empty() && s.back() == L'.') s.pop_back();
        return s;
    };

    auto processPlacemark = [&](const X::Element& pm, const std::string& folder) {
        ++placemarks;
        std::string name = X::ChildText(pm.body, "name");
        std::string desc = StripMarkup(X::ChildText(pm.body, "description"), 300);

        // Geometry type: the first geometry element inside the placemark
        std::string geom;
        {
            size_t pos = 0;
            X::XmlTag t;
            while (X::NextTag(pm.body, pos, t)) {
                if (!t.isClosing && IsGeometryName(t.localName)) { geom = std::string(t.localName); break; }
            }
        }
        std::vector<Coord> coords;
        X::ForEachElement(pm.body, "coordinates", [&](const X::Element& c) {
            ParseCoordinates(X::DecodeText(c.body), coords, 200000);
            return true;
        });
        X::ForEachElement(pm.body, "coord", [&](const X::Element& c) { // gx:Track samples
            Coord k;
            if (ParseGxCoord(X::DecodeText(c.body), k)) coords.push_back(k);
            return coords.size() < 200000;
        });
        vertices += coords.size();
        ++geomCounts[geom.empty() ? std::string("(none)") : (geom == "Track" ? std::string("gx:Track") :
                                                              geom == "MultiTrack" ? std::string("gx:MultiTrack") : geom)];

        if (sheet.rows.size() > kMaxRows) return;
        // The attribute table of QGIS / ArcGIS / Google My Maps exports: <ExtendedData> with <Data name><value> or
        // <SchemaData><SimpleData name>; and the time of a <TimeStamp> / <TimeSpan>
        std::vector<std::pair<std::string, std::string>> attrs;
        X::Element ext;
        if (X::FindChild(pm.body, "ExtendedData", ext) && !ext.selfClosing) {
            X::ForEachElement(ext.body, "Data", [&](const X::Element& d) {
                std::string k = X::AttrText(d.attrs, "name");
                if (k.empty()) k = X::ChildText(d.body, "displayName");
                if (!k.empty() && attrs.size() < 64) attrs.push_back({ k, X::ChildText(d.body, "value") });
                return true;
            });
            X::ForEachElement(ext.body, "SimpleData", [&](const X::Element& d) {
                const std::string k = X::AttrText(d.attrs, "name");
                if (!k.empty() && attrs.size() < 64) attrs.push_back({ k, std::string(X::DecodeText(d.body)) });
                return true;
            });
        }
        for (const auto& kv : attrs) {
            if (attrKeys.size() < 40 && std::find(attrKeys.begin(), attrKeys.end(), kv.first) == attrKeys.end()) attrKeys.push_back(kv.first);
        }
        std::string when;
        X::Element timeEl;
        if (X::FindChild(pm.body, "TimeStamp", timeEl) && !timeEl.selfClosing) {
            when = X::ChildText(timeEl.body, "when");
        } else if (X::FindChild(pm.body, "TimeSpan", timeEl) && !timeEl.selfClosing) {
            const std::string b = X::ChildText(timeEl.body, "begin"), e = X::ChildText(timeEl.body, "end");
            when = b + (e.empty() ? std::string() : " .. " + e);
        }
        if (!when.empty()) anyTime = true;
        int rowIndex = static_cast<int>(sheet.rows.size());
        std::wstring nameW = PathUtils::Utf8ToWide(name);
        std::wstring first;
        if (!coords.empty()) {
            first = fmt(coords[0].lon) + L"," + fmt(coords[0].lat);
            if (coords[0].hasAlt) first += L"," + fmt(coords[0].alt);
        }
        sheet.rows.push_back({ std::to_wstring(rowIndex), nameW, PathUtils::Utf8ToWide(folder),
                               geom.empty() ? L"(none)" : PathUtils::Utf8ToWide(geom),
                               std::to_wstring(coords.size()), first, PathUtils::Utf8ToWide(desc) });
        padRow();
        rowTimes.back() = std::move(when);
        rowAttrs.back() = std::move(attrs);
        for (const auto& c : coords) AddGeoPoint(out, c.lat, c.lon, c.alt, rowIndex, nameW);
    };

    // Network links and overlays carry no placemark geometry but are features of their own: listed with their link
    auto processOther = [&](std::string_view kind, const X::Element& e, const std::string& folder) {
        ++otherFeatures;
        if (sheet.rows.size() > kMaxRows) return;
        std::string href;
        X::Element link;
        if ((X::FindChild(e.body, "Link", link) || X::FindChild(e.body, "Icon", link) || X::FindChild(e.body, "Url", link)) && !link.selfClosing) {
            href = X::ChildText(link.body, "href");
        }
        sheet.rows.push_back({ std::to_wstring(sheet.rows.size()), PathUtils::Utf8ToWide(X::ChildText(e.body, "name")),
                               PathUtils::Utf8ToWide(folder), PathUtils::Utf8ToWide(std::string(kind)), L"0", L"",
                               PathUtils::Utf8ToWide(href) });
        padRow();
    };

    // Documents and folders nest; placemarks are listed with their container path
    auto walk = [&](auto& self, std::string_view body, const std::string& path, int depth) -> void {
        if (depth > 32) return;
        X::ForEachChild(body, [&](std::string_view name, const X::Element& e) {
            if (name == "Document" || name == "Folder") {
                ++folders;
                std::string fname = X::ChildText(e.body, "name");
                if (name == "Document" && docName.empty()) docName = fname;
                std::string sub = path.empty() ? fname : (fname.empty() ? path : path + " / " + fname);
                self(self, e.body, sub, depth + 1);
            } else if (name == "Placemark") {
                processPlacemark(e, path);
            } else if (name == "NetworkLink" || name == "GroundOverlay" || name == "ScreenOverlay" || name == "PhotoOverlay") {
                processOther(name, e, path);
            }
            return true;
        });
    };
    walk(walk, top, std::string(), 0);
    if (placemarks == 0 && otherFeatures == 0) return false;

    // Time and attribute columns after the fixed ones
    padRow();
    if (anyTime || !attrKeys.empty()) {
        if (anyTime) sheet.rows[0].push_back(L"Time");
        for (const auto& k : attrKeys) sheet.rows[0].push_back(PathUtils::Utf8ToWide(k));
        for (size_t r = 1; r < sheet.rows.size(); ++r) {
            if (anyTime) sheet.rows[r].push_back(PathUtils::Utf8ToWide(rowTimes[r]));
            for (const auto& k : attrKeys) {
                std::wstring v;
                for (const auto& kv : rowAttrs[r]) if (kv.first == k) { v = PathUtils::Utf8ToWide(kv.second); break; }
                sheet.rows[r].push_back(std::move(v));
            }
        }
    }

    out.kind = OfficeFileKind::CsvTable;
    out.isSpreadsheet = true;
    out.formatTitle = L"Google Earth KML (.kml)";
    sheet.maxCols = sheet.rows.empty() ? 7 : sheet.rows[0].size();
    out.sheets.push_back(std::move(sheet));

    SpreadsheetSheet summary;
    summary.name = L"KML_Summary";
    summary.rows.push_back({ L"Property", L"Value" });
    if (!docName.empty()) summary.rows.push_back({ L"Document", PathUtils::Utf8ToWide(docName) });
    summary.rows.push_back({ L"Placemarks", std::to_wstring(placemarks) });
    summary.rows.push_back({ L"Documents / folders", std::to_wstring(folders) });
    summary.rows.push_back({ L"Vertices", std::to_wstring(vertices) });
    for (const auto& gc : geomCounts) {
        summary.rows.push_back({ L"Geometry: " + PathUtils::Utf8ToWide(gc.first), std::to_wstring(gc.second) });
    }
    summary.maxCols = 2;
    out.sheets.push_back(std::move(summary));
    out.valid = true;
    return true;
}

} // namespace Formats
