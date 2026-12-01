#include "config.h"
#include <shlobj.h>
#include <fstream>
#include <sstream>

namespace hp {

std::wstring get_app_data_dir() {
    PWSTR appData = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        dir = std::wstring(appData) + L"\\HosEWPilot";
        CoTaskMemFree(appData);
    } else {
        dir = L".\\HosEWPilotData";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back((char)c);
    }
    return out;
}

static std::string json_unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            if (n == 'n') out.push_back('\n');
            else if (n == 'r') out.push_back('\r');
            else if (n == 't') out.push_back('\t');
            else out.push_back(n);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// Lightweight, zero-dependency key=value / JSON-subset loader for AppConfig
void save_config(const AppConfig& cfg) {
    std::wstring path = get_app_data_dir() + L"\\config.json";
    std::ostringstream os;
    os << "{\n";
    os << "  \"theme\": " << (int)cfg.theme << ",\n";
    os << "  \"iconStyle\": " << (int)cfg.iconStyle << ",\n";
    os << "  \"cardShape\": " << (int)cfg.cardShape << ",\n";
    os << "  \"storageBarStyle\": " << (int)cfg.storageBarStyle << ",\n";
    os << "  \"uiFont\": \"" << json_escape(wide_to_utf8(cfg.uiFont)) << "\",\n";
    os << "  \"monoFont\": \"" << json_escape(wide_to_utf8(cfg.monoFont)) << "\",\n";
    os << "  \"fontSize\": " << cfg.fontSize << ",\n";
    os << "  \"showHidden\": " << (cfg.showHidden ? "true" : "false") << ",\n";
    os << "  \"showSystem\": " << (cfg.showSystem ? "true" : "false") << ",\n";
    os << "  \"showExtensions\": " << (cfg.showExtensions ? "true" : "false") << ",\n";
    os << "  \"highlightRecents\": " << (cfg.highlightRecents ? "true" : "false") << ",\n";
    os << "  \"folderSortOrder\": " << (int)cfg.folderSortOrder << ",\n";
    os << "  \"calcFolderSizesSsd\": " << (cfg.calcFolderSizesSsd ? "true" : "false") << ",\n";
    os << "  \"calcFolderSizesHdd\": " << (cfg.calcFolderSizesHdd ? "true" : "false") << ",\n";
    os << "  \"alternatingRows\": " << (cfg.alternatingRows ? "true" : "false") << ",\n";
    os << "  \"vimNavigation\": " << (cfg.vimNavigation ? "true" : "false") << ",\n";
    os << "  \"smoothScroll\": " << (cfg.smoothScroll ? "true" : "false") << ",\n";
    os << "  \"showSizeBars\": " << (cfg.showSizeBars ? "true" : "false") << ",\n";
    os << "  \"showGitStatus\": " << (cfg.showGitStatus ? "true" : "false") << ",\n";
    os << "  \"showSidebar\": " << (cfg.showSidebar ? "true" : "false") << ",\n";
    os << "  \"sideRecentsOpen\": " << (cfg.sideRecentsOpen ? "true" : "false") << ",\n";
    os << "  \"sideBookmarksOpen\": " << (cfg.sideBookmarksOpen ? "true" : "false") << ",\n";
    os << "  \"sideStorageOpen\": " << (cfg.sideStorageOpen ? "true" : "false") << ",\n";
    os << "  \"sidePlacesOpen\": " << (cfg.sidePlacesOpen ? "true" : "false") << ",\n";
    os << "  \"showColType\": " << (cfg.showColType ? "true" : "false") << ",\n";
    os << "  \"showColModified\": " << (cfg.showColModified ? "true" : "false") << ",\n";
    os << "  \"showColSize\": " << (cfg.showColSize ? "true" : "false") << ",\n";
    os << "  \"showColCreated\": " << (cfg.showColCreated ? "true" : "false") << ",\n";
    os << "  \"showColExt\": " << (cfg.showColExt ? "true" : "false") << ",\n";
    os << "  \"showColAttrs\": " << (cfg.showColAttrs ? "true" : "false") << ",\n";
    os << "  \"colTypeW\": " << cfg.colTypeW << ",\n";
    os << "  \"colModW\": " << cfg.colModW << ",\n";
    os << "  \"colSizeW\": " << cfg.colSizeW << ",\n";
    os << "  \"colCreatedW\": " << cfg.colCreatedW << ",\n";
    os << "  \"colExtW\": " << cfg.colExtW << ",\n";
    os << "  \"colAttrsW\": " << cfg.colAttrsW << ",\n";
    os << "  \"sidebarWidth\": " << cfg.sidebarWidth << ",\n";
    os << "  \"inspectorWidth\": " << cfg.inspectorWidth << ",\n";
    os << "  \"gridThumbSize\": " << cfg.gridThumbSize << ",\n";
    os << "  \"listDensity\": " << cfg.listDensity << ",\n";
    os << "  \"winX\": " << cfg.winX << ",\n";
    os << "  \"winY\": " << cfg.winY << ",\n";
    os << "  \"winW\": " << cfg.winW << ",\n";
    os << "  \"winH\": " << cfg.winH << ",\n";
    os << "  \"winMaximized\": " << (cfg.winMaximized ? "true" : "false") << ",\n";

    auto writeArr = [&](const char* key, const std::vector<std::wstring>& arr, bool comma) {
        os << "  \"" << key << "\": [";
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i) os << ", ";
            os << "\"" << json_escape(wide_to_utf8(arr[i])) << "\"";
        }
        os << "]" << (comma ? "," : "") << "\n";
    };
    writeArr("bookmarks", cfg.bookmarks, true);
    writeArr("recents", cfg.recents, true);
    writeArr("lastTabs", cfg.lastTabs, false);
    os << "}\n";

    std::string data = os.str();
    UniqueHandle f(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (f.valid()) {
        DWORD written = 0;
        WriteFile(f.get(), data.data(), (DWORD)data.size(), &written, nullptr);
    }
}

