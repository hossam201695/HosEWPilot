#pragma once
#include "../core/types.h"
#include "../core/config.h"
#include "../core/thread_pool.h"
#include "../fs/dir_engine.h"
#include "../fs/transfer_engine.h"
#include "../fs/shell_interop.h"
#include "../fs/batch_rename.h"
#include "../fs/extra_tools.h"
#include "../fs/media_thumbs.h"
#include "../render/d2d_renderer.h"
#include "pane.h"
#include "quick_look.h"
#include <deque>
#include <unordered_set>

namespace hp {

enum class SplitMode : int { Single = 0, Vertical = 1, Horizontal = 2, ThreeCol = 3, Quad = 4 };
enum class ActivePopover : int { None = 0, ViewZoom = 1, PaneMenu = 2, PathNavigator = 3 };
enum class InspectorTab : int { Preview = 0, Info = 1, Hex = 2, Hash = 3 };
enum class ActiveOverlay : int {
    None = 0,
    CommandPalette = 1,
    QuickGoTo = 2,
    BatchRename = 3,
    Treemap = 4,
    Duplicates = 5,
    FileDiff = 6,
    Settings = 7
};

struct TooltipZone {
    RectF rect;
    std::wstring line1;
    std::wstring line2;
    std::wstring cmd;
    std::wstring hotkey;
};

struct PendingPathNavResult {
    uint64_t gen = 0;
    std::wstring dir;
    std::vector<FileEntry> entries;
};

struct PendingVideoFrame {
    BgraImage frame;
    double curSec = 0.0;
    double durSec = 0.0;
    std::wstring path;
};

struct CommandItem {
    std::wstring id;
    std::wstring title;
    std::wstring hotkey;
    std::function<void()> action;
};

struct GoToEntry {
    std::wstring label;
    std::wstring path;
    std::wstring kind;
};

enum class UndoKind : uint8_t { Rename = 0, CreateDir = 1, Move = 2 };

struct UndoAction {
    UndoKind kind = UndoKind::Rename;
    std::wstring description;
    BatchRenameRecord renameRec; // also stores Move (oldPath -> newPath) pairs
    std::wstring createdDirPath;
};

// Pending worker results passed safely via mutex to UI thread
struct PendingDirResult {
    int paneId = 0;
    int tabIdx = 0;
    std::shared_ptr<DirSnapshot> snap;
    bool isTreeChild = false;
    std::wstring treeParentPath;
    bool isMillerCol = false;
    int millerColIdx = -1;
};

struct PendingThumbResult {
    std::wstring cacheKey;
    BgraImage img;
};

struct PendingSearchBatch {
    int paneId = 0;
    int tabIdx = 0;
    uint64_t gen = 0;
    std::vector<FileEntry> items;
    bool done = false;
};

struct PendingFolderSize {
    int paneId = 0;
    int tabIdx = 0;
    uint64_t gen = 0;
    FolderSizeResult res;
};

struct PendingGitResult {
    int paneId = 0;
    int tabIdx = 0;
    GitRepoStatus status;
};

class App {
public:
    App() = default;
    ~App();

    bool init(HINSTANCE hInst, const std::wstring& initialPath);
    int run();

    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    // Navigation & Pane management
    int visible_pane_count() const {
        if (splitMode_ == SplitMode::Single) return 1;
        if (splitMode_ == SplitMode::ThreeCol) return 3;
        if (splitMode_ == SplitMode::Quad) return 4;
        return 2;
    }
    PaneState& active_pane() { return *panes_[activePane_]; }
    const PaneState& active_pane() const { return *panes_[activePane_]; }
    void init_panes(const std::wstring& initialPath);
    void set_split_mode(SplitMode m);
    void navigate_tab(int paneIdx, int tabIdx, const std::wstring& path, bool pushHistory = true);
    void open_new_tab(int paneIdx, const std::wstring& path);
    void duplicate_current_tab(int paneIdx);
    void close_tab(int paneIdx, int tabIdx);
    void close_other_tabs(int paneIdx, int keepIdx);
    void go_back(int paneIdx);
    void go_forward(int paneIdx);
    void go_up(int paneIdx);
    void refresh_tab(int paneIdx, int tabIdx);
    void refresh_all_visible_panes();
    void activate_cursor_item(int paneIdx);
    void toggle_tree_expand(int paneIdx, int rowIdx, bool forceExpand, bool forceCollapse);
    void sync_miller_columns(int paneIdx, TabState& t);
    void start_recursive_search(int paneIdx);
    void trigger_folder_sizes(int paneIdx, int tabIdx);
    void trigger_git_status(int paneIdx, int tabIdx);
    void sort_pane_by(int paneIdx, SortColumn col);
    void record_recent(const std::wstring& path);
    void toggle_bookmark(const std::wstring& path);

