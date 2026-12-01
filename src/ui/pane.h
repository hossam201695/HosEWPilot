#pragma once
#include "../core/types.h"
#include "../core/config.h"
#include "../fs/dir_engine.h"
#include "text_input.h"
#include <unordered_set>
#include <unordered_map>

namespace hp {

struct MillerColumn {
    std::wstring path;
    std::shared_ptr<DirSnapshot> snap;
    int selectedIdx = -1;
    float scrollY = 0.0f;
};

struct TabState {
    std::wstring path = L"This PC";
    std::vector<std::wstring> history;
    int historyIdx = -1;

    std::shared_ptr<DirSnapshot> snapshot;
    std::vector<FileEntry> treeFlatEntries; // flattened entries when viewMode == ViewMode::Tree
    std::unordered_set<std::wstring> expandedDirs;
    std::unordered_map<std::wstring, std::shared_ptr<DirSnapshot>> treeChildCache;

    // Miller columns chain (viewMode == ViewMode::Columns)
    std::vector<MillerColumn> millerCols;

    // Filtered visible row indices into active entry vector
    std::vector<FilteredRow> rows;
    std::unordered_set<std::wstring> selectedPaths; // stable across sorts & refreshes!
    int cursorRow = 0;
    int anchorRow = 0;
    float scrollY = 0.0f;
    float targetScrollY = 0.0f;

    ViewMode viewMode = ViewMode::Details;
    SortColumn sortCol = SortColumn::Name;
    bool sortAsc = true;

    // Per-tab FilePilot display toggles & smooth open-tab animation
    bool showFolders = true;
    bool showFiles = true;
    bool flattenSubfolders = false;
    float tabAnimProgress = 1.0f; // 0.0 -> 1.0 smooth open-tab grow animation!

    // Filter & Recursive Search
    TextInput filterInput;
    bool recursiveSearchMode = false;
    bool searchRunning = false;
    std::shared_ptr<DirSnapshot> searchSnapshot;

    // Inline rename
    bool renaming = false;
    std::wstring renameTargetPath;
    TextInput renameInput;

    // Async load tracking
    bool loading = false;
    uint64_t loadingStartTick = 0; // defers "Loading..." flash by 90ms -> ZERO flicker on SSD!
    std::wstring gitBranch;
    std::shared_ptr<std::atomic<uint64_t>> loadGen = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<uint64_t>> sizeGen = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<uint64_t>> searchGen = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<uint64_t>> thumbGen = std::make_shared<std::atomic<uint64_t>>(0);

    const std::vector<FileEntry>& active_entries() const {
        if (recursiveSearchMode && searchSnapshot) return searchSnapshot->entries;
        if (viewMode == ViewMode::Tree && !treeFlatEntries.empty()) return treeFlatEntries;
        if (snapshot) return snapshot->entries;
        static const std::vector<FileEntry> kEmpty;
        return kEmpty;
    }

    std::wstring tab_title() const {
        if (recursiveSearchMode) return L"Search: " + filterInput.text;
        return filename_of(path);
    }
};

struct PaneState {
    int id = 0;
    std::vector<std::unique_ptr<TabState>> tabs;
    int activeTab = 0;
    bool editingPath = false;
    TextInput pathInput;
    DirWatcher watcher;

    // Column widths in Details view
    float colTypeW = 130.0f;
    float colModW  = 130.0f;
    float colSizeW = 112.0f;

    // Layout rects computed every frame
    RectF rect{};
    RectF contentRect{};
    RectF headerRect{};
    RectF tabBarRect{};
    RectF toolbarRect{};
    RectF pathBarRect{};
    RectF menuBtnRect{};
    RectF filterBarRect{};
    RectF filterPillRect{};
    RectF bottomRightPillRect{};
    RectF zoomBtnRect{};
    RectF scrollbarRect{};
    RectF scrollThumbRect{};
    float scrollTotalH = 0.0f;
    float tabBarContentStartX = 0.0f;
    std::vector<RectF> tabRects;
    // FilePilot-style smooth gliding active tab highlight & closing tab collapse animation!
    struct ClosingTabGhost {
        float width = 0.0f;
        int beforeIdx = 0;
    };
    std::vector<ClosingTabGhost> closingTabs;
    float activeTabVisualX = -1.0f;
    float activeTabVisualW = 0.0f;

    // Resizable column divider hit lines: (xDip, SortColumn id)
    std::vector<std::pair<float, SortColumn>> colDividers;

    TabState& tab() { return *tabs[activeTab]; }
    const TabState& tab() const { return *tabs[activeTab]; }

    void rebuild_filter(TabState& t);
    void rebuild_tree_flat(TabState& t);
    void clamp_cursor(TabState& t);
    void ensure_cursor_visible(TabState& t, float rowHeight, float viewportH, int gridCols = 1, bool smooth = false);
    std::vector<std::wstring> get_selected_paths(const TabState& t) const;
    const FileEntry* get_cursor_entry(const TabState& t) const;
    void select_single(TabState& t, int rowIdx);
    void toggle_select(TabState& t, int rowIdx);
    void select_range(TabState& t, int toRow);
    void select_all(TabState& t);
};

} // namespace hp
