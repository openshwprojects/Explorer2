#pragma once
// EsriShapefileDoc.h — ESRI 2D/Attribute Shapefile (.shp / .shx) Reader

namespace Formats {
namespace GeoSciDetail {

// ============================================================================
// 1. ESRI Shapefile (.shp / .shx) + Optional Sibling .dbf Attribute Join
// ============================================================================
inline const wchar_t* ShpTypeName(int32_t st) {
    switch (st) {
        case 0:  return L"NullShape";
        case 1:  return L"Point";
        case 3:  return L"PolyLine";
        case 5:  return L"Polygon";
        case 8:  return L"MultiPoint";
        case 11: return L"PointZ";
        case 13: return L"PolyLineZ";
        case 15: return L"PolygonZ";
        case 18: return L"MultiPointZ";
        case 21: return L"PointM";
        case 23: return L"PolyLineM";
        case 25: return L"PolygonM";
        case 28: return L"MultiPointM";
        case 31: return L"MultiPatch";
        default: return L"Geometry";
    }
}

// The coordinate system a shapefile's <stem>.prj names (ESRI WKT 1). Projected coordinates are turned back into
// latitude / longitude on the projection's own ellipsoid (no datum shift: within ~200 m of WGS84 for the usual
// datums) for Transverse Mercator (UTM, Gauss-Krueger and most national grids), Lambert Conformal Conic, Mercator and
// Web Mercator; any other projection is left off the map rather than drawn in the wrong place.
struct ShpProjection {
    enum class Kind { None, Geographic, TransverseMercator, WebMercator, Mercator, LambertConic, Unsupported };
    Kind kind = Kind::None;
    std::wstring name, method;
    double a = 6378137.0, invf = 298.257223563;
    double lat0 = 0.0, lon0 = 0.0, k0 = 1.0, fe = 0.0, fn = 0.0, sp1 = 0.0, sp2 = 0.0;
    bool hasSp1 = false, hasSp2 = false, hasK0 = false;
    double unit = 1.0; // metres per linear unit