    // File operations & Undo/Redo
    void do_copy(bool isCut);
    void do_paste(int targetPaneIdx = -1);
    void do_trash();
    void do_delete_permanent();
    void do_create_folder();
    void do_start_inline_rename();
    void do_commit_inline_rename();
    void push_undo(UndoAction act);
    void do_undo();
    void do_redo();
    void add_selection_to_shelf();
    void shelf_copy_or_move(bool isMove);

    // Archive, Hash, Diff, Treemap, Duplicates, Settings
    void do_compress_selected_to_zip();
    void do_extract_selected_archive(bool toSubfolder);
    void request_quick_look_hashes();
    void open_treemap();
    void rebuild_treemap_items();
    void open_duplicates_finder();
    void open_file_diff();
    void open_settings();

    // Inspector / Quick Look (0ms LRU cache + neighbor prefetch + LIVE inline video playback + multi-mode tabs!)
    void toggle_inspector();
    void request_quick_look_for_cursor(double videoSeekFrac = -1.0);
    void prefetch_quick_look_neighbors();
    void start_or_toggle_video_playback();
    void stop_video_playback();
    void prewarm_partition_sizes();
    std::shared_ptr<DirSnapshot> dir_cache_get(const std::wstring& path);
    void dir_cache_put(const std::wstring& path, const std::shared_ptr<DirSnapshot>& snap);
    void dir_cache_invalidate(const std::wstring& path);
    void handle_ctrl_wheel_zoom(int paneIdx, int delta);
    int current_zoom_percent(const TabState& t) const;
    std::wstring current_view_tier_label(const TabState& t) const;
    void apply_zoom_percent(int paneIdx, int pct, bool animate = true);
    void cycle_folder_sort_order(int paneIdx);
    void toggle_flatten_subfolders(int paneIdx);
    void toggle_sidebar();

    // Floating Popovers (View/Zoom Slider, Top-Right Options Menu, Zoom-In Path Navigator)
    void open_view_zoom_popover(int paneIdx);
    void open_pane_menu_popover(int paneIdx);
    void open_path_navigator(int paneIdx);
    void close_popover();
    void update_path_nav_from_input(bool forceReload = false);
    void refilter_path_nav();
    void commit_path_nav(bool openInSplit);
    void expand_path_nav_tab();

    // Modals & Overlays
    void build_commands();
    void open_command_palette();
    void open_quick_goto();
    void open_batch_rename();
    void refresh_batch_rename_preview();
    void close_overlay();

    // Async icon/thumb loading (canonical 256px textures + 256px SHIL_JUMBO drive icons + coalesced GPU upload!)
    ID2D1Bitmap1* get_or_request_icon(const FileEntry& e, bool large);
    ID2D1Bitmap1* get_or_request_drive_icon(const std::wstring& rootPath, bool jumbo);
    ID2D1Bitmap1* get_or_request_place_icon(const KnownPlace& pl);
    ID2D1Bitmap1* get_or_request_thumb(const FileEntry& e, const std::shared_ptr<std::atomic<uint64_t>>& tabGen, uint64_t expectedGen, ThreadPool::Priority prio = ThreadPool::Priority::Urgent);
    void notify_thumb_ready_coalesced();
    void drain_worker_queues();

    // Smooth scroll animation helper
    void start_anim_timer();
    void step_smooth_scroll();
    void update_marquee_selection();

    // Toast notification
    void show_toast(const std::wstring& msg, bool isError = false);

