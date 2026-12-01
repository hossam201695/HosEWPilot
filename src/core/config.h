#pragma once
#include "types.h"
#include <vector>
#include <string>

namespace hp {

enum class ThemeKind : int { ObsidianDark = 0, MidnightBlue = 1, CleanLight = 2 };
enum class ViewMode : int { Details = 0, Grid = 1, Columns = 2, Tree = 3 };
enum class FolderSortOrder : int { FoldersFirst = 0, Mixed = 1, FoldersLast = 2 };
enum class IconStyle : int { WindowsOriginal = 0, Modern3D = 1, MinimalistFlat = 2, NeonGlass = 3, RetroClassic = 4 };
enum class CardShape : int { Rounded = 0, Pill = 1, Sharp = 2 };
enum class StorageBarStyle : int { FilePilotCyan = 0, DynamicHealth = 1, Emerald = 2, Violet = 3 };

struct AppConfig {
    ThemeKind theme = ThemeKind::ObsidianDark;
    IconStyle iconStyle = IconStyle::WindowsOriginal;
    CardShape cardShape = CardShape::Rounded;
    StorageBarStyle storageBarStyle = StorageBarStyle::FilePilotCyan;
    std::wstring uiFont = L"Segoe UI";
    std::wstring monoFont = L"Cascadia Mono";
    float fontSize = 13.0f;
    bool showHidden = false;
    bool showSystem = false;
    bool showExtensions = true;
    bool highlightRecents = false;
    FolderSortOrder folderSortOrder = FolderSortOrder::FoldersFirst;
    bool calcFolderSizesSsd = true;
    bool calcFolderSizesHdd = false;
    bool alternatingRows = true;
    bool vimNavigation = true;
    bool smoothScroll = true;
    bool showSizeBars = true;
    bool showGitStatus = true;
    bool showSidebar = true;
    bool sideRecentsOpen = true;
    bool sideBookmarksOpen = true;
    bool sideStorageOpen = true;
    bool sidePlacesOpen = true;

    // Optional toggleable columns & persisted column widths
    bool showColType = true;
    bool showColModified = true;
    bool showColSize = true;
    bool showColCreated = false;
    bool showColExt = false;
    bool showColAttrs = false;
    float colTypeW = 130.0f;
    float colModW = 130.0f;
    float colSizeW = 114.0f;
    float colCreatedW = 130.0f;
    float colExtW = 68.0f;
    float colAttrsW = 64.0f;

    float sidebarWidth = 240.0f;
    float inspectorWidth = 360.0f;
    float gridThumbSize = 116.0f;
    int listDensity = 1; // 0=Compact(24px), 1=Standard(30px), 2=Comfortable(44px w/ inline thumbs)
    int winX = CW_USEDEFAULT, winY = CW_USEDEFAULT, winW = 1480, winH = 920;
    bool winMaximized = false;

    std::vector<std::wstring> bookmarks;
    std::vector<std::wstring> recents;
    std::vector<std::wstring> lastTabs;
};

std::wstring get_app_data_dir();
AppConfig load_config();
void save_config(const AppConfig& cfg);

} // namespace hp
