#pragma once
// UnityYamlScene.h — Unity Engine YAML Prefab & Scene (.prefab / .unity)

namespace Formats {

inline bool ParseUnityYamlSceneDoc(const std::vector<uint8_t>& raw, const std::wstring& ext, ParsedOfficeDocument& out) {
    if (ext == L".prefab" || ext == L".unity") {
        std::string_view sv(reinterpret_cast<const char*>(raw.data()), raw.size());
        if (sv.find('\0') != std::string_view::npos) return false;
        sv = ReaderText::StripUtf8Bom(sv);
        if (sv.find("--- !u!") == std::string_view::npos) return false;

        auto unityClassName = [](int cid) -> std::wstring {
            switch (cid) {
            case 1:    return L"GameObject";
            case 4:    return L"Transform";
            case 20:   return L"Camera";
            case 23:   return L"MeshRenderer";
            case 33:   return L"MeshFilter";
            case 54:   return L"Rigidbody";
            case 64:   return L"MeshCollider";
            case 65:   return L"BoxCollider";
            case 81:   return L"AudioListener";
            case 82:   return L"AudioSource";
            case 95:   return L"Animator";
            case 104:  return L"RenderSettings";
            case 108:  return L"Light";
            case 114:  return L"MonoBehaviour";
            case 135:  return L"SphereCollider";
            case 136:  return L"CapsuleCollider";
            case 137:  return L"SkinnedMeshRenderer";
            case 198:  return L"ParticleSystem";
            case 212:  return L"SpriteRenderer";
            case 218:  return L"Terrain";
            case 222:  return L"CanvasRenderer";
            case 223:  return L"Canvas";
            case 224:  return L"RectTransform";
            case 1001: return L"PrefabInstance";
            default:   return L"ClassID_" + std::to_wstring(cid);
            }
        };

        SpreadsheetSheet sh;
        sh.name = L"Unity_Hierarchy";
        sh.maxCols = 4;
        sh.rows.push_back({ L"FileID", L"Unity Class", L"m_Name", L"Position / Reference" });

        size_t pos = 0;
        while ((pos = sv.find("--- !u!", pos)) != std::string_view::npos && sh.rows.size() < 2000) {
            pos += 7;
            size_t eol = sv.find('\n', pos);
            if (eol == std::string_view::npos) eol = sv.size();
            std::string_view hdrLine = sv.substr(pos, eol - pos);
            while (!hdrLine.empty() && (hdrLine.back() == '\r' || hdrLine.back() == ' ')) hdrLine.remove_suffix(1);

            size_t amp = hdrLine.find('&');
            if (amp == std::string_view::npos) { pos = eol; continue; }
            int cid = 0;
            if (!ReaderText::ParseIntSv(ReaderText::TrimSv(hdrLine.substr(0, amp)), cid) || cid <= 0) {
                pos = eol;
                continue;
            }
            std::string_view fidSv = ReaderText::TrimSv(hdrLine.substr(amp + 1));
            size_t spaceInFid = fidSv.find(' '); // handle "stripped" suffix: "--- !u!1001 &123456 stripped"
            if (spaceInFid != std::string_view::npos) fidSv = fidSv.substr(0, spaceInFid);
            if (fidSv.empty()) { pos = eol; continue; }

            size_t nextObj = sv.find("--- !u!", eol);
            std::string_view blk = sv.substr(eol, (nextObj == std::string_view::npos ? sv.size() : nextObj) - eol);

            auto yamlField = [&](std::string_view key) -> std::string {
                size_t kp = blk.find(key);
                if (kp == std::string_view::npos) return {};
                kp += key.size();
                size_t ke = blk.find('\n', kp);
                std::string_view v = ReaderText::TrimSv(blk.substr(kp, (ke == std::string_view::npos ? blk.size() : ke) - kp));
                return std::string(v);
            };

            std::string mName = yamlField("m_Name:");
            std::string detail = yamlField("m_LocalPosition:");
            std::string father = yamlField("m_Father:");
            if (!father.empty() && father != "{fileID: 0}") {
                if (!detail.empty()) detail += " | parent=" + father;
                else detail = "parent=" + father;
            }
            if (detail.empty()) detail = yamlField("m_GameObject:");
            if (detail.empty()) detail = yamlField("m_Script:");

            sh.rows.push_back({
                PathUtils::Utf8ToWide(fidSv),
                unityClassName(cid),
                PathUtils::Utf8ToWide(mName),
                PathUtils::Utf8ToWide(detail)
            });
            pos = eol;
        }

        if (sh.rows.size() <= 1) return false;

        out.kind = OfficeFileKind::SqliteDb;
        out.isSpreadsheet = true;
        out.formatTitle = (ext == L".unity") ? L"Unity Engine YAML Scene (.unity)" : L"Unity Engine YAML Prefab (.prefab)";
        out.sheets.push_back(std::move(sh));
        out.valid = true;
        return true;
    }

    return false;
}

} // namespace Formats