    // Input handlers
    void on_char(wchar_t ch);
    void on_keydown(WPARAM vk, LPARAM lp);
    void on_lbutton_down(float mx, float my, WPARAM wp);
    void on_lbutton_up(float mx, float my);
    void on_lbutton_dblclk(float mx, float my);
    void on_mbutton_up(float mx, float my);
    void on_rbutton_up(float mx, float my);
    void on_mouse_move(float mx, float my, WPARAM wp);
    void on_mouse_wheel(float mx, float my, int delta, bool ctrl);

    // Layout & Rendering (app_render.cpp & app_modals.cpp)
    void compute_layout();
    void render();
    void render_sidebar();
    void render_pane(int paneIdx);
    void render_pane_details(int paneIdx, PaneState& pane, TabState& t);
    void render_pane_this_pc_details(int paneIdx, PaneState& pane, TabState& t);
    void render_pane_grid(int paneIdx, PaneState& pane, TabState& t);
    void render_pane_this_pc_grid(int paneIdx, PaneState& pane, TabState& t);
    void render_pane_columns(int paneIdx, PaneState& pane, TabState& t);
    void render_pane_tree(int paneIdx, PaneState& pane, TabState& t);
    void render_pane_floating_pills(int paneIdx, PaneState& pane, TabState& t);
    void render_scrollbar(int paneIdx, PaneState& pane, TabState& t, float totalH);
    void render_popover();
    void render_view_zoom_popover();
    void render_pane_menu_popover();
    void render_path_navigator_popover();
    void render_tooltip();
    void render_inspector();
    void render_shelf_drawer();
    void render_transfer_drawer();
    void render_statusbar();
    void render_overlay();
    void render_treemap_modal();
    void render_duplicates_modal();
    void render_diff_modal();
    void render_settings_modal();
    void render_conflict_modal();

    // Hit-test & column layout helpers
    struct ActiveCol {
        SortColumn col;
        const wchar_t* title;
        float x = 0.0f;
        float w = 0.0f;
        bool rightAlign = false;
    };
    std::vector<ActiveCol> compute_pane_columns(const PaneState& pane) const;
    float* column_width_ptr(SortColumn col);
    int pane_at_point(float mx, float my) const;
    int grid_cols_for_width(float w) const;
    void this_pc_grid_metrics(float areaW, int& outCols, float& outCellW, float& outCellH) const;
    float row_height() const {
        if (cfg_.listDensity == 0) return std::max(22.0f, cfg_.fontSize + 9.0f);
        if (cfg_.listDensity == 2) return std::max(44.0f, cfg_.fontSize + 30.0f);
        return std::max(26.0f, cfg_.fontSize + 14.0f);
    }
    uint64_t compute_hover_hash(float mx, float my) const;
    void invalidate() { if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE); }

    // Clickable hit-rects rebuilt every frame during render
    struct ClickTarget {
        RectF rect;
        std::function<void()> onClick;
    };
    std::vector<ClickTarget> clickTargets_;
    std::vector<TooltipZone> tooltipZones_;
    int hoveredTooltipIdx_ = -1;
    bool tooltipVisible_ = false;
    TooltipZone activeTooltip_{};

    // Floating popovers & smooth animations
    ActivePopover popover_ = ActivePopover::None;
    int popoverPaneIdx_ = 0;
    float popoverAnim_ = 0.0f;
    RectF zoomSliderTrackRect_{};
    bool draggingZoomSlider_ = false;

    // Interactive Zoom-In Path Navigator Popup state
    TextInput pathNavInput_;
    std::wstring pathNavDir_;
    std::vector<FileEntry> pathNavAll_;
    std::vector<size_t> pathNavFiltered_;
    int pathNavCursor_ = 0;
    float pathNavScrollY_ = 0.0f;
    std::shared_ptr<std::atomic<uint64_t>> pathNavGen_ = std::make_shared<std::atomic<uint64_t>>(0);