static bool extract_value(const std::string& json, const std::string& key, std::string& outVal) {
    std::string pat = "\"" + key + "\"";
    size_t p = json.find(pat);
    if (p == std::string::npos) return false;
    p = json.find(':', p + pat.size());
    if (p == std::string::npos) return false;
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
    if (p >= json.size()) return false;
    if (json[p] == '"') {
        ++p;
        size_t start = p;
        while (p < json.size()) {
            if (json[p] == '\\' && p + 1 < json.size()) { p += 2; continue; }
            if (json[p] == '"') break;
            ++p;
        }
        outVal = json_unescape(std::string_view(json.data() + start, p - start));
        return true;
    } else if (json[p] == '[') {
        size_t start = p;
        int depth = 0;
        bool inStr = false;
        while (p < json.size()) {
            if (json[p] == '\\' && inStr && p + 1 < json.size()) { p += 2; continue; }
            if (json[p] == '"') inStr = !inStr;
            else if (!inStr && json[p] == '[') ++depth;
            else if (!inStr && json[p] == ']') { if (--depth == 0) { ++p; break; } }
            ++p;
        }
        outVal = json.substr(start, p - start);
        return true;
    } else {
        size_t start = p;
        while (p < json.size() && json[p] != ',' && json[p] != '\n' && json[p] != '\r' && json[p] != '}') ++p;
        outVal = json.substr(start, p - start);
        return true;
    }
}

static std::vector<std::wstring> parse_string_array(const std::string& arr) {
    std::vector<std::wstring> out;
    size_t p = 0;
    while (p < arr.size()) {
        p = arr.find('"', p);
        if (p == std::string::npos) break;
        ++p;
        size_t start = p;
        while (p < arr.size()) {
            if (arr[p] == '\\' && p + 1 < arr.size()) { p += 2; continue; }
            if (arr[p] == '"') break;
            ++p;
        }
        std::wstring ws = utf8_to_wide(json_unescape(std::string_view(arr.data() + start, p - start)));
        if (!ws.empty()) out.push_back(std::move(ws));
        ++p;
    }
    return out;
}