    bool Inverse(double X, double Y, double& lat, double& lon) const {
        constexpr double kPi = 3.14159265358979323846, kDeg = 180.0 / kPi, kRad = kPi / 180.0;
        const double f = (invf > 0.0) ? 1.0 / invf : 0.0;
        const double e2 = 2.0 * f - f * f, e = std::sqrt(e2);
        const double x = (X - fe) * unit, y = (Y - fn) * unit;
        auto tFunc = [&](double phi) {
            const double es = e * std::sin(phi);
            return std::tan(kPi / 4.0 - phi / 2.0) / std::pow((1.0 - es) / (1.0 + es), e / 2.0);
        };
        auto mFunc = [&](double phi) { return std::cos(phi) / std::sqrt(1.0 - e2 * std::sin(phi) * std::sin(phi)); };
        auto phiFromT = [&](double t) { // Snyder (7-9), iterated
            double phi = kPi / 2.0 - 2.0 * std::atan(t);
            for (int it = 0; it < 15; ++it) {
                const double es = e * std::sin(phi);
                const double nphi = kPi / 2.0 - 2.0 * std::atan(t * std::pow((1.0 - es) / (1.0 + es), e / 2.0));
                if (std::fabs(nphi - phi) < 1e-12) { phi = nphi; break; }
                phi = nphi;
            }
            return phi;
        };
        switch (kind) {
        case Kind::Geographic:
            lat = Y; lon = X;
            return true;
        case Kind::WebMercator: // spherical, radius a
            lon = lon0 + x / a * kDeg;
            lat = (2.0 * std::atan(std::exp(y / a)) - kPi / 2.0) * kDeg;
            return true;
        case Kind::Mercator: {
            const double k = hasSp1 ? mFunc(sp1 * kRad) : k0;
            if (k <= 0.0) return false;
            lon = lon0 + x / (a * k) * kDeg;
            lat = phiFromT(std::exp(-y / (a * k))) * kDeg;
            return true;
        }
        case Kind::TransverseMercator: { // Snyder (8-12) .. (8-25)
            const double ep2 = e2 / (1.0 - e2);
            auto M = [&](double phi) {
                return a * ((1.0 - e2 / 4.0 - 3.0 * e2 * e2 / 64.0 - 5.0 * e2 * e2 * e2 / 256.0) * phi
                            - (3.0 * e2 / 8.0 + 3.0 * e2 * e2 / 32.0 + 45.0 * e2 * e2 * e2 / 1024.0) * std::sin(2.0 * phi)
                            + (15.0 * e2 * e2 / 256.0 + 45.0 * e2 * e2 * e2 / 1024.0) * std::sin(4.0 * phi)
                            - (35.0 * e2 * e2 * e2 / 3072.0) * std::sin(6.0 * phi));
            };
            const double k = (k0 > 0.0) ? k0 : 1.0;
            const double mu = (M(lat0 * kRad) + y / k) / (a * (1.0 - e2 / 4.0 - 3.0 * e2 * e2 / 64.0 - 5.0 * e2 * e2 * e2 / 256.0));
            const double sq = std::sqrt(1.0 - e2), e1 = (1.0 - sq) / (1.0 + sq);
            const double phi1 = mu + (3.0 * e1 / 2.0 - 27.0 * e1 * e1 * e1 / 32.0) * std::sin(2.0 * mu)
                                   + (21.0 * e1 * e1 / 16.0 - 55.0 * e1 * e1 * e1 * e1 / 32.0) * std::sin(4.0 * mu)
                                   + (151.0 * e1 * e1 * e1 / 96.0) * std::sin(6.0 * mu)
                                   + (1097.0 * e1 * e1 * e1 * e1 / 512.0) * std::sin(8.0 * mu);
            const double s1 = std::sin(phi1), c1 = std::cos(phi1), t1 = std::tan(phi1);
            const double C1 = ep2 * c1 * c1, T1 = t1 * t1;
            const double N1 = a / std::sqrt(1.0 - e2 * s1 * s1);
            const double R1 = a * (1.0 - e2) / std::pow(1.0 - e2 * s1 * s1, 1.5);
            const double D = x / (N1 * k);
            const double D2 = D * D;
            lat = (phi1 - (N1 * t1 / R1) * (D2 / 2.0 - (5.0 + 3.0 * T1 + 10.0 * C1 - 4.0 * C1 * C1 - 9.0 * ep2) * D2 * D2 / 24.0
                   + (61.0 + 90.0 * T1 + 298.0 * C1 + 45.0 * T1 * T1 - 252.0 * ep2 - 3.0 * C1 * C1) * D2 * D2 * D2 / 720.0)) * kDeg;
            if (std::fabs(c1) < 1e-12) return false;
            lon = lon0 + ((D - (1.0 + 2.0 * T1 + C1) * D2 * D / 6.0
                   + (5.0 - 2.0 * C1 + 28.0 * T1 - 3.0 * C1 * C1 + 8.0 * ep2 + 24.0 * T1 * T1) * D2 * D2 * D / 120.0) / c1) * kDeg;
            return true;
        }
        case Kind::LambertConic: { // Snyder (15-7) .. (15-11); one standard parallel when both are the same
            const double p1 = (hasSp1 ? sp1 : lat0) * kRad, p2 = (hasSp2 ? sp2 : (hasSp1 ? sp1 : lat0)) * kRad, p0 = lat0 * kRad;
            double n = 0.0;
            if (std::fabs(p1 - p2) > 1e-10) n = (std::log(mFunc(p1)) - std::log(mFunc(p2))) / (std::log(tFunc(p1)) - std::log(tFunc(p2)));
            else n = std::sin(p1);
            if (std::fabs(n) < 1e-12) return false;
            const double k = (k0 > 0.0) ? k0 : 1.0;
            const double F = mFunc(p1) / (n * std::pow(tFunc(p1), n));
            const double rho0 = a * F * std::pow(tFunc(p0), n) * k;
            const double sgn = (n < 0.0) ? -1.0 : 1.0;
            const double rho = sgn * std::sqrt(x * x + (rho0 - y) * (rho0 - y));
            const double theta = std::atan2(sgn * x, sgn * (rho0 - y));
            if (rho == 0.0) { lat = sgn * 90.0; lon = lon0; return true; }
            const double t = std::pow(rho / (a * F * k), 1.0 / n);
            lat = phiFromT(t) * kDeg;
            lon = lon0 + theta / n * kDeg;
            return true;
        }
        default:
            return false;
        }
    }
};

inline ShpProjection ParseShpPrjWkt(std::string_view wkt) {
    ShpProjection pj;
    std::string up(wkt);
    for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    auto quotedAfter = [&](size_t at) -> std::string { // the "..." right after position at
        const size_t q1 = up.find('"', at);
        if (q1 == std::string::npos) return {};
        const size_t q2 = up.find('"', q1 + 1);
        if (q2 == std::string::npos) return {};
        return std::string(wkt.substr(q1 + 1, q2 - q1 - 1));
    };
    auto numbersAfterName = [&](size_t at, double* vals, int want) -> int { // KEY["name",v1,v2]
        size_t q1 = up.find('"', at);
        if (q1 == std::string::npos) return 0;
        size_t q2 = up.find('"', q1 + 1);
        if (q2 == std::string::npos) return 0;
        size_t p = q2 + 1;
        int got = 0;
        while (got < want) {
            while (p < up.size() && (up[p] == ',' || up[p] == ' ' || up[p] == '\t' || up[p] == '\r' || up[p] == '\n')) ++p;
            if (p >= up.size()) break;
            char* endp = nullptr;
            const double v = std::strtod(up.c_str() + p, &endp);
            if (endp == up.c_str() + p) break;
            vals[got++] = v;
            p = static_cast<size_t>(endp - up.c_str());
        }
        return got;
    };
    const size_t projcs = up.find("PROJCS[");
    const size_t geogcs = up.find("GEOGCS[");
    if (projcs == std::string::npos) {
        if (geogcs == std::string::npos) return pj;
        pj.kind = ShpProjection::Kind::Geographic;
        pj.name = PathUtils::Utf8ToWide(quotedAfter(geogcs));
        return pj;
    }
    pj.name = PathUtils::Utf8ToWide(quotedAfter(projcs));
    const size_t sph = up.find("SPHEROID[");
    if (sph != std::string::npos) {
        double v[2] = {};
        if (numbersAfterName(sph, v, 2) == 2 && v[0] > 1e6 && v[0] < 1e7 && v[1] >= 0.0) { pj.a = v[0]; pj.invf = v[1]; }
    }
    for (size_t at = up.find("PARAMETER["); at != std::string::npos; at = up.find("PARAMETER[", at + 10)) {
        std::string nm = quotedAfter(at);
        for (char& c : nm) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        double v = 0.0;
        if (numbersAfterName(at, &v, 1) != 1) continue;
        if (nm == "central_meridian" || nm == "longitude_of_origin" || nm == "longitude_of_center") pj.lon0 = v;
        else if (nm == "latitude_of_origin" || nm == "latitude_of_center") pj.lat0 = v;
        else if (nm == "scale_factor") { pj.k0 = v; pj.hasK0 = true; }
        else if (nm == "false_easting") pj.fe = v;
        else if (nm == "false_northing") pj.fn = v;
        else if (nm == "standard_parallel_1") { pj.sp1 = v; pj.hasSp1 = true; }
        else if (nm == "standard_parallel_2") { pj.sp2 = v; pj.hasSp2 = true; }
    }
    // the projected system's own linear unit is its last UNIT (the GEOGCS one, in degrees, comes before it)
    const size_t unitAt = up.rfind("UNIT[");
    if (unitAt != std::string::npos && unitAt > projcs) {
        double v = 0.0;
        if (numbersAfterName(unitAt, &v, 1) == 1 && v > 0.0 && v < 1e6) pj.unit = v;
    }
    const size_t projAt = up.find("PROJECTION[");
    std::string method = (projAt != std::string::npos) ? quotedAfter(projAt) : std::string();
    pj.method = PathUtils::Utf8ToWide(method);
    std::string key;
    for (char c : method) if (std::isalnum(static_cast<unsigned char>(c))) key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (key == "transversemercator" || key == "gausskruger" || key == "gausskrueger") pj.kind = ShpProjection::Kind::TransverseMercator;
    else if (key == "mercatorauxiliarysphere" || key == "popularvisualisationpseudomercator") pj.kind = ShpProjection::Kind::WebMercator;
    else if (key == "mercator" || key == "mercator1sp" || key == "mercator2sp") pj.kind = ShpProjection::Kind::Mercator;
    else if (key == "lambertconformalconic" || key == "lambertconformalconic1sp" || key == "lambertconformalconic2sp") pj.kind = ShpProjection::Kind::LambertConic;
    else pj.kind = ShpProjection::Kind::Unsupported;
    if (!pj.hasK0) pj.k0 = 1.0;
    // a spherical "Mercator" on the WGS84 radius is the Web Mercator of tile maps
    if (pj.kind == ShpProjection::Kind::Mercator && pj.invf == 0.0) pj.kind = ShpProjection::Kind::WebMercator;
    return pj;
}

inline bool ParseShapefile(const std::vector<uint8_t>& raw, const std::wstring& extLower, ParsedOfficeDocument& out) {
    if (raw.size() < 100 || RdU32BE(raw.data()) != 9994u) return false;

    uint32_t fileLenWords = RdU32BE(raw.data() + 24);
    int32_t shapeType = RdI32LE(raw.data() + 32);
    double xmin = RdF64LE(raw.data() + 36);
    double ymin = RdF64LE(raw.data() + 44);
    double xmax = RdF64LE(raw.data() + 52);
    double ymax = RdF64LE(raw.data() + 60);
    double zmin = RdF64LE(raw.data() + 68);
    double zmax = RdF64LE(raw.data() + 76);

    SpreadsheetSheet hdrSh;
    hdrSh.name = L"Shapefile_Header";
    hdrSh.rows.push_back({ L"Property", L"Value", L"Latitude", L"Longitude" });
    hdrSh.rows.push_back({ L"File Code", L"9994 (0x0000270A)", FmtCoord(ymin), FmtCoord(xmin) });
    hdrSh.rows.push_back({ L"Shape Geometry Type", std::wstring(ShpTypeName(shapeType)) + L" (" + std::to_wstring(shapeType) + L")", FmtCoord(ymax), FmtCoord(xmax) });
    hdrSh.rows.push_back({ L"Declared Length", PathUtils::FormatByteSize(static_cast<uint64_t>(fileLenWords) * 2ULL), L"", L"" });
    if (zmin != 0.0 || zmax != 0.0) {
        hdrSh.rows.push_back({ L"Z Elevation Range", FmtNum(zmin) + L" .. " + FmtNum(zmax), L"", L"" });
    }
    FinalizeCols(hdrSh);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = (extLower == L".shx") ? L"ESRI Shapefile Spatial Index (.shx)" : L"ESRI Vector Shapefile (.shp)";

    // Keep 100-byte header-only bounding-box compatibility (Stage12.Test13)
    if (raw.size() == 100) {
        out.sheets.push_back(std::move(hdrSh));
        out.valid = true;
        return true;
    }

    if (extLower == L".shx") {
        SpreadsheetSheet idxSh;
        idxSh.name = L"SHX_Index";
        idxSh.rows.push_back({ L"Record #", L"Byte Offset (.shp)", L"Record Length (Bytes)" });
        size_t pos = 100;
        size_t recIdx = 1;
        while (pos + 8 <= raw.size() && idxSh.rows.size() <= 1000) {
            uint32_t offWords = RdU32BE(raw.data() + pos);
            uint32_t lenWords = RdU32BE(raw.data() + pos + 4);
            idxSh.rows.push_back({
                std::to_wstring(recIdx++),
                std::to_wstring(static_cast<uint64_t>(offWords) * 2ULL),
                std::to_wstring(static_cast<uint64_t>(lenWords) * 2ULL)
            });
            pos += 8;
        }
        FinalizeCols(idxSh);
        out.sheets.push_back(std::move(idxSh));
        out.sheets.push_back(std::move(hdrSh));
        out.valid = true;
        return true;
    }

    // Sibling <stem>.dbf attribute table on disk, in the code page its <stem>.cpg names (GDAL / ArcGIS / QGIS write
    // one, "UTF-8" mostly, and leave the DBF's language driver byte at 0). The n-th shape record belongs to the n-th
    // DBF record, deleted records included, so the join goes through the record -> row map, not the row list
    ParsedOfficeDocument dbfDoc;
    std::vector<int> dbfRecordRows;
    bool hasDbf = false;
    ShpProjection prj;
    if (out.filePath.size() > 4) {
        const std::wstring stem = out.filePath.substr(0, out.filePath.size() - 4);
        unsigned cpgCodePage = 0;
        std::vector<uint8_t> cpgBytes;
        if (PathUtils::ReadFileBytes(stem + L".cpg", 256, cpgBytes) && !cpgBytes.empty()) {
            cpgCodePage = DetailDbf::CodePageFromCpgText(std::string_view(reinterpret_cast<const char*>(cpgBytes.data()), cpgBytes.size()));
        }
        std::vector<uint8_t> dbfBytes;
        if (PathUtils::ReadFileBytes(stem + L".dbf", 16 * 1024 * 1024, dbfBytes) && !dbfBytes.empty()) {
            hasDbf = ParseDbfDatabase(dbfBytes, dbfDoc, cpgCodePage, &dbfRecordRows) && !dbfDoc.sheets.empty() && !dbfDoc.sheets[0].rows.empty();
        }
        std::vector<uint8_t> prjBytes;
        if (PathUtils::ReadFileBytes(stem + L".prj", 64 * 1024, prjBytes) && !prjBytes.empty()) {
            prj = ParseShpPrjWkt(std::string_view(reinterpret_cast<const char*>(prjBytes.data()), prjBytes.size()));
        }
    }
    if (prj.kind != ShpProjection::Kind::None) {
        std::wstring cs = prj.name.empty() ? L"(unnamed)" : prj.name;
        if (!prj.method.empty()) cs += L" - " + prj.method;
        if (prj.kind == ShpProjection::Kind::Unsupported) cs += L" (not drawn on the map: projection not supported)";
        hdrSh.rows.push_back({ L"Coordinate System (.prj)", cs, L"", L"" });
    }
    // The attribute row of the shape record with this 1-based ordinal, or nullptr (no DBF, deleted record, past the end)
    auto dbfRowFor = [&](size_t ordinal) -> const std::vector<std::wstring>* {
        if (!hasDbf || ordinal == 0 || ordinal > dbfRecordRows.size()) return nullptr;
        const int row = dbfRecordRows[ordinal - 1];
        return (row > 0 && static_cast<size_t>(row) < dbfDoc.sheets[0].rows.size()) ? &dbfDoc.sheets[0].rows[static_cast<size_t>(row)] : nullptr;
    };

    SpreadsheetSheet featSh;
    featSh.name = L"Shape_Features";
    std::vector<std::wstring> fhdr = { L"Record #", L"Geometry", L"Parts", L"Vertices", L"Latitude", L"Longitude", L"Elevation / Bounds" };
    if (hasDbf) {
        for (const auto& colName : dbfDoc.sheets[0].rows[0]) fhdr.push_back(colName);
    }
    featSh.rows.push_back(std::move(fhdr));

    auto pushShpGeoPoint = [&](double x, double y, double z, int rowIdx, const std::wstring& lbl) -> std::pair<double, double> {
        double lat = y, lon = x;
        if (prj.kind != ShpProjection::Kind::None) {
            // the .prj says what the numbers are; a projection this reader cannot invert leaves the point off the map
            if (!prj.Inverse(x, y, lat, lon)) {
                lat = lon = std::numeric_limits<double>::quiet_NaN();
            }
        } else if ((std::fabs(lat) > 90.0 || std::fabs(lon) > 180.0) && // no .prj: guess Web Mercator (EPSG:3857) metres
            std::fabs(x) <= 20037508.35 && std::fabs(y) <= 20037508.35 &&
            (std::fabs(x) > 180.0 || std::fabs(y) > 90.0))
        {
            constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
            lon = (x / 20037508.342789244) * 180.0;
            lat = (2.0 * std::atan(std::exp((y / 20037508.342789244) * 3.14159265358979323846)) - 1.5707963267948966) * kRadToDeg;
        }
        if (out.geoPoints.size() < 10000 && std::isfinite(lat) && std::isfinite(lon) &&
            std::fabs(lat) <= 90.0 && std::fabs(lon) <= 180.0)
        {
            GpsTrackPoint gp;
            gp.lat = lat;
            gp.lon = lon;
            gp.elevM = std::isfinite(z) ? static_cast<float>(z) : 0.0f;
            gp.rowIndex = rowIdx;
            gp.label = lbl;
            out.geoPoints.push_back(std::move(gp));
        }
        return { lat, lon };
    };

    auto fmtLatLon = [](double v) { return std::isfinite(v) ? FmtCoord(v) : std::wstring(); };

    size_t pos = 100;
    size_t recIdx = 0;
    while (pos + 8 <= raw.size()) {
        uint32_t recNum = RdU32BE(raw.data() + pos);
        uint32_t contentWords = RdU32BE(raw.data() + pos + 4);
        pos += 8;
        size_t recBytes = static_cast<size_t>(contentWords) * 2;
        if (recBytes < 4 || recBytes > raw.size() - pos) break;

        const uint8_t* rp = raw.data() + pos;
        int32_t rType = RdI32LE(rp);
        ++recIdx;
        int sheetRowIdx = static_cast<int>(featSh.rows.size());
        std::wstring recLabel = L"Feature #" + std::to_wstring(recNum);
        const std::vector<std::wstring>* attrRow = dbfRowFor(recIdx);
        if (attrRow && !attrRow->empty() && !(*attrRow)[0].empty()) {
            recLabel = (*attrRow)[0];
        }

        std::vector<std::wstring> frow;
        if (rType == 0) {
            frow = { std::to_wstring(recNum), L"NullShape", L"0", L"0", L"", L"", L"" };
        } else if ((rType == 1 || rType == 11 || rType == 21) && recBytes >= 20) {
            double x = RdF64LE(rp + 4);
            double y = RdF64LE(rp + 12);
            double z = (rType == 11 && recBytes >= 28) ? RdF64LE(rp + 20) : 0.0;
            auto [lat, lon] = pushShpGeoPoint(x, y, z, sheetRowIdx, recLabel);
            frow = {
                std::to_wstring(recNum), ShpTypeName(rType), L"1", L"1",
                fmtLatLon(lat), fmtLatLon(lon),
                (rType == 11) ? (FmtNum(z) + L" m") : L""
            };
        } else if ((rType == 8 || rType == 18 || rType == 28) && recBytes >= 40) { // MultiPoint
            int32_t numPts = RdI32LE(rp + 36);
            if (numPts > 0 && 40 + static_cast<uint64_t>(numPts) * 16 <= recBytes) {
                double sumLat = 0.0, sumLon = 0.0;
                for (int32_t p = 0; p < numPts; ++p) {
                    double px = RdF64LE(rp + 40 + static_cast<size_t>(p) * 16);
                    double py = RdF64LE(rp + 48 + static_cast<size_t>(p) * 16);
                    auto [lat, lon] = pushShpGeoPoint(px, py, 0.0, sheetRowIdx, recLabel);
                    sumLat += lat; sumLon += lon;
                }
                frow = {
                    std::to_wstring(recNum), ShpTypeName(rType), L"1", std::to_wstring(numPts),
                    fmtLatLon(sumLat / numPts), fmtLatLon(sumLon / numPts), L""
                };
            }
        } else if ((rType == 3 || rType == 5 || rType == 13 || rType == 15 || rType == 23 || rType == 25) && recBytes >= 44) {
            double bxMin = RdF64LE(rp + 4), byMin = RdF64LE(rp + 12), bxMax = RdF64LE(rp + 20), byMax = RdF64LE(rp + 28);
            int32_t numParts = RdI32LE(rp + 36);
            int32_t numPts   = RdI32LE(rp + 40);
            if (numParts >= 0 && numPts > 0) {
                uint64_t ptsOff = 44ULL + static_cast<uint64_t>(numParts) * 4ULL;
                uint64_t zOff   = ptsOff + static_cast<uint64_t>(numPts) * 16ULL + 16ULL;
                if (ptsOff + static_cast<uint64_t>(numPts) * 16ULL <= recBytes) {
                    double sumLat = 0.0, sumLon = 0.0;
                    for (int32_t p = 0; p < numPts; ++p) {
                        double px = RdF64LE(rp + static_cast<size_t>(ptsOff) + static_cast<size_t>(p) * 16);
                        double py = RdF64LE(rp + static_cast<size_t>(ptsOff) + static_cast<size_t>(p) * 16 + 8);
                        double pz = ((rType == 13 || rType == 15) && zOff + static_cast<uint64_t>(p + 1) * 8ULL <= recBytes)
                            ? RdF64LE(rp + static_cast<size_t>(zOff) + static_cast<size_t>(p) * 8) : 0.0;
                        auto [lat, lon] = pushShpGeoPoint(px, py, pz, sheetRowIdx, recLabel);
                        sumLat += lat; sumLon += lon;
                    }
                    std::wstring bStr = L"[" + FmtNum(bxMin) + L"," + FmtNum(byMin) + L" .. " + FmtNum(bxMax) + L"," + FmtNum(byMax) + L"]";
                    frow = {
                        std::to_wstring(recNum), ShpTypeName(rType), std::to_wstring(numParts), std::to_wstring(numPts),
                        fmtLatLon(sumLat / numPts), fmtLatLon(sumLon / numPts), bStr
                    };
                }
            }
        }

        if (!frow.empty() && featSh.rows.size() <= 1000) {
            if (attrRow) {
                for (const auto& cell : *attrRow) frow.push_back(cell);
            }
            featSh.rows.push_back(std::move(frow));
        }
        pos += recBytes;
    }

    FinalizeCols(featSh);
    if (featSh.rows.size() > 1) {
        out.sheets.push_back(std::move(featSh));
    }
    out.sheets.push_back(std::move(hdrSh));
    out.valid = true;
    return true;
}

} // namespace GeoSciDetail

inline bool ParseEsriShapefileDoc(const std::vector<uint8_t>& raw, const std::wstring& extLower, ParsedOfficeDocument& out) { return GeoSciDetail::ParseShapefile(raw, extLower, out); }

} // namespace Formats