    // Smooth UI micro-animations (125 Hz, auto-stopping at 0% idle CPU)
    float displaySidebarW_ = 240.0f;
    std::wstring hoveredCardPath_;
    float hoveredCardAnim_ = 0.0f;
    float pathBarHoverAnim_ = 0.0f;

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    bool ready_ = false;
    bool isElevated_ = false;
    AppConfig cfg_;
    D2DRenderer r_;
    std::unique_ptr<ThreadPool> pool_;      // High-priority Dir enum, Shell Icons, Git, Search, Hashes
    std::unique_ptr<ThreadPool> sizePool_;  // Isolated background Folder Size & Partition Pre-Warm pool (never blocks browsing!)
    std::unique_ptr<ThreadPool> mediaPool_; // Dedicated isolated high-concurrency pool for Thumbnails & Quick Look!
    std::unique_ptr<TransferEngine> transfers_;
    ComPtr<FileDropTarget> dropTarget_;
    AudioPreviewPlayer audioPlayer_;
    InlineVideoPlayer videoPlayer_;

    // 64-entry RAM LRU Directory Snapshot Cache (0.0ms Back/Forward/New Tab with ZERO flicker!)
    std::list<std::pair<std::wstring, std::shared_ptr<DirSnapshot>>> dirCacheLru_;
    std::unordered_map<std::wstring, decltype(dirCacheLru_)::iterator> dirCacheMap_;
    static constexpr size_t kMaxDirCache = 64;
    std::shared_ptr<std::atomic<uint64_t>> prewarmGen_ = std::make_shared<std::atomic<uint64_t>>(0);

    // Caches (canonical 256px thumbnails -> zooming NEVER invalidates GPU textures!)
    BitmapCache iconCache_{ 512 };
    BitmapCache thumbCache_{ 2048 };
    std::unordered_set<std::wstring> inFlightBitmaps_;
    std::atomic<bool> thumbNotifyPending_{ false };
    float displayGridThumbSize_ = 116.0f; // smoothly animated toward cfg_.gridThumbSize at 125 Hz!

    // 32-entry RAM Quick Look cache for 0.0ms arrow-key flipping through photos & videos!
    struct CachedQuickLook {
        std::shared_ptr<QuickLookData> data;
        ComPtr<ID2D1Bitmap1> bmp;
    };
    std::list<std::pair<std::wstring, CachedQuickLook>> qlLru_;
    std::unordered_map<std::wstring, decltype(qlLru_)::iterator> qlMap_;
    std::unordered_set<std::wstring> qlPrefetchInFlight_;
    static constexpr size_t kMaxQuickLookCache = 32;

    // Panes & Multi-Split state (up to 4 independent panes!)
    std::unique_ptr<PaneState> panes_[4];
    int activePane_ = 0;
    SplitMode splitMode_ = SplitMode::Single;
    float splitRatioX_ = 0.5f;
    float splitRatioY_ = 0.5f;
    float splitRatio3_ = 0.66f;

    // Sidebar data
    bool showSidebar_ = true;
    TextInput sidebarFilter_;
    float sidebarScrollY_ = 0.0f;
    std::vector<DriveInfo> drives_;
    std::vector<KnownPlace> places_;

    // Right Inspector / Quick Look (Full-Bleed Multi-Mode + Live Video Playback!)
    bool showInspector_ = false;
    InspectorTab inspectorTab_ = InspectorTab::Preview;
    bool inspectorFillMode_ = false;
    bool inspectorExpanded_ = false;
    RectF videoScrubRect_{};
    bool draggingVideoScrub_ = false;
    std::shared_ptr<QuickLookData> quickLook_;
    ComPtr<ID2D1Bitmap1> quickLookBmp_;
    float quickLookScrollY_ = 0.0f;
    uint64_t quickLookGen_ = 0;
    std::shared_ptr<std::atomic<uint64_t>> hashGen_ = std::make_shared<std::atomic<uint64_t>>(0);

    // File Shelf (Arke-style cross-folder staging!)
    bool showShelf_ = false;
    std::vector<std::wstring> shelfPaths_;

    // Transfer drawer
    bool showTransfers_ = false;
    bool conflictApplyAll_ = false;

    // Overlays
    ActiveOverlay overlay_ = ActiveOverlay::None;
    TextInput overlayInput_;
    int overlayCursor_ = 0;
    std::vector<CommandItem> allCommands_;
    std::vector<size_t> filteredCommands_;
    std::vector<GoToEntry> allGoTo_;
    std::vector<size_t> filteredGoTo_;