AppConfig load_config() {
    AppConfig cfg;
    std::wstring path = get_app_data_dir() + L"\\config.json";
    UniqueHandle f(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f.valid()) return cfg;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f.get(), &sz) || sz.QuadPart <= 0 || sz.QuadPart > 2 * 1024 * 1024) return cfg;
    std::string json((size_t)sz.QuadPart, '\0');
    DWORD read = 0;
    if (!ReadFile(f.get(), json.data(), (DWORD)json.size(), &read, nullptr)) return cfg;
    json.resize(read);

    std::string v;
    if (extract_value(json, "theme", v)) cfg.theme = (ThemeKind)std::clamp(atoi(v.c_str()), 0, 2);
    if (extract_value(json, "iconStyle", v)) cfg.iconStyle = (IconStyle)std::clamp(atoi(v.c_str()), 0, 4);
    if (extract_value(json, "cardShape", v)) cfg.cardShape = (CardShape)std::clamp(atoi(v.c_str()), 0, 2);
    if (extract_value(json, "storageBarStyle", v)) cfg.storageBarStyle = (StorageBarStyle)std::clamp(atoi(v.c_str()), 0, 3);
    if (extract_value(json, "uiFont", v) && !v.empty()) cfg.uiFont = utf8_to_wide(v);
    if (extract_value(json, "monoFont", v) && !v.empty()) cfg.monoFont = utf8_to_wide(v);
    if (extract_value(json, "fontSize", v)) cfg.fontSize = std::clamp((float)atof(v.c_str()), 10.0f, 24.0f);
    if (extract_value(json, "showHidden", v)) cfg.showHidden = (v == "true");
    if (extract_value(json, "showSystem", v)) cfg.showSystem = (v == "true");
    if (extract_value(json, "showExtensions", v)) cfg.showExtensions = (v == "true");
    if (extract_value(json, "highlightRecents", v)) cfg.highlightRecents = (v == "true");
    if (extract_value(json, "folderSortOrder", v)) cfg.folderSortOrder = (FolderSortOrder)std::clamp(atoi(v.c_str()), 0, 2);
    if (extract_value(json, "calcFolderSizesSsd", v)) cfg.calcFolderSizesSsd = (v == "true");
    if (extract_value(json, "calcFolderSizesHdd", v)) cfg.calcFolderSizesHdd = (v == "true");
    if (extract_value(json, "alternatingRows", v)) cfg.alternatingRows = (v == "true");
    if (extract_value(json, "vimNavigation", v)) cfg.vimNavigation = (v == "true");
    if (extract_value(json, "smoothScroll", v)) cfg.smoothScroll = (v == "true");
    if (extract_value(json, "showSizeBars", v)) cfg.showSizeBars = (v == "true");
    if (extract_value(json, "showGitStatus", v)) cfg.showGitStatus = (v == "true");
    if (extract_value(json, "showSidebar", v)) cfg.showSidebar = (v == "true");
    if (extract_value(json, "sideRecentsOpen", v)) cfg.sideRecentsOpen = (v == "true");
    if (extract_value(json, "sideBookmarksOpen", v)) cfg.sideBookmarksOpen = (v == "true");
    if (extract_value(json, "sideStorageOpen", v)) cfg.sideStorageOpen = (v == "true");
    if (extract_value(json, "sidePlacesOpen", v)) cfg.sidePlacesOpen = (v == "true");
    if (extract_value(json, "showColType", v)) cfg.showColType = (v == "true");
    if (extract_value(json, "showColModified", v)) cfg.showColModified = (v == "true");
    if (extract_value(json, "showColSize", v)) cfg.showColSize = (v == "true");
    if (extract_value(json, "showColCreated", v)) cfg.showColCreated = (v == "true");
    if (extract_value(json, "showColExt", v)) cfg.showColExt = (v == "true");
    if (extract_value(json, "showColAttrs", v)) cfg.showColAttrs = (v == "true");
    if (extract_value(json, "colTypeW", v)) cfg.colTypeW = std::clamp((float)atof(v.c_str()), 50.0f, 400.0f);
    if (extract_value(json, "colModW", v)) cfg.colModW = std::clamp((float)atof(v.c_str()), 60.0f, 300.0f);
    if (extract_value(json, "colSizeW", v)) cfg.colSizeW = std::clamp((float)atof(v.c_str()), 60.0f, 260.0f);
    if (extract_value(json, "colCreatedW", v)) cfg.colCreatedW = std::clamp((float)atof(v.c_str()), 60.0f, 300.0f);
    if (extract_value(json, "colExtW", v)) cfg.colExtW = std::clamp((float)atof(v.c_str()), 40.0f, 180.0f);
    if (extract_value(json, "colAttrsW", v)) cfg.colAttrsW = std::clamp((float)atof(v.c_str()), 40.0f, 140.0f);
    if (extract_value(json, "sidebarWidth", v)) cfg.sidebarWidth = std::clamp((float)atof(v.c_str()), 160.0f, 480.0f);
    if (extract_value(json, "inspectorWidth", v)) cfg.inspectorWidth = std::clamp((float)atof(v.c_str()), 240.0f, 700.0f);
    if (extract_value(json, "gridThumbSize", v)) cfg.gridThumbSize = std::clamp((float)atof(v.c_str()), 60.0f, 320.0f);
    if (extract_value(json, "listDensity", v)) cfg.listDensity = std::clamp(atoi(v.c_str()), 0, 2);
    if (extract_value(json, "winX", v)) {
        int x = atoi(v.c_str());
        cfg.winX = (x > -8000 && x < 16000) ? x : CW_USEDEFAULT;
    }
    if (extract_value(json, "winY", v)) {
        int y = atoi(v.c_str());
        cfg.winY = (y > -8000 && y < 16000) ? y : CW_USEDEFAULT;
    }
    if (extract_value(json, "winW", v)) cfg.winW = std::clamp(atoi(v.c_str()), 800, 4000);
    if (extract_value(json, "winH", v)) cfg.winH = std::clamp(atoi(v.c_str()), 500, 2400);
    if (extract_value(json, "winMaximized", v)) cfg.winMaximized = (v == "true");
    if (extract_value(json, "bookmarks", v)) cfg.bookmarks = parse_string_array(v);
    if (extract_value(json, "recents", v)) cfg.recents = parse_string_array(v);
    if (extract_value(json, "lastTabs", v)) cfg.lastTabs = parse_string_array(v);
    return cfg;
}

} // namespace hp