    // Batch Rename state
    BatchRenameOptions brOpts_;
    TextInput brFind_, brReplace_, brPrefix_, brSuffix_, brTemplate_;
    int brFocusField_ = 0; // 0..4
    std::vector<BatchRenamePreviewItem> brPreview_;
    float brScrollY_ = 0.0f;

    // Full Undo / Redo Stack (Renames, Batch Renames, New Folder, Same-Volume Moves)
    std::vector<UndoAction> undoStack_;
    std::vector<UndoAction> redoStack_;

    // Treemap modal state
    std::wstring treemapPath_;
    std::vector<TreemapItem> treemapItems_;
    RectF treemapArea_{};
    int treemapHoverIdx_ = -1;

    // Duplicate Finder modal state
    std::shared_ptr<std::atomic<uint64_t>> dupGen_ = std::make_shared<std::atomic<uint64_t>>(0);
    bool dupScanning_ = false;
    DuplicateScanResult dupResult_;
    std::unordered_set<std::wstring> dupChecked_;
    float dupScrollY_ = 0.0f;

    // File Diff modal state
    FileDiffResult diffResult_;
    float diffScrollY_ = 0.0f;

    // Settings modal state (0=Appearance, 1=Behavior & Columns, 2=Shortcuts)
    int settingsTab_ = 0;
    float settingsScrollY_ = 0.0f;

    // Mouse / Drag / Scrollbar / Column Resize / Marquee / Tab Reorder / Vim state
    float mouseX_ = -1, mouseY_ = -1;
    bool mouseDown_ = false;
    bool draggingFiles_ = false;
    bool externalDragging_ = false;
    POINT dragStartPt_{};
    int dragPaneIdx_ = -1;
    wchar_t pendingVimKey_ = 0;
    uint64_t pendingVimTime_ = 0;
    int resizingSplitter_ = 0; // 0=none, 1=sidebar, 2=splitX, 3=inspector, 4=splitY, 5=split3
    int resizingColPane_ = -1;
    SortColumn resizingCol_ = SortColumn::Name;
    float colResizeStartX_ = 0.0f;
    float colResizeStartW_ = 0.0f;
    int draggingScrollPane_ = -1;
    float scrollDragGrabOffset_ = 0.0f;
    bool marqueeActive_ = false;
    int marqueePaneIdx_ = -1;
    float marqueeStartX_ = 0.0f, marqueeStartY_ = 0.0f;
    float marqueeCurX_ = 0.0f, marqueeCurY_ = 0.0f;
    bool marqueeAdditive_ = false;
    int dragTabPane_ = -1;
    int dragTabIdx_ = -1;
    float dragTabStartX_ = 0.0f;
    uint64_t lastHoverHash_ = 0;
    bool animTimerActive_ = false;
    uint64_t lastSizeResortTick_ = 0;
    bool pendingSizeResort_[4] = { false, false, false, false };

    // Layout rects
    RectF sidebarRect_{};
    RectF workspaceRect_{};
    RectF inspectorRect_{};
    RectF shelfRect_{};
    RectF transferRect_{};
    RectF statusBarRect_{};

    // Toast notification
    std::wstring toastMsg_;
    bool toastError_ = false;
    uint64_t toastUntil_ = 0;

    // Thread-safe queues from background workers -> UI thread
    std::mutex pendingMu_;
    std::vector<PendingDirResult> pendingDirs_;
    std::vector<PendingThumbResult> pendingThumbs_;
    std::vector<PendingSearchBatch> pendingSearches_;
    std::vector<PendingFolderSize> pendingSizes_;
    std::vector<PendingGitResult> pendingGit_;
    std::optional<FileHashResult> pendingHash_;
    std::optional<DuplicateScanResult> pendingDup_;
    std::optional<ArchiveOpResult> pendingArchiveOp_;
    std::vector<std::shared_ptr<QuickLookData>> pendingQuickLooks_;
    std::vector<std::wstring> pendingWatchedChanges_;
    std::optional<std::vector<DriveInfo>> pendingDrives_;
    std::optional<PendingPathNavResult> pendingPathNav_;
    std::optional<PendingVideoFrame> pendingVideoFrame_;
};

} // namespace hp
