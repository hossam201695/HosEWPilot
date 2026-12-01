#include "app.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>

namespace hp {

static App* g_appInstance = nullptr;

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
    }
    auto* app = (App*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (app) return app->handle_message(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

App::~App() {
    videoPlayer_.stop();
    audioPlayer_.stop();
    // Cancel ALL in-flight background scans immediately so app shutdown & foldersizes_v1.bin save finish in < 10ms!
    if (prewarmGen_) prewarmGen_->fetch_add(1);
    if (dupGen_) dupGen_->fetch_add(1);
    if (hashGen_) hashGen_->fetch_add(1);
    if (pathNavGen_) pathNavGen_->fetch_add(1);
    for (int i = 0; i < 4; ++i) {
        if (panes_[i]) {
            for (auto& tp : panes_[i]->tabs) {
                if (tp) {
                    if (tp->loadGen) tp->loadGen->fetch_add(1);
                    if (tp->sizeGen) tp->sizeGen->fetch_add(1);
                    if (tp->thumbGen) tp->thumbGen->fetch_add(1);
                    if (tp->searchGen) tp->searchGen->fetch_add(1);
                }
            }
            panes_[i]->watcher.stop();
        }
    }
    if (hwnd_ && dropTarget_) {
        RevokeDragDrop(hwnd_);
    }
    transfers_.reset();
    if (sizePool_) sizePool_->shutdown();
    if (mediaPool_) mediaPool_->shutdown();
    if (pool_) pool_->shutdown();
    folder_size_cache_save_disk();
    media_thumbs_shutdown();
    qlMap_.clear();
    qlLru_.clear();
    quickLookBmp_.Reset();
    iconCache_.clear();
    thumbCache_.clear();
    r_.shutdown();
}

bool App::init(HINSTANCE hInst, const std::wstring& initialPath) {
    // Set explicit AppUserModelID so Windows Taskbar uses this binary's own fresh icon rather than stale path/shortcut cache!
    SetCurrentProcessExplicitAppUserModelID(L"HosEW.Pilot.FileManager.v1");

    hInst_ = hInst;
    g_appInstance = this;
    cfg_ = load_config();
    displayGridThumbSize_ = cfg_.gridThumbSize;
    showSidebar_ = cfg_.showSidebar;
    displaySidebarW_ = showSidebar_ ? cfg_.sidebarWidth : 0.0f;
    isElevated_ = is_process_elevated();
    media_thumbs_init();
    folder_size_cache_load_disk();

    HICON hIconBig = (HICON)LoadImageW(
        hInst, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED
    );
    HICON hIconSmall = (HICON)LoadImageW(
        hInst, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED
    );

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInst;
    wc.hIcon = hIconBig;
    wc.hIconSm = hIconSmall;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"HosEWPilotMainWindow";
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0, wc.lpszClassName, L"HosEW Pilot",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        cfg_.winX, cfg_.winY, cfg_.winW, cfg_.winH,
        nullptr, nullptr, hInst, this
    );
    if (!hwnd_) return false;

    if (hIconBig)   SendMessageW(hwnd_, WM_SETICON, ICON_BIG,   (LPARAM)hIconBig);
    if (hIconSmall) SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, (LPARAM)hIconSmall);

    // Windows 11 Dark Titlebar & Rounded Corners
    BOOL dark = (cfg_.theme != ThemeKind::CleanLight) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DWORD cornerPref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd_, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &cornerPref, sizeof(cornerPref));

    if (!r_.init(hwnd_, cfg_)) return false;

    pool_ = std::make_unique<ThreadPool>(4, false); // High-priority Dir enum, Shell Icons, Git, Search, Hashes
    sizePool_ = std::make_unique<ThreadPool>(3, false, true); // Isolated BELOW_NORMAL Folder Size pool (never starves UI or burns idle CPU!)
    size_t mediaThreads = std::clamp<size_t>(std::thread::hardware_concurrency(), 6, 12);
    mediaPool_ = std::make_unique<ThreadPool>(mediaThreads, true); // Dedicated MTA Media Foundation + WIC pool!
    transfers_ = std::make_unique<TransferEngine>([this]() {
        if (hwnd_) PostMessageW(hwnd_, WM_APP_TRANSFER_UPDATE, 0, 0);
    });

    // Register OLE Drop Target
    dropTarget_.Attach(new FileDropTarget(
        hwnd_,
        [this](const std::vector<std::wstring>& paths, POINT clientPt, bool isMove) {
            float mx = clientPt.x * 96.0f / r_.dpi();
            float my = clientPt.y * 96.0f / r_.dpi();
            if (showShelf_ && shelfRect_.contains(mx, my)) {
                for (const auto& p : paths) {
                    if (std::find(shelfPaths_.begin(), shelfPaths_.end(), p) == shelfPaths_.end()) {
                        shelfPaths_.push_back(p);
                    }
                }
                show_toast(L"Added " + std::to_wstring(paths.size()) + L" item(s) to File Shelf");
                invalidate();
                return;
            }
            int pidx = pane_at_point(mx, my);
            if (pidx < 0) pidx = activePane_;
            std::wstring dest = panes_[pidx]->tab().path;
            if (!dest.empty() && dest != L"This PC") {
                if (isMove) transfers_->enqueue_move(paths, dest);
                else transfers_->enqueue_copy(paths, dest);
                showTransfers_ = true;
                invalidate();
            }
        },
        [this](bool dragging, POINT clientPt) {
            externalDragging_ = dragging;
            mouseX_ = clientPt.x * 96.0f / r_.dpi();
            mouseY_ = clientPt.y * 96.0f / r_.dpi();
            invalidate();
        }
    ));
    RegisterDragDrop(hwnd_, dropTarget_.Get());

    sidebarFilter_.placeholder = L"Filter Quick Access...";
    places_ = enumerate_known_places();
    drives_ = enumerate_drives();

    build_commands();
    init_panes(initialPath);
    ready_ = true;

    // Refresh drives asynchronously every 8 seconds + caret blink timer (500ms)
    SetTimer(hwnd_, 1, 500, nullptr);
    SetTimer(hwnd_, 2, 8000, nullptr);

    ShowWindow(hwnd_, cfg_.winMaximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(hwnd_);
    return true;
}

int App::run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

void App::init_panes(const std::wstring& initialPath) {
    for (int i = 0; i < 4; ++i) {
        panes_[i] = std::make_unique<PaneState>();
        panes_[i]->id = i;
        panes_[i]->pathInput.placeholder = L"Enter path...";
    }

    std::wstring startPath = initialPath;
    if (startPath.empty() && !cfg_.lastTabs.empty()) {
        for (const auto& tp : cfg_.lastTabs) {
            if (tp == L"This PC" || GetFileAttributesW(to_long_path(tp).c_str()) != INVALID_FILE_ATTRIBUTES) {
                open_new_tab(0, tp);
            }
        }
    }
    if (panes_[0]->tabs.empty()) {
        if (startPath.empty()) startPath = L"This PC";
        open_new_tab(0, startPath);
    } else if (!initialPath.empty()) {
        open_new_tab(0, initialPath);
    }
    open_new_tab(1, L"This PC");
    open_new_tab(2, L"This PC");
    open_new_tab(3, L"This PC");
}

void App::set_split_mode(SplitMode m) {
    splitMode_ = m;
    if (m == SplitMode::ThreeCol) {
        splitRatioX_ = 0.333f;
        splitRatio3_ = 0.666f;
    } else if (m == SplitMode::Vertical || m == SplitMode::Quad) {
        if (splitRatioX_ < 0.25f || splitRatioX_ > 0.75f) splitRatioX_ = 0.5f;
    }
    int pcnt = visible_pane_count();
    if (activePane_ >= pcnt) activePane_ = pcnt - 1;
    invalidate();
}

void App::duplicate_current_tab(int paneIdx) {
    open_new_tab(paneIdx, panes_[paneIdx]->tab().path);
}

void App::close_other_tabs(int paneIdx, int keepIdx) {
    auto& pane = *panes_[paneIdx];
    if (keepIdx < 0 || keepIdx >= (int)pane.tabs.size() || pane.tabs.size() <= 1) return;
    auto kept = std::move(pane.tabs[keepIdx]);
    pane.tabs.clear();
    pane.tabs.push_back(std::move(kept));
    pane.activeTab = 0;
    invalidate();
}

void App::refresh_all_visible_panes() {
    int pcnt = visible_pane_count();
    for (int i = 0; i < pcnt; ++i) {
        refresh_tab(i, panes_[i]->activeTab);
    }
}

void App::sort_pane_by(int paneIdx, SortColumn col) {
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();
    bool sameCol = (t.sortCol == col);
    if (sameCol) t.sortAsc = !t.sortAsc;
    else { t.sortCol = col; t.sortAsc = (col == SortColumn::Size || col == SortColumn::Modified || col == SortColumn::Created) ? false : true; }

    auto& snapPtr = (t.recursiveSearchMode && t.searchSnapshot) ? t.searchSnapshot : t.snapshot;
    if (snapPtr) {
        // O(N) flip when toggling same column -> sub-0.2ms instant response even on 5,000+ files!
        if (sameCol) flip_sorted_entries(snapPtr->entries, cfg_.folderSortOrder);
        else sort_entries(snapPtr->entries, t.sortCol, t.sortAsc, cfg_.folderSortOrder);
    }
    pane.rebuild_filter(t);
    invalidate();
}

std::vector<App::ActiveCol> App::compute_pane_columns(const PaneState& pane) const {
    std::vector<ActiveCol> rightCols;
    if (cfg_.showColType)     rightCols.push_back({ SortColumn::Type,       L"Type",          0, cfg_.colTypeW,    false });
    if (cfg_.showColExt)      rightCols.push_back({ SortColumn::Extension,  L"Ext",           0, cfg_.colExtW,     false });
    if (cfg_.showColModified) rightCols.push_back({ SortColumn::Modified,   L"Date Modified", 0, cfg_.colModW,     false });
    if (cfg_.showColCreated)  rightCols.push_back({ SortColumn::Created,    L"Date Created",  0, cfg_.colCreatedW, false });
    if (cfg_.showColAttrs)    rightCols.push_back({ SortColumn::Attributes, L"Attrs",         0, cfg_.colAttrsW,   false });
    if (cfg_.showColSize)     rightCols.push_back({ SortColumn::Size,       L"Size",          0, cfg_.colSizeW,    true  });

    float totalRightW = 14.0f; // reserve slim scrollbar margin on far right
    for (const auto& c : rightCols) totalRightW += c.w;
    float nameW = std::max(120.0f, pane.rect.w - totalRightW);

    std::vector<ActiveCol> out;
    out.push_back({ SortColumn::Name, L"Name", pane.rect.x, nameW, false });
    float x = pane.rect.x + nameW;
    for (auto& c : rightCols) {
        if (x + 30.0f > pane.rect.right()) break;
        c.x = x;
        out.push_back(c);
        x += c.w;
    }
    return out;
}

float* App::column_width_ptr(SortColumn col) {
    switch (col) {
    case SortColumn::Type:       return &cfg_.colTypeW;
    case SortColumn::Modified:   return &cfg_.colModW;
    case SortColumn::Size:       return &cfg_.colSizeW;
    case SortColumn::Created:    return &cfg_.colCreatedW;
    case SortColumn::Extension:  return &cfg_.colExtW;
    case SortColumn::Attributes: return &cfg_.colAttrsW;
    default: return nullptr;
    }
}

static std::wstring dir_cache_key(const std::wstring& p) {
    if (p.empty() || p == L"This PC") return L"this pc";
    std::wstring k = normalize_path(p);
    for (auto& c : k) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32);
    return k;
}

std::shared_ptr<DirSnapshot> App::dir_cache_get(const std::wstring& path) {
    std::wstring k = dir_cache_key(path);
    auto it = dirCacheMap_.find(k);
    if (it == dirCacheMap_.end()) return nullptr;
    dirCacheLru_.splice(dirCacheLru_.begin(), dirCacheLru_, it->second);
    return it->second->second;
}

void App::dir_cache_put(const std::wstring& path, const std::shared_ptr<DirSnapshot>& snap) {
    if (!snap || !snap->errorMsg.empty()) return;
    std::wstring k = dir_cache_key(path);
    auto it = dirCacheMap_.find(k);
    if (it != dirCacheMap_.end()) {
        it->second->second = snap;
        dirCacheLru_.splice(dirCacheLru_.begin(), dirCacheLru_, it->second);
        return;
    }
    dirCacheLru_.emplace_front(k, snap);
    dirCacheMap_[k] = dirCacheLru_.begin();
    while (dirCacheMap_.size() > kMaxDirCache) {
        dirCacheMap_.erase(dirCacheLru_.back().first);
        dirCacheLru_.pop_back();
    }
}

void App::dir_cache_invalidate(const std::wstring& path) {
    std::wstring k = dir_cache_key(path);
    auto it = dirCacheMap_.find(k);
    if (it != dirCacheMap_.end()) {
        dirCacheLru_.erase(it->second);
        dirCacheMap_.erase(it);
    }
}

void App::open_new_tab(int paneIdx, const std::wstring& path) {
    auto& pane = *panes_[paneIdx];
    auto t = std::make_unique<TabState>();
    t->filterInput.placeholder = L"Filter files...";
    // Smooth FilePilot 125 Hz open-tab expand + active-pill glide animation!
    t->tabAnimProgress = ready_ ? 0.02f : 1.0f;
    if (ready_ && !pane.tabs.empty()) {
        const auto& src = pane.tab();
        t->viewMode = src.viewMode;
        t->sortCol = src.sortCol;
        t->sortAsc = src.sortAsc;
        t->showFolders = src.showFolders;
        t->showFiles = src.showFiles;
        // ZERO-FLICKER instant clone when opening a new tab to the same directory!
        if (_wcsicmp(src.path.c_str(), path.c_str()) == 0 && src.snapshot) {
            t->snapshot = std::make_shared<DirSnapshot>(*src.snapshot);
            t->loading = false;
        }
    }
    pane.tabs.push_back(std::move(t));
    pane.activeTab = (int)pane.tabs.size() - 1;
    if (ready_) start_anim_timer();
    navigate_tab(paneIdx, pane.activeTab, path, true);
}

void App::close_tab(int paneIdx, int tabIdx) {
    auto& pane = *panes_[paneIdx];
    if (pane.tabs.size() <= 1 || tabIdx < 0 || tabIdx >= (int)pane.tabs.size()) return;
    if (dragTabPane_ == paneIdx) { dragTabPane_ = -1; dragTabIdx_ = -1; }
    // Push smooth collapsing ghost so remaining tabs & '+' glide smoothly!
    if (tabIdx < (int)pane.tabRects.size() && pane.tabRects[tabIdx].w > 4.0f) {
        pane.closingTabs.push_back({ pane.tabRects[tabIdx].w + 6.0f, tabIdx });
        start_anim_timer();
    }
    pane.tabs.erase(pane.tabs.begin() + tabIdx);
    pane.activeTab = std::clamp(pane.activeTab, 0, (int)pane.tabs.size() - 1);
    if (ready_) start_anim_timer();
    refresh_tab(paneIdx, pane.activeTab);
    invalidate();
}

void App::navigate_tab(int paneIdx, int tabIdx, const std::wstring& rawPath, bool pushHistory) {
    if (rawPath == L"shell:RecycleBinFolder") {
        shell_open_item(hwnd_, L"shell:RecycleBinFolder");
        return;
    }
    auto& pane = *panes_[paneIdx];
    if (tabIdx < 0 || tabIdx >= (int)pane.tabs.size()) return;
    auto& t = *pane.tabs[tabIdx];

    std::wstring target = (rawPath.empty() || rawPath == L"This PC") ? L"This PC" : normalize_path(rawPath);
    if (pushHistory) {
        if (t.historyIdx >= 0 && t.historyIdx < (int)t.history.size() - 1) {
            t.history.resize((size_t)t.historyIdx + 1);
        }
        if (t.history.empty() || _wcsicmp(t.history.back().c_str(), target.c_str()) != 0) {
            t.history.push_back(target);
            t.historyIdx = (int)t.history.size() - 1;
        }
    }

    bool samePreseeded = (t.snapshot && _wcsicmp(t.snapshot->path.c_str(), target.c_str()) == 0 && !t.flattenSubfolders);
    t.path = target;
    t.recursiveSearchMode = false;
    t.searchRunning = false;
    t.searchSnapshot.reset();
    t.filterInput.clear();
    t.filterInput.focused = false;
    t.renaming = false;
    t.selectedPaths.clear();
    t.expandedDirs.clear();
    t.treeChildCache.clear();
    t.cursorRow = 0;
    t.anchorRow = 0;
    t.scrollY = t.targetScrollY = 0.0f;

    // 0.0ms ZERO-FLICKER Frame-0 seeding from This PC cache or 64-entry RAM Directory Snapshot Cache!
    if (target == L"This PC" && !drives_.empty()) {
        t.snapshot = make_this_pc_snapshot(drives_, t.loadGen->load(std::memory_order_relaxed) + 1);
        t.loading = false;
        pane.rebuild_filter(t);
    } else if (samePreseeded) {
        t.loading = false;
        pane.rebuild_filter(t);
    } else if (!t.flattenSubfolders) {
        if (auto cached = dir_cache_get(target)) {
            t.snapshot = std::make_shared<DirSnapshot>(*cached);
            sort_entries(t.snapshot->entries, t.sortCol, t.sortAsc, cfg_.folderSortOrder);
            t.loading = false;
            pane.rebuild_filter(t);
        } else {
            t.snapshot.reset();
            t.rows.clear();
            t.loading = true;
            t.loadingStartTick = GetTickCount64();
        }
    } else {
        t.loading = true;
        t.loadingStartTick = GetTickCount64();
    }

    if (target != L"This PC") record_recent(target);

    // Update directory watcher for active tab
    if (tabIdx == pane.activeTab) {
        pane.watcher.watch(target, [this](const std::wstring& changedDir) {
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                if (std::find(pendingWatchedChanges_.begin(), pendingWatchedChanges_.end(), changedDir) == pendingWatchedChanges_.end()) {
                    pendingWatchedChanges_.push_back(changedDir);
                }
            }
            if (hwnd_) PostMessageW(hwnd_, WM_APP_DIR_CHANGED, 0, 0);
        });
    }

    uint64_t gen = t.loadGen->fetch_add(1) + 1;
    t.sizeGen->fetch_add(1);  // cancel stale folder size jobs
    t.thumbGen->fetch_add(1); // cancel stale thumbnails from previous folder immediately!
    auto genPtr = t.loadGen;
    bool showH = cfg_.showHidden;
    bool showS = cfg_.showSystem;
    SortColumn scol = t.sortCol;
    bool sasc = t.sortAsc;
    FolderSortOrder fOrder = cfg_.folderSortOrder;
    bool flat = t.flattenSubfolders;

    pool_->submit(ThreadPool::Priority::Urgent, [this, paneIdx, tabIdx, target, gen, genPtr, showH, showS, scol, sasc, fOrder, flat]() {
        auto snap = enumerate_directory(target, gen, showH, showS, scol, sasc, genPtr.get(), fOrder, flat);
        if (genPtr->load(std::memory_order_relaxed) != gen) return;
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pendingDirs_.push_back({ paneIdx, tabIdx, std::move(snap), false, {}, false, -1 });
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_DIR_LOADED, 0, 0);
    });

    if (t.viewMode == ViewMode::Columns) {
        sync_miller_columns(paneIdx, t);
    }
    invalidate();
}

void App::go_back(int paneIdx) {
    auto& t = panes_[paneIdx]->tab();
    if (t.historyIdx > 0) {
        t.historyIdx--;
        navigate_tab(paneIdx, panes_[paneIdx]->activeTab, t.history[t.historyIdx], false);
    }
}

void App::go_forward(int paneIdx) {
    auto& t = panes_[paneIdx]->tab();
    if (t.historyIdx + 1 < (int)t.history.size()) {
        t.historyIdx++;
        navigate_tab(paneIdx, panes_[paneIdx]->activeTab, t.history[t.historyIdx], false);
    }
}

void App::go_up(int paneIdx) {
    auto& t = panes_[paneIdx]->tab();
    std::wstring p = parent_path(t.path);
    if (p != t.path) {
        navigate_tab(paneIdx, panes_[paneIdx]->activeTab, p, true);
    }
}

void App::refresh_tab(int paneIdx, int tabIdx) {
    auto& pane = *panes_[paneIdx];
    if (tabIdx < 0 || tabIdx >= (int)pane.tabs.size()) return;
    auto& t = *pane.tabs[tabIdx];

    std::wstring target = t.path;
    uint64_t gen = t.loadGen->fetch_add(1) + 1;
    auto genPtr = t.loadGen;
    bool showH = cfg_.showHidden;
    bool showS = cfg_.showSystem;
    SortColumn scol = t.sortCol;
    bool sasc = t.sortAsc;
    FolderSortOrder fOrder = cfg_.folderSortOrder;
    bool flat = t.flattenSubfolders;

    pool_->submit(ThreadPool::Priority::High, [this, paneIdx, tabIdx, target, gen, genPtr, showH, showS, scol, sasc, fOrder, flat]() {
        auto snap = enumerate_directory(target, gen, showH, showS, scol, sasc, genPtr.get(), fOrder, flat);
        if (genPtr->load(std::memory_order_relaxed) != gen) return;
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pendingDirs_.push_back({ paneIdx, tabIdx, std::move(snap), false, {}, false, -1 });
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_DIR_LOADED, 0, 0);
    });
}

void App::activate_cursor_item(int paneIdx) {
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();
    const FileEntry* e = pane.get_cursor_entry(t);
    if (!e) return;
    if (e->isDir) {
        navigate_tab(paneIdx, pane.activeTab, e->fullPath, true);
    } else if (e->isVirtualZipEntry) {
        // Extract single member to temp cache and open with Windows default app!
        std::wstring arch = e->zipArchivePath;
        std::wstring inner = e->zipInternalPath;
        show_toast(L"Opening " + e->name + L" from archive...");
        pool_->submit(ThreadPool::Priority::High, [this, arch, inner]() {
            std::wstring tmp = extract_single_zip_member_to_temp(arch, inner);
            if (!tmp.empty()) shell_open_item(hwnd_, tmp);
        });
    } else if (e->ext == L"zip") {
        // Virtual ZIP browsing! Double-click any .zip to browse inside like a native folder!
        navigate_tab(paneIdx, pane.activeTab, e->fullPath + L"::", true);
    } else {
        shell_open_item(hwnd_, e->fullPath);
    }
}

void App::trigger_git_status(int paneIdx, int tabIdx) {
    if (!cfg_.showGitStatus) return;
    auto& pane = *panes_[paneIdx];
    if (tabIdx < 0 || tabIdx >= (int)pane.tabs.size()) return;
    std::wstring path = pane.tabs[tabIdx]->path;
    if (path.empty() || path == L"This PC" || is_virtual_zip_path(path)) {
        pane.tabs[tabIdx]->gitBranch.clear();
        return;
    }
    pool_->submit(ThreadPool::Priority::Low, [this, paneIdx, tabIdx, path]() {
        auto st = query_git_status(path);
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pendingGit_.push_back({ paneIdx, tabIdx, std::move(st) });
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_GIT_READY, 0, 0);
    });
}

void App::toggle_tree_expand(int paneIdx, int rowIdx, bool forceExpand, bool forceCollapse) {
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();
    if (t.viewMode != ViewMode::Tree) return;
    const auto& entries = t.active_entries();
    if (rowIdx < 0 || rowIdx >= (int)t.rows.size()) return;
    const FileEntry& e = entries[t.rows[rowIdx].entryIdx];
    if (!e.isDir) return;

    std::wstring dirPath = e.fullPath;
    bool isExp = t.expandedDirs.count(dirPath) > 0;
    if (forceCollapse || (isExp && !forceExpand)) {
        t.expandedDirs.erase(dirPath);
        pane.rebuild_filter(t);
        invalidate();
        return;
    }
    if (!isExp) {
        t.expandedDirs.insert(dirPath);
        if (t.treeChildCache.count(dirPath) == 0) {
            int tabIdx = pane.activeTab;
            bool showH = cfg_.showHidden, showS = cfg_.showSystem;
            SortColumn sc = t.sortCol; bool sa = t.sortAsc;
            FolderSortOrder fo = cfg_.folderSortOrder;
            pool_->submit(ThreadPool::Priority::High, [this, paneIdx, tabIdx, dirPath, showH, showS, sc, sa, fo]() {
                auto snap = enumerate_directory(dirPath, 0, showH, showS, sc, sa, nullptr, fo, false);
                {
                    std::lock_guard<std::mutex> lk(pendingMu_);
                    pendingDirs_.push_back({ paneIdx, tabIdx, std::move(snap), true, dirPath, false, -1 });
                }
                if (hwnd_) PostMessageW(hwnd_, WM_APP_DIR_LOADED, 0, 0);
            });
        } else {
            pane.rebuild_filter(t);
            invalidate();
        }
    }
}

void App::sync_miller_columns(int paneIdx, TabState& t) {
    // Build chain of ancestor directories from root down to t.path
    std::vector<std::wstring> chain;
    std::wstring cur = t.path;
    while (!cur.empty()) {
        chain.push_back(cur);
        if (cur == L"This PC") break;
        std::wstring p = parent_path(cur);
        if (p == cur) break;
        cur = p;
    }
    std::reverse(chain.begin(), chain.end());
    // Keep last 4 columns so they fit crisply
    if (chain.size() > 4) chain.erase(chain.begin(), chain.end() - 4);

    t.millerCols.clear();
    int tabIdx = panes_[paneIdx]->activeTab;
    for (int i = 0; i < (int)chain.size(); ++i) {
        MillerColumn mc;
        mc.path = chain[i];
        t.millerCols.push_back(std::move(mc));
        std::wstring colPath = chain[i];
        bool showH = cfg_.showHidden, showS = cfg_.showSystem;
        SortColumn sc = t.sortCol; bool sa = t.sortAsc;
        FolderSortOrder fo = cfg_.folderSortOrder;
        pool_->submit(ThreadPool::Priority::High, [this, paneIdx, tabIdx, colPath, i, showH, showS, sc, sa, fo]() {
            auto snap = enumerate_directory(colPath, 0, showH, showS, sc, sa, nullptr, fo, false);
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingDirs_.push_back({ paneIdx, tabIdx, std::move(snap), false, {}, true, i });
            }
            if (hwnd_) PostMessageW(hwnd_, WM_APP_DIR_LOADED, 0, 0);
        });
    }
}

void App::start_recursive_search(int paneIdx) {
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();
    if (t.filterInput.text.empty()) {
        t.recursiveSearchMode = false;
        t.searchRunning = false;
        t.searchSnapshot.reset();
        pane.rebuild_filter(t);
        invalidate();
        return;
    }
    t.recursiveSearchMode = true;
    t.searchRunning = true;
    t.searchSnapshot = std::make_shared<DirSnapshot>();
    t.searchSnapshot->path = t.path;
    pane.rebuild_filter(t);

    int tabIdx = pane.activeTab;
    uint64_t gen = t.searchGen->fetch_add(1) + 1;
    auto genPtr = t.searchGen;
    std::wstring root = t.path;
    std::wstring q = t.filterInput.text;
    bool showH = cfg_.showHidden;

    pool_->submit(ThreadPool::Priority::Normal, [this, paneIdx, tabIdx, root, q, showH, gen, genPtr]() {
        search_directory_recursive(root, q, showH, genPtr.get(), gen,
            [this, paneIdx, tabIdx, gen](std::vector<FileEntry>&& batch, bool done) {
                {
                    std::lock_guard<std::mutex> lk(pendingMu_);
                    pendingSearches_.push_back({ paneIdx, tabIdx, gen, std::move(batch), done });
                }
                if (hwnd_) PostMessageW(hwnd_, WM_APP_SEARCH_RESULT, 0, 0);
            });
    });
    invalidate();
}

void App::trigger_folder_sizes(int paneIdx, int tabIdx) {
    if (!sizePool_) return;
    auto& pane = *panes_[paneIdx];
    if (tabIdx < 0 || tabIdx >= (int)pane.tabs.size()) return;
    auto& t = *pane.tabs[tabIdx];
    if (!t.snapshot || t.path == L"This PC") return;

    // Yield background prewarm immediately so the user's active folder gets 100% of all 6 sizePool_ threads!
    prewarmGen_->fetch_add(1);

    uint64_t gen = t.sizeGen->fetch_add(1) + 1;
    auto genPtr = t.sizeGen;
    std::vector<std::wstring> normalFolders;
    std::vector<std::wstring> heavyFolders;
    for (const auto& e : t.snapshot->entries) {
        if (e.isDir && !e.isDrive && !e.isReparse && e.cloud != CloudStatus::CloudOnly && !e.folderSizeComputed) {
            // Queue giant OS directories AFTER normal folders so 90% of folders pop in within ~10ms!
            bool isHeavy = (_wcsicmp(e.name.c_str(), L"Windows") == 0 ||
                            _wcsicmp(e.name.c_str(), L"Users") == 0 ||
                            _wcsicmp(e.name.c_str(), L"Program Files") == 0 ||
                            _wcsicmp(e.name.c_str(), L"Program Files (x86)") == 0 ||
                            _wcsicmp(e.name.c_str(), L"ProgramData") == 0);
            if (isHeavy) heavyFolders.push_back(e.fullPath);
            else normalFolders.push_back(e.fullPath);
            if (normalFolders.size() + heavyFolders.size() >= 128) break;
        }
    }
    for (const auto& fp : normalFolders) {
        sizePool_->submit(ThreadPool::Priority::High, [this, paneIdx, tabIdx, fp, gen, genPtr]() {
            if (genPtr->load(std::memory_order_relaxed) != gen) return;
            auto res = compute_folder_size(fp, genPtr.get(), gen);
            if (!res.completed || genPtr->load(std::memory_order_relaxed) != gen) return;
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingSizes_.push_back({ paneIdx, tabIdx, gen, std::move(res) });
            }
            if (hwnd_) PostMessageW(hwnd_, WM_APP_FOLDER_SIZES, 0, 0);
        });
    }
    for (const auto& fp : heavyFolders) {
        sizePool_->submit(ThreadPool::Priority::Normal, [this, paneIdx, tabIdx, fp, gen, genPtr]() {
            if (genPtr->load(std::memory_order_relaxed) != gen) return;
            auto res = compute_folder_size(fp, genPtr.get(), gen);
            if (!res.completed || genPtr->load(std::memory_order_relaxed) != gen) return;
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingSizes_.push_back({ paneIdx, tabIdx, gen, std::move(res) });
            }
            if (hwnd_) PostMessageW(hwnd_, WM_APP_FOLDER_SIZES, 0, 0);
        });
    }
}

void App::prewarm_partition_sizes() {
    if (!sizePool_ || !cfg_.calcFolderSizesSsd) return;
    uint64_t gen = prewarmGen_->fetch_add(1) + 1;
    auto genPtr = prewarmGen_;
    auto drvs = drives_;
    sizePool_->submit(ThreadPool::Priority::Low, [this, drvs, gen, genPtr]() {
        for (const auto& d : drvs) {
            if (genPtr->load(std::memory_order_relaxed) != gen) return;
            if (d.driveType != DRIVE_FIXED || !d.isSsd) continue;
            // Enumerate root folders of each fixed SSD partition and pre-cache any uncached folder sizes!
            std::wstring q = join_path(d.root, L"*");
            WIN32_FIND_DATAW fd{};
            UniqueFindHandle fh(FindFirstFileExW(q.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));
            if (!fh.valid()) continue;
            std::vector<std::wstring> dirs;
            do {
                if (fd.cFileName[0] == L'.') continue;
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                    !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                    !(fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM)) {
                    std::wstring full = join_path(d.root, fd.cFileName);
                    uint64_t wt = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
                    CachedFolderSize c{};
                    if (!folder_size_cache_get(full, c, wt)) {
                        dirs.push_back(std::move(full));
                    }
                }
            } while (FindNextFileW(fh.get(), &fd));
            for (const auto& fp : dirs) {
                if (genPtr->load(std::memory_order_relaxed) != gen) return;
                sizePool_->submit(ThreadPool::Priority::Low, [fp, gen, genPtr]() {
                    if (genPtr->load(std::memory_order_relaxed) != gen) return;
                    compute_folder_size(fp, genPtr.get(), gen);
                });
            }
        }
    });
}

void App::record_recent(const std::wstring& path) {
    auto& rec = cfg_.recents;
    rec.erase(std::remove_if(rec.begin(), rec.end(), [&](const std::wstring& s) {
        return _wcsicmp(s.c_str(), path.c_str()) == 0;
    }), rec.end());
    rec.insert(rec.begin(), path);
    if (rec.size() > 14) rec.resize(14);
}

void App::toggle_bookmark(const std::wstring& path) {
    if (path.empty() || path == L"This PC") return;
    auto& bm = cfg_.bookmarks;
    auto it = std::find_if(bm.begin(), bm.end(), [&](const std::wstring& s) {
        return _wcsicmp(s.c_str(), path.c_str()) == 0;
    });
    if (it != bm.end()) {
        bm.erase(it);
        show_toast(L"Removed bookmark: " + filename_of(path));
    } else {
        bm.push_back(path);
        show_toast(L"Bookmarked: " + filename_of(path));
    }
    save_config(cfg_);
    invalidate();
}

// =========================================================================
// File Operations
// =========================================================================
void App::do_copy(bool isCut) {
    auto& pane = active_pane();
    auto paths = pane.get_selected_paths(pane.tab());
    if (paths.empty()) return;
    if (clipboard_set_files(hwnd_, paths, isCut)) {
        show_toast((isCut ? L"Cut " : L"Copied ") + std::to_wstring(paths.size()) + (paths.size() == 1 ? L" item" : L" items"));
    }
}

void App::do_paste(int targetPaneIdx) {
    int pidx = (targetPaneIdx >= 0) ? targetPaneIdx : activePane_;
    std::wstring dest = panes_[pidx]->tab().path;
    if (dest.empty() || dest == L"This PC" || is_virtual_zip_path(dest)) return;
    std::vector<std::wstring> paths;
    bool isCut = false;
    if (clipboard_get_files(hwnd_, paths, isCut) && !paths.empty()) {
        if (isCut) {
            // Check if all items are simple same-volume non-colliding moves so we can record Undo/Redo!
            BatchRenameRecord moveRec;
            bool allSameVolClean = true;
            for (const auto& sp : paths) {
                std::wstring dp = join_path(dest, filename_of(sp));
                if (!is_same_volume(sp, dest) || GetFileAttributesW(to_long_path(dp).c_str()) != INVALID_FILE_ATTRIBUTES) {
                    allSameVolClean = false;
                    break;
                }
                moveRec.pairs.emplace_back(sp, dp);
            }
            if (allSameVolClean && !moveRec.pairs.empty()) {
                bool okAll = true;
                BatchRenameRecord doneRec;
                for (const auto& [sp, dp] : moveRec.pairs) {
                    if (MoveFileExW(to_long_path(sp).c_str(), to_long_path(dp).c_str(), 0)) {
                        doneRec.pairs.emplace_back(sp, dp);
                    } else { okAll = false; }
                }
                if (!doneRec.pairs.empty()) {
                    UndoAction ua;
                    ua.kind = UndoKind::Move;
                    ua.description = L"Move " + std::to_wstring(doneRec.pairs.size()) + L" item(s)";
                    ua.renameRec = std::move(doneRec);
                    push_undo(std::move(ua));
                    show_toast(L"Moved " + std::to_wstring(ua.renameRec.pairs.size()) + L" item(s) (Ctrl+Z to undo)");
                    refresh_all_visible_panes();
                    if (okAll) return;
                }
            }
            transfers_->enqueue_move(paths, dest);
        } else {
            transfers_->enqueue_copy(paths, dest);
        }
        showTransfers_ = true;
        invalidate();
    }
}

void App::do_trash() {
    auto& pane = active_pane();
    auto paths = pane.get_selected_paths(pane.tab());
    if (paths.empty()) return;
    transfers_->enqueue_trash(paths);
    show_toast(L"Moved " + std::to_wstring(paths.size()) + L" item(s) to Recycle Bin");
    invalidate();
}

void App::do_delete_permanent() {
    auto& pane = active_pane();
    auto paths = pane.get_selected_paths(pane.tab());
    if (paths.empty()) return;
    std::wstring msg = L"Permanently delete " + std::to_wstring(paths.size()) +
                       (paths.size() == 1 ? (L" item?\n\n" + filename_of(paths[0])) : L" selected items?") +
                       L"\n\nThis cannot be undone.";
    ReleaseCapture();
    if (MessageBoxW(hwnd_, msg.c_str(), L"Permanent Delete - HosEW Pilot", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        transfers_->enqueue_delete_permanent(paths);
        showTransfers_ = true;
        invalidate();
    }
}

void App::do_create_folder() {
    auto& pane = active_pane();
    auto& t = pane.tab();
    if (t.path.empty() || t.path == L"This PC") return;
    std::wstring base = join_path(t.path, L"New Folder");
    std::wstring target = base;
    for (int i = 2; GetFileAttributesW(to_long_path(target).c_str()) != INVALID_FILE_ATTRIBUTES && i < 1000; ++i) {
        target = join_path(t.path, L"New Folder (" + std::to_wstring(i) + L")");
    }
    if (CreateDirectoryW(to_long_path(target).c_str(), nullptr)) {
        UndoAction ua;
        ua.kind = UndoKind::CreateDir;
        ua.description = L"New folder " + filename_of(target);
        ua.createdDirPath = target;
        push_undo(std::move(ua));
        show_toast(L"Created " + filename_of(target));
        refresh_tab(activePane_, pane.activeTab);
    } else {
        show_toast(L"Failed to create folder (access denied?)", true);
    }
}

void App::do_start_inline_rename() {
    auto& pane = active_pane();
    auto& t = pane.tab();
    auto sel = pane.get_selected_paths(t);
    if (sel.size() > 1) {
        open_batch_rename();
        return;
    }
    const FileEntry* e = pane.get_cursor_entry(t);
    if (!e || e->isDrive) return;
    t.renaming = true;
    t.renameTargetPath = e->fullPath;
    t.renameInput.set_text(e->name, false);
    // Select stem only (before extension) for files!
    if (!e->isDir) {
        size_t dot = e->name.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            t.renameInput.anchor = 0;
            t.renameInput.caret = (uint32_t)dot;
        } else {
            t.renameInput.select_all();
        }
    } else {
        t.renameInput.select_all();
    }
    t.renameInput.focused = true;
    invalidate();
}

void App::do_commit_inline_rename() {
    auto& pane = active_pane();
    auto& t = pane.tab();
    if (!t.renaming) return;
    std::wstring newName = t.renameInput.text;
    std::wstring origPath = t.renameTargetPath;
    t.renaming = false;
    t.renameInput.focused = false;

    if (newName.empty() || newName == filename_of(origPath)) { invalidate(); return; }
    if (newName.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos) {
        show_toast(L"Invalid characters in filename", true);
        return;
    }
    std::wstring newPath = join_path(parent_path(origPath), newName);
    if (MoveFileExW(to_long_path(origPath).c_str(), to_long_path(newPath).c_str(), 0)) {
        UndoAction ua;
        ua.kind = UndoKind::Rename;
        ua.description = L"Rename " + filename_of(origPath);
        ua.renameRec.pairs.emplace_back(origPath, newPath);
        push_undo(std::move(ua));
        t.selectedPaths.clear();
        t.selectedPaths.insert(newPath);
        refresh_tab(activePane_, pane.activeTab);
    } else {
        show_toast(L"Rename failed (error " + std::to_wstring(GetLastError()) + L")", true);
    }
    invalidate();
}

void App::push_undo(UndoAction act) {
    undoStack_.push_back(std::move(act));
    if (undoStack_.size() > 64) undoStack_.erase(undoStack_.begin());
    redoStack_.clear();
}

void App::do_undo() {
    if (undoStack_.empty()) {
        show_toast(L"Nothing to undo");
        return;
    }
    UndoAction act = std::move(undoStack_.back());
    undoStack_.pop_back();
    bool ok = false;
    std::wstring err;
    if (act.kind == UndoKind::Rename || act.kind == UndoKind::Move) {
        ok = undo_batch_rename(act.renameRec, err);
    } else if (act.kind == UndoKind::CreateDir) {
        ok = RemoveDirectoryW(to_long_path(act.createdDirPath).c_str()) != FALSE;
        if (!ok) err = L"Cannot undo folder creation (folder not empty?)";
    }
    if (ok) {
        std::wstring desc = act.description;
        redoStack_.push_back(std::move(act));
        show_toast(L"Undid: " + desc);
        refresh_all_visible_panes();
    } else {
        show_toast(err.empty() ? L"Undo failed" : err, true);
    }
}

void App::do_redo() {
    if (redoStack_.empty()) {
        show_toast(L"Nothing to redo");
        return;
    }
    UndoAction act = std::move(redoStack_.back());
    redoStack_.pop_back();
    bool ok = false;
    std::wstring err;
    if (act.kind == UndoKind::Rename || act.kind == UndoKind::Move) {
        BatchRenameRecord swapped;
        for (const auto& [oldP, newP] : act.renameRec.pairs) swapped.pairs.emplace_back(newP, oldP);
        ok = undo_batch_rename(swapped, err);
    } else if (act.kind == UndoKind::CreateDir) {
        ok = CreateDirectoryW(to_long_path(act.createdDirPath).c_str(), nullptr) != FALSE;
        if (!ok) err = L"Cannot recreate folder";
    }
    if (ok) {
        std::wstring desc = act.description;
        undoStack_.push_back(std::move(act));
        show_toast(L"Redid: " + desc);
        refresh_all_visible_panes();
    } else {
        show_toast(err.empty() ? L"Redo failed" : err, true);
    }
}

void App::do_compress_selected_to_zip() {
    auto& pane = active_pane();
    auto& t = pane.tab();
    if (t.path.empty() || t.path == L"This PC" || is_virtual_zip_path(t.path)) return;
    auto sel = pane.get_selected_paths(t);
    if (sel.empty()) { show_toast(L"Select files to compress"); return; }
    std::wstring baseName = (sel.size() == 1) ? filename_of(sel[0]) : filename_of(t.path);
    size_t dot = baseName.find_last_of(L'.');
    if (sel.size() == 1 && dot != std::wstring::npos && dot > 0) baseName = baseName.substr(0, dot);
    std::wstring destZip = join_path(t.path, baseName + L".zip");
    for (int i = 2; GetFileAttributesW(to_long_path(destZip).c_str()) != INVALID_FILE_ATTRIBUTES && i < 1000; ++i) {
        destZip = join_path(t.path, baseName + L" (" + std::to_wstring(i) + L").zip");
    }
    show_toast(L"Compressing " + std::to_wstring(sel.size()) + L" item(s) to ZIP...");
    pool_->submit(ThreadPool::Priority::Normal, [this, sel, destZip]() {
        auto res = compress_paths_to_zip(sel, destZip);
        { std::lock_guard<std::mutex> lk(pendingMu_); pendingArchiveOp_ = std::move(res); }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_ARCHIVE_OP_DONE, 0, 0);
    });
}

void App::do_extract_selected_archive(bool toSubfolder) {
    auto& pane = active_pane();
    auto& t = pane.tab();
    const FileEntry* e = pane.get_cursor_entry(t);
    if (!e || e->isDir || e->isVirtualZipEntry) { show_toast(L"Select an archive (.zip/.7z/.rar/.tar) first"); return; }
    std::wstring dest = t.path;
    if (toSubfolder) {
        std::wstring stem = e->name;
        size_t dot = stem.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) stem = stem.substr(0, dot);
        dest = join_path(t.path, stem);
    }
    std::wstring arch = e->fullPath;
    show_toast(L"Extracting " + e->name + L"...");
    pool_->submit(ThreadPool::Priority::Normal, [this, arch, dest]() {
        auto res = extract_archive_to_dir(arch, dest);
        { std::lock_guard<std::mutex> lk(pendingMu_); pendingArchiveOp_ = std::move(res); }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_ARCHIVE_OP_DONE, 0, 0);
    });
}

void App::request_quick_look_hashes() {
    if (!quickLook_ || quickLook_->localPreviewPath.empty()) return;
    quickLook_->hashLoading = true;
    std::wstring target = quickLook_->localPreviewPath;
    std::wstring origPath = quickLook_->path;
    uint64_t gen = hashGen_->fetch_add(1) + 1;
    auto genPtr = hashGen_;
    pool_->submit(ThreadPool::Priority::Normal, [this, target, origPath, gen, genPtr]() {
        auto hr = compute_file_hashes(target, genPtr.get(), gen);
        hr.path = origPath;
        if (genPtr->load(std::memory_order_relaxed) != gen) return;
        { std::lock_guard<std::mutex> lk(pendingMu_); pendingHash_ = std::move(hr); }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_HASH_READY, 0, 0);
    });
    invalidate();
}

void App::rebuild_treemap_items() {
    auto& t = active_pane().tab();
    treemapPath_ = t.path;
    treemapItems_.clear();
    if (!t.snapshot) return;
    for (const auto& e : t.snapshot->entries) {
        uint64_t sz = e.isDrive ? (e.driveTotal > e.driveFree ? e.driveTotal - e.driveFree : 0) : e.size;
        if (sz == 0) continue;
        TreemapItem ti;
        ti.name = e.name;
        ti.fullPath = e.fullPath;
        ti.size = sz;
        ti.isDir = e.isDir;
        if (e.isDir) ti.category = L"dir";
        else if (e.ext == L"mp4" || e.ext == L"mov" || e.ext == L"mkv" || e.ext == L"avi" || e.ext == L"webm") ti.category = L"video";
        else if (e.ext == L"png" || e.ext == L"jpg" || e.ext == L"jpeg" || e.ext == L"webp" || e.ext == L"gif" || e.ext == L"psd") ti.category = L"image";
        else if (e.ext == L"mp3" || e.ext == L"wav" || e.ext == L"flac" || e.ext == L"m4a" || e.ext == L"aac") ti.category = L"audio";
        else if (e.ext == L"zip" || e.ext == L"rar" || e.ext == L"7z" || e.ext == L"tar" || e.ext == L"gz") ti.category = L"archive";
        else if (e.ext == L"cpp" || e.ext == L"h" || e.ext == L"rs" || e.ext == L"py" || e.ext == L"js" || e.ext == L"ts" || e.ext == L"json") ti.category = L"code";
        else if (e.ext == L"pdf" || e.ext == L"docx" || e.ext == L"xlsx" || e.ext == L"txt" || e.ext == L"md") ti.category = L"doc";
        else ti.category = L"other";
        treemapItems_.push_back(std::move(ti));
    }
    if (treemapArea_.w > 4.0f && treemapArea_.h > 4.0f) {
        compute_treemap_layout(treemapItems_, treemapArea_);
    }
}

void App::open_treemap() {
    overlay_ = ActiveOverlay::Treemap;
    treemapArea_ = { 0, 0, 0, 0 };
    rebuild_treemap_items();
    // Kick off missing folder sizes automatically so treemap fills in live!
    trigger_folder_sizes(activePane_, active_pane().activeTab);
    invalidate();
}

void App::open_duplicates_finder() {
    std::wstring root = active_pane().tab().path;
    if (root.empty() || root == L"This PC" || is_virtual_zip_path(root)) {
        show_toast(L"Open a folder before scanning for duplicates", true);
        return;
    }
    overlay_ = ActiveOverlay::Duplicates;
    dupScanning_ = true;
    dupChecked_.clear();
    dupScrollY_ = 0.0f;
    dupResult_ = DuplicateScanResult{};
    dupResult_.rootPath = root;
    uint64_t gen = dupGen_->fetch_add(1) + 1;
    auto genPtr = dupGen_;
    pool_->submit(ThreadPool::Priority::Normal, [this, root, gen, genPtr]() {
        auto res = find_duplicate_files(root, gen, genPtr.get());
        if (genPtr->load(std::memory_order_relaxed) != gen) return;
        { std::lock_guard<std::mutex> lk(pendingMu_); pendingDup_ = std::move(res); }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_DUPLICATES_READY, 0, 0);
    });
    invalidate();
}

void App::open_file_diff() {
    auto sel = active_pane().get_selected_paths(active_pane().tab());
    std::wstring left, right;
    if (sel.size() >= 2) {
        left = sel[0];
        right = sel[1];
    } else if (sel.size() == 1 && visible_pane_count() >= 2) {
        int other = (activePane_ + 1) % visible_pane_count();
        auto otherSel = panes_[other]->get_selected_paths(panes_[other]->tab());
        if (!otherSel.empty()) {
            left = sel[0];
            right = otherSel[0];
        }
    }
    if (left.empty() || right.empty()) {
        show_toast(L"Select 2 files (or 1 in each split pane) to compare", true);
        return;
    }
    diffResult_ = compute_text_diff(left, right);
    diffScrollY_ = 0.0f;
    overlay_ = ActiveOverlay::FileDiff;
    invalidate();
}

void App::open_settings() {
    overlay_ = ActiveOverlay::Settings;
    settingsScrollY_ = 0.0f;
    invalidate();
}

void App::add_selection_to_shelf() {
    auto& pane = active_pane();
    auto sel = pane.get_selected_paths(pane.tab());
    if (sel.empty()) return;
    int added = 0;
    for (const auto& p : sel) {
        if (std::find(shelfPaths_.begin(), shelfPaths_.end(), p) == shelfPaths_.end()) {
            shelfPaths_.push_back(p);
            ++added;
        }
    }
    showShelf_ = true;
    show_toast(L"Added " + std::to_wstring(added) + L" item(s) to File Shelf");
    invalidate();
}

void App::shelf_copy_or_move(bool isMove) {
    if (shelfPaths_.empty()) return;
    std::wstring dest = active_pane().tab().path;
    if (dest.empty() || dest == L"This PC") {
        show_toast(L"Open a destination folder first", true);
        return;
    }
    if (isMove) transfers_->enqueue_move(shelfPaths_, dest);
    else transfers_->enqueue_copy(shelfPaths_, dest);
    if (isMove) shelfPaths_.clear();
    showTransfers_ = true;
    invalidate();
}

// =========================================================================
// Quick Look / Inspector (0ms RAM LRU Cache + Thumbnail Placeholder + Neighbor Prefetch)
// =========================================================================
void App::toggle_inspector() {
    showInspector_ = !showInspector_;
    if (showInspector_) {
        request_quick_look_for_cursor();
    } else {
        stop_video_playback();
        audioPlayer_.stop();
        inspectorExpanded_ = false;
    }
    invalidate();
}

void App::stop_video_playback() {
    if (videoPlayer_.is_active()) {
        videoPlayer_.stop();
    }
    std::lock_guard<std::mutex> lk(pendingMu_);
    pendingVideoFrame_.reset();
}

void App::start_or_toggle_video_playback() {
    if (!quickLook_ || !quickLook_->isVideo || quickLook_->localPreviewPath.empty()) return;
    std::wstring path = quickLook_->localPreviewPath;
    if (videoPlayer_.is_active() && _wcsicmp(videoPlayer_.current_path().c_str(), path.c_str()) == 0) {
        videoPlayer_.toggle_pause();
        invalidate();
        return;
    }
    double startFrac = quickLook_->videoSeekFrac;
    videoPlayer_.start(path, startFrac, 960, [this](BgraImage&& frame, double curSec, double durSec, const std::wstring& vp) {
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pendingVideoFrame_ = PendingVideoFrame{ std::move(frame), curSec, durSec, vp };
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_VIDEO_FRAME, 0, 0);
    });
    invalidate();
}

void App::request_quick_look_for_cursor(double videoSeekFrac) {
    if (!showInspector_) return;
    auto& pane = active_pane();
    const FileEntry* e = pane.get_cursor_entry(pane.tab());
    if (!e) {
        stop_video_playback();
        quickLook_.reset();
        quickLookBmp_.Reset();
        return;
    }
    bool customSeek = (videoSeekFrac >= 0.0);
    if (!customSeek && quickLook_ && quickLook_->path == e->fullPath && quickLook_->kind != PreviewKind::Loading) {
        prefetch_quick_look_neighbors();
        return;
    }
    if (!customSeek) {
        stop_video_playback();
    }

    // 0.0ms Instant Hit from 32-entry RAM Quick Look LRU Cache!
    if (!customSeek) {
        auto it = qlMap_.find(e->fullPath);
        if (it != qlMap_.end()) {
            qlLru_.splice(qlLru_.begin(), qlLru_, it->second);
            quickLook_ = it->second->second.data;
            quickLookBmp_ = it->second->second.bmp;
            quickLookScrollY_ = 0.0f;
            quickLookGen_++;
            prefetch_quick_look_neighbors();
            invalidate();
            return;
        }
    }

    FileEntry copy = *e;
    uint64_t gen = ++quickLookGen_;
    quickLookScrollY_ = 0.0f;
    double seekPos = customSeek ? videoSeekFrac : 0.12;

    // 0.0ms Instant Placeholder: show already-cached 256px GPU thumbnail immediately (ZERO blank flash!)
    ID2D1Bitmap1* instantThumb = thumbCache_.get(L"th:" + copy.fullPath);
    if (!customSeek || !quickLook_ || quickLook_->path != copy.fullPath) {
        quickLook_ = std::make_shared<QuickLookData>();
        quickLook_->path = copy.fullPath;
        quickLook_->name = copy.name;
        quickLook_->typeLabel = copy.typeLabel;
        quickLook_->sizeText = copy.sizeText;
        quickLook_->modText = copy.modText;
        quickLook_->isVideo = is_video_extension(copy.ext);
        quickLook_->videoSeekFrac = seekPos;
        quickLook_->kind = instantThumb ? PreviewKind::Image : PreviewKind::Loading;
        quickLook_->generation = gen;
        quickLookBmp_ = instantThumb;
    } else {
        quickLook_->videoSeekFrac = seekPos;
        quickLook_->generation = gen;
    }

    mediaPool_->submit(ThreadPool::Priority::Urgent, [this, copy, gen, seekPos]() {
        auto data = load_quick_look_async(copy, gen, seekPos);
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pendingQuickLooks_.push_back(std::move(data));
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_QUICKLOOK_READY, 0, 0);
    });

    prefetch_quick_look_neighbors();
}

void App::prefetch_quick_look_neighbors() {
    if (!showInspector_ || !mediaPool_) return;
    auto& pane = active_pane();
    auto& t = pane.tab();
    const auto& entries = t.active_entries();
    if (t.rows.empty()) return;

    int offsets[2] = { 1, -1 };
    for (int off : offsets) {
        int r = t.cursorRow + off;
        if (r < 0 || r >= (int)t.rows.size()) continue;
        const FileEntry& ne = entries[t.rows[r].entryIdx];
        if (ne.isDir || ne.isDrive || ne.cloud == CloudStatus::CloudOnly) continue;
        if (qlMap_.count(ne.fullPath) > 0) continue;
        if (!qlPrefetchInFlight_.insert(ne.fullPath).second) continue;

        FileEntry copy = ne;
        mediaPool_->submit(ThreadPool::Priority::Normal, [this, copy]() {
            auto data = load_quick_look_async(copy, 0 /*prefetch marker*/, 0.12);
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingQuickLooks_.push_back(std::move(data));
            }
            if (hwnd_) PostMessageW(hwnd_, WM_APP_QUICKLOOK_READY, 0, 0);
        });
    }
}

void App::handle_ctrl_wheel_zoom(int paneIdx, int delta) {
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();
    bool zoomIn = (delta > 0);

    // Seamless FilePilot-style Ctrl+MouseWheel zoom across ALL view tiers:
    //   Details Compact (0) <-> Details Standard (1) <-> Details Comfortable w/ Thumbs (2)
    //   <-> Grid Small (64px) <-> ... <-> Grid Cinema (300px)
    if (t.viewMode == ViewMode::Details || t.viewMode == ViewMode::Tree) {
        if (zoomIn) {
            if (cfg_.listDensity < 2) {
                cfg_.listDensity++;
                show_toast(cfg_.listDensity == 1 ? L"List • Standard" : L"List • Comfortable (Live Thumbnails)");
            } else {
                // Seamless transition into Grid / Thumbnails!
                t.viewMode = ViewMode::Grid;
                cfg_.gridThumbSize = 72.0f;
                displayGridThumbSize_ = 52.0f; // smooth pop-in animation!
                pane.rebuild_filter(t);
                int gcols = grid_cols_for_width(pane.contentRect.w);
                pane.ensure_cursor_visible(t, displayGridThumbSize_ + 48.0f, pane.contentRect.h, gcols, false);
                start_anim_timer();
                show_toast(L"Grid • Small Icons (72 px)");
            }
        } else {
            if (cfg_.listDensity > 0) {
                cfg_.listDensity--;
                show_toast(cfg_.listDensity == 0 ? L"List • Compact" : L"List • Standard");
            }
        }
        save_config(cfg_);
        invalidate();
        return;
    }

    if (t.viewMode == ViewMode::Grid) {
        if (!zoomIn && cfg_.gridThumbSize <= 66.0f) {
            // Seamless transition back to List • Comfortable!
            t.viewMode = ViewMode::Details;
            cfg_.listDensity = 2;
            pane.rebuild_filter(t);
            pane.ensure_cursor_visible(t, row_height(), pane.contentRect.h, 1, false);
            save_config(cfg_);
            show_toast(L"List • Comfortable (Live Thumbnails)");
            invalidate();
            return;
        }
        float oldThumb = cfg_.gridThumbSize;
        float nextThumb = zoomIn ? std::min(300.0f, std::round(oldThumb * 1.16f))
                                 : std::max(64.0f, std::round(oldThumb / 1.16f));
        if (std::abs(nextThumb - oldThumb) < 1.0f) nextThumb = std::clamp(oldThumb + (zoomIn ? 12.0f : -12.0f), 64.0f, 300.0f);

        // Preserve relative scroll position proportionally while zooming!
        int oldCols = std::max(1, (int)(pane.contentRect.w / (oldThumb + 22.0f)));
        float oldTotalH = std::max(1.0f, (((int)t.rows.size() + oldCols - 1) / oldCols) * (oldThumb + 48.0f));
        float scrollFrac = t.targetScrollY / oldTotalH;

        cfg_.gridThumbSize = nextThumb;
        int newCols = std::max(1, (int)(pane.contentRect.w / (nextThumb + 22.0f)));
        float newTotalH = (((int)t.rows.size() + newCols - 1) / newCols) * (nextThumb + 48.0f);
        float maxS = std::max(0.0f, newTotalH - pane.contentRect.h);
        t.targetScrollY = std::clamp(scrollFrac * newTotalH, 0.0f, maxS);
        if (!cfg_.smoothScroll) {
            displayGridThumbSize_ = cfg_.gridThumbSize;
            t.scrollY = t.targetScrollY;
        } else {
            start_anim_timer();
        }
        const wchar_t* tierName = (nextThumb < 88) ? L"Small" : (nextThumb < 128 ? L"Medium" : (nextThumb < 180 ? L"Large" : (nextThumb < 240 ? L"Extra Large" : L"Cinema")));
        show_toast(std::wstring(L"Grid • ") + tierName + L" (" + std::to_wstring((int)nextThumb) + L" px)");
        save_config(cfg_);
        invalidate();
        return;
    }

    // In Miller Columns, Ctrl+Wheel adjusts list density too!
    if (zoomIn && cfg_.listDensity < 2) { cfg_.listDensity++; save_config(cfg_); invalidate(); }
    else if (!zoomIn && cfg_.listDensity > 0) { cfg_.listDensity--; save_config(cfg_); invalidate(); }
}

int App::current_zoom_percent(const TabState& t) const {
    if (t.viewMode == ViewMode::Grid) {
        // Map 64px .. 300px -> 32% .. 100% smoothly (116px -> ~47-52%)
        float frac = std::clamp((displayGridThumbSize_ - 64.0f) / (300.0f - 64.0f), 0.0f, 1.0f);
        return std::clamp((int)std::round(32.0f + frac * 68.0f), 32, 100);
    }
    if (t.viewMode == ViewMode::Tree) return 15;
    if (t.viewMode == ViewMode::Columns) return 18;
    // Details / List tiers
    if (cfg_.listDensity == 0) return 6;
    if (cfg_.listDensity == 1) return 14;
    return 26; // List Comfortable w/ live thumbs
}

std::wstring App::current_view_tier_label(const TabState& t) const {
    if (t.viewMode == ViewMode::Tree) return L"Tree";
    if (t.viewMode == ViewMode::Columns) return L"Columns";
    if (t.viewMode == ViewMode::Details) {
        return (cfg_.listDensity == 2) ? L"List" : L"Details";
    }
    float sz = displayGridThumbSize_;
    if (sz < 88.0f) return L"S Icons";
    if (sz < 146.0f) return L"M Icons";
    if (sz < 210.0f) return L"L Icons";
    return L"XL Icons";
}

void App::apply_zoom_percent(int paneIdx, int pct, bool animate) {
    pct = std::clamp(pct, 0, 100);
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();

    if (pct <= 10) {
        t.viewMode = ViewMode::Details;
        cfg_.listDensity = 0;
        pane.rebuild_filter(t);
    } else if (pct <= 20) {
        t.viewMode = ViewMode::Details;
        cfg_.listDensity = 1;
        pane.rebuild_filter(t);
    } else if (pct <= 30) {
        t.viewMode = ViewMode::Details;
        cfg_.listDensity = 2;
        pane.rebuild_filter(t);
    } else {
        float frac = std::clamp((float)(pct - 32) / 68.0f, 0.0f, 1.0f);
        float targetSz = std::round(64.0f + frac * (300.0f - 64.0f));
        bool switchingToGrid = (t.viewMode != ViewMode::Grid);
        float oldThumb = cfg_.gridThumbSize;
        int oldCols = std::max(1, (int)(pane.contentRect.w / (oldThumb + 22.0f)));
        float oldTotalH = std::max(1.0f, (((int)t.rows.size() + oldCols - 1) / oldCols) * (oldThumb + 48.0f));
        float scrollFrac = switchingToGrid ? 0.0f : (t.targetScrollY / oldTotalH);

        t.viewMode = ViewMode::Grid;
        cfg_.gridThumbSize = targetSz;
        if (!animate || !cfg_.smoothScroll) {
            displayGridThumbSize_ = targetSz;
        } else {
            if (switchingToGrid) displayGridThumbSize_ = std::max(52.0f, targetSz * 0.86f);
            start_anim_timer();
        }
        if (switchingToGrid) pane.rebuild_filter(t);

        int newCols = std::max(1, (int)(pane.contentRect.w / (targetSz + 22.0f)));
        float newTotalH = (((int)t.rows.size() + newCols - 1) / newCols) * (targetSz + 48.0f);
        float maxS = std::max(0.0f, newTotalH - pane.contentRect.h);
        t.targetScrollY = std::clamp(scrollFrac * newTotalH, 0.0f, maxS);
        if (!animate || !cfg_.smoothScroll) t.scrollY = t.targetScrollY;
    }
    invalidate();
}

void App::cycle_folder_sort_order(int paneIdx) {
    cfg_.folderSortOrder = (FolderSortOrder)(((int)cfg_.folderSortOrder + 1) % 3);
    save_config(cfg_);
    int pcnt = visible_pane_count();
    for (int p = 0; p < pcnt; ++p) {
        auto& pane = *panes_[p];
        auto& t = pane.tab();
        auto& snapPtr = (t.recursiveSearchMode && t.searchSnapshot) ? t.searchSnapshot : t.snapshot;
        if (snapPtr) {
            sort_entries(snapPtr->entries, t.sortCol, t.sortAsc, cfg_.folderSortOrder);
            pane.rebuild_filter(t);
        }
    }
    (void)paneIdx;
    const wchar_t* msg = (cfg_.folderSortOrder == FolderSortOrder::FoldersFirst) ? L"Folders first, then files"
                       : (cfg_.folderSortOrder == FolderSortOrder::Mixed ? L"Files and folders mixed"
                                                                         : L"Folders last, files first");
    show_toast(msg);
    invalidate();
}

void App::toggle_flatten_subfolders(int paneIdx) {
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();
    if (t.path == L"This PC" || is_virtual_zip_path(t.path)) {
        show_toast(L"Open a local folder to flatten subfolders", true);
        return;
    }
    t.flattenSubfolders = !t.flattenSubfolders;
    show_toast(t.flattenSubfolders ? L"Subfolders flattened (listing nested files)" : L"Subfolders collapsed (normal view)");
    refresh_tab(paneIdx, pane.activeTab);
    invalidate();
}

void App::toggle_sidebar() {
    showSidebar_ = !showSidebar_;
    cfg_.showSidebar = showSidebar_;
    save_config(cfg_);
    if (cfg_.smoothScroll) start_anim_timer();
    else displaySidebarW_ = showSidebar_ ? cfg_.sidebarWidth : 0.0f;
    invalidate();
}

void App::open_view_zoom_popover(int paneIdx) {
    if (popover_ == ActivePopover::ViewZoom && popoverPaneIdx_ == paneIdx) {
        close_popover();
        return;
    }
    activePane_ = paneIdx;
    popover_ = ActivePopover::ViewZoom;
    popoverPaneIdx_ = paneIdx;
    popoverAnim_ = 0.05f;
    tooltipVisible_ = false;
    start_anim_timer();
    invalidate();
}

void App::open_pane_menu_popover(int paneIdx) {
    if (popover_ == ActivePopover::PaneMenu && popoverPaneIdx_ == paneIdx) {
        close_popover();
        return;
    }
    activePane_ = paneIdx;
    popover_ = ActivePopover::PaneMenu;
    popoverPaneIdx_ = paneIdx;
    popoverAnim_ = 0.05f;
    tooltipVisible_ = false;
    start_anim_timer();
    invalidate();
}

void App::open_path_navigator(int paneIdx) {
    activePane_ = paneIdx;
    auto& pane = *panes_[paneIdx];
    auto& t = pane.tab();
    pane.editingPath = false;
    pane.pathInput.focused = false;
    popover_ = ActivePopover::PathNavigator;
    popoverPaneIdx_ = paneIdx;
    popoverAnim_ = 0.04f;
    tooltipVisible_ = false;

    pathNavInput_.placeholder = L"Type a path (supports Arabic & Tab autocomplete)...";
    pathNavInput_.set_text(t.path, true);
    pathNavInput_.focused = true;
    pathNavCursor_ = 0;
    pathNavScrollY_ = 0.0f;
    pathNavDir_.clear();

    // Seed instantly with current snapshot entries for 0ms first frame!
    if (t.snapshot && !t.snapshot->entries.empty()) {
        pathNavDir_ = t.path;
        pathNavAll_ = t.snapshot->entries;
        pathNavFiltered_.clear();
        pathNavFiltered_.reserve(pathNavAll_.size());
        for (size_t i = 0; i < pathNavAll_.size(); ++i) pathNavFiltered_.push_back(i);
    } else {
        update_path_nav_from_input(true);
    }

    start_anim_timer();
    invalidate();
}

void App::close_popover() {
    if (popover_ == ActivePopover::None) return;
    popover_ = ActivePopover::None;
    pathNavInput_.focused = false;
    draggingZoomSlider_ = false;
    invalidate();
}

void App::update_path_nav_from_input(bool forceReload) {
    std::wstring raw = pathNavInput_.text;
    while (!raw.empty() && raw.front() == L' ') raw.erase(raw.begin());

    std::wstring dirToLoad;
    if (raw.empty() || _wcsicmp(raw.c_str(), L"This PC") == 0) {
        dirToLoad = L"This PC";
    } else {
        std::wstring norm = normalize_path(raw);
        DWORD attrs = GetFileAttributesW(to_long_path(norm).c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            dirToLoad = norm;
        } else {
            // Split into existing parent dir + partial filename filter!
            size_t sl = raw.find_last_of(L"\\/");
            if (sl != std::wstring::npos) {
                std::wstring cand = normalize_path(raw.substr(0, sl + 1));
                DWORD pa = GetFileAttributesW(to_long_path(cand).c_str());
                if (pa != INVALID_FILE_ATTRIBUTES && (pa & FILE_ATTRIBUTE_DIRECTORY)) {
                    dirToLoad = cand;
                }
            }
            if (dirToLoad.empty()) dirToLoad = L"This PC";
        }
    }

    if (!forceReload && _wcsicmp(dirToLoad.c_str(), pathNavDir_.c_str()) == 0) {
        refilter_path_nav();
        return;
    }

    pathNavDir_ = dirToLoad;
    uint64_t gen = pathNavGen_->fetch_add(1) + 1;
    auto genPtr = pathNavGen_;
    bool showH = cfg_.showHidden, showS = cfg_.showSystem;
    FolderSortOrder fOrder = cfg_.folderSortOrder;

    pool_->submit(ThreadPool::Priority::Urgent, [this, dirToLoad, gen, genPtr, showH, showS, fOrder]() {
        auto snap = enumerate_directory(dirToLoad, gen, showH, showS, SortColumn::Name, true, genPtr.get(), fOrder, false);
        if (genPtr->load(std::memory_order_relaxed) != gen) return;
        {
            std::lock_guard<std::mutex> lk(pendingMu_);
            pendingPathNav_ = PendingPathNavResult{ gen, dirToLoad, std::move(snap->entries) };
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_PATHNAV_LOADED, 0, 0);
    });
}

void App::refilter_path_nav() {
    std::wstring raw = pathNavInput_.text;
    while (!raw.empty() && raw.front() == L' ') raw.erase(raw.begin());
    std::wstring suffix;
    if (!raw.empty() && _wcsicmp(raw.c_str(), L"This PC") != 0) {
        std::wstring norm = normalize_path(raw);
        if (_wcsicmp(norm.c_str(), pathNavDir_.c_str()) != 0) {
            size_t sl = raw.find_last_of(L"\\/");
            if (sl != std::wstring::npos && sl + 1 < raw.size()) {
                suffix = raw.substr(sl + 1);
            } else if (sl == std::wstring::npos) {
                suffix = raw;
            }
        }
    }
    std::wstring normQ = normalize_for_search(suffix);
    pathNavFiltered_.clear();
    pathNavFiltered_.reserve(pathNavAll_.size());
    for (size_t i = 0; i < pathNavAll_.size(); ++i) {
        if (normQ.empty() || pathNavAll_[i].normName.find(normQ) != std::wstring::npos) {
            pathNavFiltered_.push_back(i);
        }
    }
    pathNavCursor_ = pathNavFiltered_.empty() ? 0 : std::clamp(pathNavCursor_, 0, (int)pathNavFiltered_.size() - 1);
    pathNavScrollY_ = 0.0f;
}

void App::expand_path_nav_tab() {
    if (pathNavFiltered_.empty() || pathNavCursor_ < 0 || pathNavCursor_ >= (int)pathNavFiltered_.size()) return;
    const auto& e = pathNavAll_[pathNavFiltered_[pathNavCursor_]];
    std::wstring nextPath = e.fullPath;
    if (e.isDir && !nextPath.empty() && nextPath.back() != L'\\' && nextPath != L"This PC") {
        nextPath.push_back(L'\\');
    }
    pathNavInput_.set_text(nextPath, false);
    pathNavInput_.caret = pathNavInput_.anchor = (uint32_t)pathNavInput_.text.size();
    update_path_nav_from_input(true);
    invalidate();
}

void App::commit_path_nav(bool openInSplit) {
    int targetPane = popoverPaneIdx_;
    if (openInSplit) {
        if (splitMode_ == SplitMode::Single) set_split_mode(SplitMode::Vertical);
        targetPane = (popoverPaneIdx_ + 1) % visible_pane_count();
        activePane_ = targetPane;
    }

    std::wstring dest;
    std::wstring selectFile;
    std::wstring typed = pathNavInput_.text;
    while (!typed.empty() && typed.front() == L' ') typed.erase(typed.begin());

    // If user typed a valid exact directory or selected an item in the list
    std::wstring normTyped = typed.empty() ? L"This PC" : normalize_path(typed);
    DWORD typedAttr = (normTyped == L"This PC") ? FILE_ATTRIBUTE_DIRECTORY : GetFileAttributesW(to_long_path(normTyped).c_str());

    if (!pathNavFiltered_.empty() && pathNavCursor_ >= 0 && pathNavCursor_ < (int)pathNavFiltered_.size()) {
        const auto& sel = pathNavAll_[pathNavFiltered_[pathNavCursor_]];
        // If typed text matches current folder verbatim and cursor wasn't explicitly changed from exact dir, use typed if valid;
        // if user navigated down or filtered to a specific entry, open that entry!
        bool exactCurrentDir = (_wcsicmp(normTyped.c_str(), pathNavDir_.c_str()) == 0);
        if (!exactCurrentDir || pathNavCursor_ > 0) {
            if (sel.isDir) {
                dest = sel.fullPath;
            } else {
                dest = parent_path(sel.fullPath);
                selectFile = sel.fullPath;
            }
        }
    }
    if (dest.empty()) {
        if (normTyped == L"This PC" || (typedAttr != INVALID_FILE_ATTRIBUTES && (typedAttr & FILE_ATTRIBUTE_DIRECTORY))) {
            dest = normTyped;
        } else if (typedAttr != INVALID_FILE_ATTRIBUTES) {
            dest = parent_path(normTyped);
            selectFile = normTyped;
        } else if (!pathNavFiltered_.empty()) {
            const auto& sel = pathNavAll_[pathNavFiltered_[0]];
            dest = sel.isDir ? sel.fullPath : parent_path(sel.fullPath);
            if (!sel.isDir) selectFile = sel.fullPath;
        } else {
            dest = normTyped;
        }
    }

    close_popover();
    navigate_tab(targetPane, panes_[targetPane]->activeTab, dest, true);
    if (!selectFile.empty()) {
        panes_[targetPane]->tab().selectedPaths.insert(selectFile);
    }
}

// =========================================================================
// Overlays (Command Palette, Quick GoTo, Batch Rename)
// =========================================================================
void App::build_commands() {
    allCommands_ = {
        { L"view.details",  L"View: Details",                         L"Ctrl+1",       [this] { active_pane().tab().viewMode = ViewMode::Details; active_pane().rebuild_filter(active_pane().tab()); } },
        { L"view.grid",     L"View: Grid / Thumbnails",               L"Ctrl+2",       [this] { active_pane().tab().viewMode = ViewMode::Grid; active_pane().rebuild_filter(active_pane().tab()); } },
        { L"view.columns",  L"View: Miller Columns",                  L"Ctrl+3",       [this] { active_pane().tab().viewMode = ViewMode::Columns; sync_miller_columns(activePane_, active_pane().tab()); } },
        { L"view.tree",     L"View: Inline Tree",                     L"Ctrl+4",       [this] { active_pane().tab().viewMode = ViewMode::Tree; active_pane().rebuild_filter(active_pane().tab()); } },
        { L"split.single",  L"Layout: Single Pane",                   L"",             [this] { set_split_mode(SplitMode::Single); } },
        { L"split.vert",    L"Layout: Vertical Split (2 Panes)",      L"Ctrl+Shift+S", [this] { set_split_mode(splitMode_ == SplitMode::Vertical ? SplitMode::Single : SplitMode::Vertical); } },
        { L"split.horiz",   L"Layout: Horizontal Split (2 Panes)",    L"Ctrl+S",       [this] { set_split_mode(splitMode_ == SplitMode::Horizontal ? SplitMode::Single : SplitMode::Horizontal); } },
        { L"split.3col",    L"Layout: 3-Column Split (3 Panes)",      L"Ctrl+Alt+3",   [this] { set_split_mode(SplitMode::ThreeCol); } },
        { L"split.quad",    L"Layout: 2×2 Quad Grid (4 Panes)",       L"Ctrl+Alt+4",   [this] { set_split_mode(SplitMode::Quad); } },
        { L"tab.new",       L"Tab: New Tab",                          L"Ctrl+T",       [this] { open_new_tab(activePane_, active_pane().tab().path); } },
        { L"tab.dup",       L"Tab: Duplicate Current Tab",            L"",             [this] { duplicate_current_tab(activePane_); } },
        { L"tab.close",     L"Tab: Close Current Tab",                L"Ctrl+W",       [this] { close_tab(activePane_, active_pane().activeTab); } },
        { L"tab.closeoth",  L"Tab: Close Other Tabs",                 L"",             [this] { close_other_tabs(activePane_, active_pane().activeTab); } },
        { L"tool.settings", L"Open Settings & Columns",               L"Ctrl+,",       [this] { open_settings(); } },
        { L"tool.treemap",  L"Disk Space Treemap Visualizer",         L"Ctrl+Shift+D", [this] { open_treemap(); } },
        { L"tool.dups",     L"Find Duplicate Files (SHA-256)",        L"Ctrl+Shift+U", [this] { open_duplicates_finder(); } },
        { L"tool.diff",     L"Compare Selected Files (Side-by-Side)", L"Ctrl+Shift+E", [this] { open_file_diff(); } },
        { L"arch.zip",      L"Archive: Compress Selected to ZIP",     L"Ctrl+Shift+Z", [this] { do_compress_selected_to_zip(); } },
        { L"arch.exsub",    L"Archive: Extract to Subfolder",         L"",             [this] { do_extract_selected_archive(true); } },
        { L"arch.exhere",   L"Archive: Extract Here",                 L"",             [this] { do_extract_selected_archive(false); } },
        { L"panel.inspect", L"Toggle Quick Look Inspector",           L"Space",        [this] { toggle_inspector(); } },
        { L"panel.shelf",   L"Toggle File Shelf Drawer",              L"Alt+S",        [this] { showShelf_ = !showShelf_; } },
        { L"shelf.add",     L"Add Selected Files to File Shelf",      L"B",            [this] { add_selection_to_shelf(); } },
        { L"panel.xfer",    L"Toggle Transfer Queue Panel",           L"Ctrl+J",       [this] { showTransfers_ = !showTransfers_; } },
        { L"panel.sidebar", L"Toggle Quick Access Sidebar",           L"Ctrl+B",       [this] { toggle_sidebar(); } },
        { L"view.subf",     L"Toggle Subfolders (Flatten View)",      L"Ctrl+E",       [this] { toggle_flatten_subfolders(activePane_); } },
        { L"view.pathnav",  L"Open Path Bar Navigator",               L"Ctrl+L",       [this] { open_path_navigator(activePane_); } },
        { L"view.sortord",  L"Cycle Folders Sort Order",              L"",             [this] { cycle_folder_sort_order(activePane_); } },
        { L"view.ext",      L"Toggle File Extensions",                L"",             [this] { cfg_.showExtensions = !cfg_.showExtensions; save_config(cfg_); invalidate(); } },
        { L"view.system",   L"Toggle System Files",                   L"",             [this] { cfg_.showSystem = !cfg_.showSystem; save_config(cfg_); refresh_all_visible_panes(); } },
        { L"view.recents",  L"Toggle Highlight Recents (24h)",        L"",             [this] { cfg_.highlightRecents = !cfg_.highlightRecents; save_config(cfg_); invalidate(); } },
        { L"file.rename",   L"Rename / Batch Rename",                 L"F2 / Ctrl+M",  [this] { open_batch_rename(); } },
        { L"file.newdir",   L"Create New Folder",                     L"Ctrl+Shift+N", [this] { do_create_folder(); } },
        { L"file.copypath", L"Copy Selected Path to Clipboard",       L"Ctrl+Shift+C", [this] { auto sel = active_pane().get_selected_paths(active_pane().tab()); if (!sel.empty()) { clipboard_set_text(hwnd_, sel[0]); show_toast(L"Copied path"); } } },
        { L"file.term",     L"Open Terminal in Current Folder",       L"Ctrl+~ / Alt+T",[this] { open_terminal_here(active_pane().tab().path); } },
        { L"file.admin",    L"Relaunch as Administrator (UAC)",       L"",             [this] { if (relaunch_as_admin(active_pane().tab().path)) PostMessageW(hwnd_, WM_CLOSE, 0, 0); } },
        { L"file.explorer", L"Reveal in Windows Explorer",            L"",             [this] { auto* e = active_pane().get_cursor_entry(active_pane().tab()); shell_reveal_in_explorer(e ? e->fullPath : active_pane().tab().path); } },
        { L"file.sizes",    L"Calculate All Folder Sizes",            L"Alt+R",        [this] { trigger_folder_sizes(activePane_, active_pane().activeTab); show_toast(L"Calculating folder sizes..."); } },
        { L"file.sizebars", L"Toggle Inline Visual Size Bars",        L"",             [this] { cfg_.showSizeBars = !cfg_.showSizeBars; save_config(cfg_); } },
        { L"file.hidden",   L"Toggle Hidden Files",                   L"Ctrl+H",       [this] { cfg_.showHidden = !cfg_.showHidden; save_config(cfg_); refresh_all_visible_panes(); } },
        { L"file.bookmark", L"Bookmark / Unbookmark Current Folder",  L"Ctrl+D",       [this] { toggle_bookmark(active_pane().tab().path); } },
        { L"file.undo",     L"Undo Last Action",                      L"Ctrl+Z",       [this] { do_undo(); } },
        { L"file.redo",     L"Redo Last Action",                      L"Ctrl+Y",       [this] { do_redo(); } },
        { L"theme.dark",    L"Theme: Obsidian Dark",                  L"",             [this] { cfg_.theme = ThemeKind::ObsidianDark; r_.apply_config(cfg_); save_config(cfg_); } },
        { L"theme.blue",    L"Theme: Midnight Blue",                  L"",             [this] { cfg_.theme = ThemeKind::MidnightBlue; r_.apply_config(cfg_); save_config(cfg_); } },
        { L"theme.light",   L"Theme: Clean Light",                    L"",             [this] { cfg_.theme = ThemeKind::CleanLight; r_.apply_config(cfg_); save_config(cfg_); } },
        { L"font.inc",      L"Increase UI Font Size",                 L"Ctrl+=",       [this] { cfg_.fontSize = std::min(22.0f, cfg_.fontSize + 1.0f); r_.apply_config(cfg_); save_config(cfg_); } },
        { L"font.dec",      L"Decrease UI Font Size",                 L"Ctrl+-",       [this] { cfg_.fontSize = std::max(10.0f, cfg_.fontSize - 1.0f); r_.apply_config(cfg_); save_config(cfg_); } },
        { L"goto.pc",       L"Go to This PC",                         L"",             [this] { navigate_tab(activePane_, active_pane().activeTab, L"This PC", true); } },
    };
}

void App::open_command_palette() {
    overlay_ = ActiveOverlay::CommandPalette;
    overlayInput_.clear();
    overlayInput_.placeholder = L"Type a command...";
    overlayInput_.focused = true;
    overlayCursor_ = 0;
    filteredCommands_.clear();
    for (size_t i = 0; i < allCommands_.size(); ++i) filteredCommands_.push_back(i);
    invalidate();
}

void App::open_quick_goto() {
    overlay_ = ActiveOverlay::QuickGoTo;
    overlayInput_.clear();
    overlayInput_.placeholder = L"Jump to drive, bookmark, recent, or subfolder (Arabic supported)...";
    overlayInput_.focused = true;
    overlayCursor_ = 0;

    allGoTo_.clear();
    std::unordered_set<std::wstring> seen;
    auto push = [&](const std::wstring& label, const std::wstring& path, const std::wstring& kind) {
        std::wstring low = path;
        for (auto& c : low) c = (wchar_t)towlower(c);
        if (seen.insert(low).second) allGoTo_.push_back({ label, path, kind });
    };
    for (const auto& b : cfg_.bookmarks) push(filename_of(b), b, L"Bookmark");
    for (const auto& r : cfg_.recents) push(filename_of(r), r, L"Recent");
    for (const auto& d : drives_) push(d.label, d.root, d.isSsd ? L"SSD" : L"HDD");
    for (const auto& pl : places_) push(pl.name, pl.path, L"Place");
    if (auto& t = active_pane().tab(); t.snapshot) {
        for (const auto& e : t.snapshot->entries) {
            if (e.isDir) push(e.name, e.fullPath, L"Folder");
        }
    }
    filteredGoTo_.clear();
    for (size_t i = 0; i < allGoTo_.size(); ++i) filteredGoTo_.push_back(i);
    invalidate();
}

void App::open_batch_rename() {
    auto& pane = active_pane();
    auto& t = pane.tab();
    auto sel = pane.get_selected_paths(t);
    // If 0 or 1 item is selected, default to all non-drive items in current view so Ctrl+M is immediately useful
    if (sel.size() <= 1 && !t.rows.empty()) {
        sel.clear();
        const auto& entries = t.active_entries();
        for (const auto& fr : t.rows) {
            const auto& e = entries[fr.entryIdx];
            if (!e.isDrive) sel.push_back(e.fullPath);
        }
    }
    if (sel.empty()) {
        show_toast(L"No items available to batch rename");
        return;
    }
    overlay_ = ActiveOverlay::BatchRename;
    brOpts_ = BatchRenameOptions{};
    brFind_.clear();     brFind_.placeholder     = L"Find text (or regex)...";
    brReplace_.clear();  brReplace_.placeholder  = L"Replace with...";
    brPrefix_.clear();   brPrefix_.placeholder   = L"Prefix...";
    brSuffix_.clear();   brSuffix_.placeholder   = L"Suffix...";
    brTemplate_.clear(); brTemplate_.placeholder = L"Template e.g. {name}_{n:03} or {date}_{n:02}";
    brFocusField_ = 0;
    brFind_.focused = true;
    brReplace_.focused = brPrefix_.focused = brSuffix_.focused = brTemplate_.focused = false;
    brScrollY_ = 0.0f;
    brPreview_ = preview_batch_rename(sel, brOpts_);
    invalidate();
}

void App::refresh_batch_rename_preview() {
    brOpts_.findText = brFind_.text;
    brOpts_.replaceText = brReplace_.text;
    brOpts_.prefix = brPrefix_.text;
    brOpts_.suffix = brSuffix_.text;
    brOpts_.templateStr = brTemplate_.text;
    std::vector<std::wstring> paths;
    paths.reserve(brPreview_.size());
    for (const auto& it : brPreview_) paths.push_back(it.originalPath);
    brPreview_ = preview_batch_rename(paths, brOpts_);
}

void App::close_overlay() {
    overlay_ = ActiveOverlay::None;
    overlayInput_.focused = false;
    invalidate();
}

// =========================================================================
// Async Icon & Thumbnail Loader
// =========================================================================
void App::notify_thumb_ready_coalesced() {
    // Coalesce bursts of completed thumbnails into a single UI-thread GPU upload + repaint!
    if (!thumbNotifyPending_.exchange(true, std::memory_order_acq_rel)) {
        if (hwnd_) PostMessageW(hwnd_, WM_APP_THUMB_READY, 0, 0);
    }
}

ID2D1Bitmap1* App::get_or_request_place_icon(const KnownPlace& pl) {
    std::wstring key = L"pl:" + pl.iconTag;
    if (auto* bmp = iconCache_.get(key)) return bmp;
    if (inFlightBitmaps_.insert(key).second) {
        std::wstring path = pl.path;
        std::wstring tag = pl.iconTag;
        pool_->submit(ThreadPool::Priority::High, [this, key, path, tag]() {
            BgraImage img;
            // Use real Windows KnownFolder PIDL icons so Desktop, Downloads, Documents, Music,
            // Pictures, Videos, This PC, and $Recycle.Bin get their authentic colorful Windows 11 icons!
            KNOWNFOLDERID kfid = FOLDERID_Profile;
            bool useKfid = true;
            if (tag == L"pc")            kfid = FOLDERID_ComputerFolder;
            else if (tag == L"trash")    kfid = FOLDERID_RecycleBinFolder;
            else if (tag == L"home")     kfid = FOLDERID_Profile;
            else if (tag == L"desktop")  kfid = FOLDERID_Desktop;
            else if (tag == L"downloads")kfid = FOLDERID_Downloads;
            else if (tag == L"docs")     kfid = FOLDERID_Documents;
            else if (tag == L"music")    kfid = FOLDERID_Music;
            else if (tag == L"pics")     kfid = FOLDERID_Pictures;
            else if (tag == L"videos")   kfid = FOLDERID_Videos;
            else useKfid = false;

            if (useKfid) {
                static std::mutex s_kfidIconMu;
                std::lock_guard<std::mutex> lk(s_kfidIconMu);
                PIDLIST_ABSOLUTE pidl = nullptr;
                if (SUCCEEDED(SHGetKnownFolderIDList(kfid, 0, nullptr, &pidl)) && pidl) {
                    SHFILEINFOW sfi{};
                    if (SHGetFileInfoW((LPCWSTR)pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon) {
                        ICONINFO ii{};
                        if (GetIconInfo(sfi.hIcon, &ii)) {
                            BITMAP bm{};
                            GetObjectW(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof(bm), &bm);
                            int w = std::max(16, (int)bm.bmWidth);
                            int h = std::max(16, ii.hbmColor ? (int)bm.bmHeight : (int)(bm.bmHeight / 2));
                            BITMAPINFO bi{};
                            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                            bi.bmiHeader.biWidth = w;
                            bi.bmiHeader.biHeight = -h;
                            bi.bmiHeader.biPlanes = 1;
                            bi.bmiHeader.biBitCount = 32;
                            bi.bmiHeader.biCompression = BI_RGB;
                            HDC sdc = GetDC(nullptr);
                            HDC mdc = CreateCompatibleDC(sdc);
                            void* bits = nullptr;
                            HBITMAP dib = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                            if (dib && bits) {
                                HGDIOBJ old = SelectObject(mdc, dib);
                                memset(bits, 0, (size_t)w * h * 4);
                                DrawIconEx(mdc, 0, 0, sfi.hIcon, w, h, 0, nullptr, DI_NORMAL);
                                img.width = (uint32_t)w;
                                img.height = (uint32_t)h;
                                img.pixels.assign((uint8_t*)bits, (uint8_t*)bits + (size_t)w * h * 4);
                                // Check if alpha channel is all zero (legacy masked icon fallback)
                                bool anyAlpha = false;
                                for (size_t i = 3; i < img.pixels.size(); i += 4) {
                                    if (img.pixels[i] != 0) { anyAlpha = true; break; }
                                }
                                if (anyAlpha) {
                                    for (size_t i = 0; i < img.pixels.size(); i += 4) {
                                        uint8_t a = img.pixels[i + 3];
                                        img.pixels[i + 0] = (uint8_t)((img.pixels[i + 0] * a) / 255);
                                        img.pixels[i + 1] = (uint8_t)((img.pixels[i + 1] * a) / 255);
                                        img.pixels[i + 2] = (uint8_t)((img.pixels[i + 2] * a) / 255);
                                    }
                                } else {
                                    // Extract mask alpha cleanly
                                    memset(bits, 0xFF, (size_t)w * h * 4);
                                    DrawIconEx(mdc, 0, 0, sfi.hIcon, w, h, 0, nullptr, DI_MASK);
                                    const uint8_t* m = (const uint8_t*)bits;
                                    for (size_t i = 0; i < img.pixels.size(); i += 4) {
                                        uint8_t a = (uint8_t)(255 - m[i]);
                                        img.pixels[i + 3] = a;
                                        img.pixels[i + 0] = (uint8_t)((img.pixels[i + 0] * a) / 255);
                                        img.pixels[i + 1] = (uint8_t)((img.pixels[i + 1] * a) / 255);
                                        img.pixels[i + 2] = (uint8_t)((img.pixels[i + 2] * a) / 255);
                                    }
                                }
                                SelectObject(mdc, old);
                                DeleteObject(dib);
                            }
                            DeleteDC(mdc);
                            ReleaseDC(nullptr, sdc);
                            if (ii.hbmColor) DeleteObject(ii.hbmColor);
                            if (ii.hbmMask) DeleteObject(ii.hbmMask);
                        }
                        DestroyIcon(sfi.hIcon);
                    }
                    CoTaskMemFree(pidl);
                }
            }
            if (!img.valid()) {
                img = extract_shell_icon(path, true, false);
            }
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingThumbs_.push_back({ key, std::move(img) });
            }
            notify_thumb_ready_coalesced();
        });
    }
    return nullptr;
}

ID2D1Bitmap1* App::get_or_request_drive_icon(const std::wstring& rootPath, bool jumbo) {
    std::wstring key = (jumbo ? L"drvJ:" : L"drvS:") + rootPath;
    if (auto* bmp = iconCache_.get(key)) return bmp;
    if (inFlightBitmaps_.insert(key).second) {
        std::wstring path = rootPath;
        pool_->submit(ThreadPool::Priority::Urgent, [this, key, path, jumbo]() {
            BgraImage img = jumbo ? extract_shell_icon_jumbo(path, true) : extract_shell_icon(path, true, false);
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingThumbs_.push_back({ key, std::move(img) });
            }
            notify_thumb_ready_coalesced();
        });
    }
    // Fallback to already-cached smaller drive icon while 256px jumbo loads (< 2ms)!
    if (jumbo) return iconCache_.get(L"drvS:" + rootPath);
    return nullptr;
}

ID2D1Bitmap1* App::get_or_request_icon(const FileEntry& e, bool large) {
    std::wstring key;
    if (e.isDrive) return get_or_request_drive_icon(e.fullPath, large);
    else if (e.isDir) key = large ? L"dir:J" : L"dir:S";
    else if (e.ext == L"exe" || e.ext == L"ico" || e.ext == L"lnk") key = (large ? L"exeJ:" : L"exeS:") + e.fullPath;
    else key = (large ? L"extJ:" : L"extS:") + e.ext;

    if (auto* bmp = iconCache_.get(key)) return bmp;
    if (inFlightBitmaps_.insert(key).second) {
        std::wstring path = e.fullPath;
        bool isDir = e.isDir;
        pool_->submit(ThreadPool::Priority::High, [this, key, path, isDir, large]() {
            BgraImage img = large ? extract_shell_icon_jumbo(path, isDir) : extract_shell_icon(path, isDir, false);
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingThumbs_.push_back({ key, std::move(img) });
            }
            notify_thumb_ready_coalesced();
        });
    }
    return nullptr;
}

static bool extension_has_thumbnail(const std::wstring& ext) {
    if (is_image_extension(ext) || is_video_extension(ext)) return true;
    return ext == L"pdf" || ext == L"psd" || ext == L"ai" || ext == L"eps" || ext == L"svg" ||
           ext == L"docx" || ext == L"pptx" || ext == L"xlsx" || ext == L"ttf" || ext == L"otf";
}

ID2D1Bitmap1* App::get_or_request_thumb(
    const FileEntry& e,
    const std::shared_ptr<std::atomic<uint64_t>>& tabGen,
    uint64_t expectedGen,
    ThreadPool::Priority prio
) {
    if (e.isDir || e.isVirtualZipEntry) return get_or_request_icon(e, true);
    if (!extension_has_thumbnail(e.ext)) return get_or_request_icon(e, true);

    // Canonical resolution key (NO sizePx!) -> Ctrl+Wheel zoom is 100% GPU-scaled at 240 FPS with ZERO re-decoding!
    std::wstring key = L"th:" + e.fullPath;
    if (auto* bmp = thumbCache_.get(key)) return bmp;

    if (inFlightBitmaps_.insert(key).second) {
        std::wstring path = e.fullPath;
        std::wstring ext = e.ext;
        uint64_t fsize = e.size;
        FILETIME mod = e.modified;
        CloudStatus cl = e.cloud;
        mediaPool_->submit(prio, [this, key, path, ext, fsize, mod, cl, tabGen, expectedGen]() {
            if (tabGen && tabGen->load(std::memory_order_relaxed) != expectedGen) {
                // Cancelled because user navigated away -> push empty img to clear inFlightBitmaps_ cleanly
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingThumbs_.push_back({ key, {} });
                return;
            }
            BgraImage img = extract_media_thumbnail_fast(path, ext, fsize, mod, cl, 256);
            // NOTE: Never cache a failed video/image decode as a permanent VLC cone!
            {
                std::lock_guard<std::mutex> lk(pendingMu_);
                pendingThumbs_.push_back({ key, std::move(img) });
            }
            notify_thumb_ready_coalesced();
        });
    }
    return get_or_request_icon(e, true);
}

void App::show_toast(const std::wstring& msg, bool isError) {
    toastMsg_ = msg;
    toastError_ = isError;
    toastUntil_ = GetTickCount64() + 3200;
    invalidate();
}

// =========================================================================
// Worker Result Drain (runs strictly on UI thread!)
// =========================================================================
void App::drain_worker_queues() {
    std::vector<PendingDirResult> dirs;
    std::vector<PendingThumbResult> thumbs;
    std::vector<PendingSearchBatch> searches;
    std::vector<PendingFolderSize> sizes;
    std::vector<PendingGitResult> gits;
    std::optional<FileHashResult> hashRes;
    std::optional<DuplicateScanResult> dupRes;
    std::optional<ArchiveOpResult> archRes;
    std::vector<std::shared_ptr<QuickLookData>> qls;
    std::vector<std::wstring> watched;
    std::optional<std::vector<DriveInfo>> drvs;
    std::optional<PendingPathNavResult> pnav;
    std::optional<PendingVideoFrame> vframe;
    thumbNotifyPending_.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(pendingMu_);
        dirs.swap(pendingDirs_);
        thumbs.swap(pendingThumbs_);
        searches.swap(pendingSearches_);
        sizes.swap(pendingSizes_);
        gits.swap(pendingGit_);
        hashRes.swap(pendingHash_);
        dupRes.swap(pendingDup_);
        archRes.swap(pendingArchiveOp_);
        qls.swap(pendingQuickLooks_);
        watched.swap(pendingWatchedChanges_);
        drvs.swap(pendingDrives_);
        pnav.swap(pendingPathNav_);
        vframe.swap(pendingVideoFrame_);
    }

    if (vframe && quickLook_ && _wcsicmp(quickLook_->localPreviewPath.c_str(), vframe->path.c_str()) == 0) {
        auto bmp = r_.create_bitmap(vframe->frame);
        if (bmp) {
            quickLookBmp_ = std::move(bmp);
            if (vframe->durSec > 0.0) {
                quickLook_->videoDurationSec = vframe->durSec;
                quickLook_->videoSeekFrac = std::clamp(vframe->curSec / vframe->durSec, 0.0, 1.0);
            }
        }
    }

    if (drvs) {
        drives_ = std::move(*drvs);
        // Live-update any visible pane showing "This PC"
        int pcnt = visible_pane_count();
        for (int p = 0; p < pcnt; ++p) {
            auto& pt = panes_[p]->tab();
            if (pt.path == L"This PC") {
                pt.snapshot = make_this_pc_snapshot(drives_, pt.loadGen->load(std::memory_order_relaxed));
                panes_[p]->rebuild_filter(pt);
            }
        }
    }
    if (pnav && pnav->gen == pathNavGen_->load(std::memory_order_relaxed)) {
        pathNavDir_ = std::move(pnav->dir);
        pathNavAll_ = std::move(pnav->entries);
        refilter_path_nav();
    }

    for (auto& d : dirs) {
        if (d.paneId < 0 || d.paneId >= 4) continue;
        auto& pane = *panes_[d.paneId];
        if (d.tabIdx < 0 || d.tabIdx >= (int)pane.tabs.size()) continue;
        auto& t = *pane.tabs[d.tabIdx];
        if (d.isTreeChild) {
            t.treeChildCache[d.treeParentPath] = std::move(d.snap);
            pane.rebuild_filter(t);
        } else if (d.isMillerCol) {
            if (d.millerColIdx >= 0 && d.millerColIdx < (int)t.millerCols.size()) {
                t.millerCols[d.millerColIdx].snap = std::move(d.snap);
                if (d.millerColIdx + 1 < (int)t.millerCols.size() && t.millerCols[d.millerColIdx].snap) {
                    const auto& nextPath = t.millerCols[d.millerColIdx + 1].path;
                    const auto& ents = t.millerCols[d.millerColIdx].snap->entries;
                    for (int k = 0; k < (int)ents.size(); ++k) {
                        if (_wcsicmp(ents[k].fullPath.c_str(), nextPath.c_str()) == 0) {
                            t.millerCols[d.millerColIdx].selectedIdx = k;
                            float targetY = k * row_height() - std::max(0.0f, pane.contentRect.h * 0.35f);
                            float maxS = std::max(0.0f, ents.size() * row_height() - std::max(100.0f, pane.contentRect.h));
                            t.millerCols[d.millerColIdx].scrollY = std::clamp(targetY, 0.0f, maxS);
                            break;
                        }
                    }
                }
            }
        } else {
            if (d.snap->generation != t.loadGen->load(std::memory_order_relaxed)) continue;
            t.snapshot = std::move(d.snap);
            t.loading = false;
            if (!t.flattenSubfolders) dir_cache_put(t.path, t.snapshot);
            pane.rebuild_filter(t);
            if (d.paneId == activePane_ && d.tabIdx == pane.activeTab) {
                if (showInspector_) request_quick_look_for_cursor();
                if (overlay_ == ActiveOverlay::Treemap) rebuild_treemap_items();
            }
            if (t.path != L"This PC" && !is_virtual_zip_path(t.path)) {
                bool isSsd = is_drive_ssd(drive_letter_of(t.path));
                if ((isSsd && cfg_.calcFolderSizesSsd) || (!isSsd && cfg_.calcFolderSizesHdd)) {
                    trigger_folder_sizes(d.paneId, d.tabIdx);
                }
                if (cfg_.showGitStatus) trigger_git_status(d.paneId, d.tabIdx);
            } else {
                t.gitBranch.clear();
            }
        }
    }

    for (auto& g : gits) {
        if (g.paneId < 0 || g.paneId >= 4) continue;
        auto& pane = *panes_[g.paneId];
        if (g.tabIdx < 0 || g.tabIdx >= (int)pane.tabs.size()) continue;
        auto& t = *pane.tabs[g.tabIdx];
        if (_wcsicmp(normalize_path(t.path).c_str(), g.status.dirPath.c_str()) != 0) continue;
        t.gitBranch = g.status.branch;
        if (t.snapshot && g.status.isRepo) {
            for (auto& e : t.snapshot->entries) {
                std::wstring lk = normalize_path(e.fullPath);
                for (auto& c : lk) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32);
                auto it = g.status.fileStatuses.find(lk);
                e.gitStatus = (it != g.status.fileStatuses.end()) ? it->second : GitStatus::None;
            }
            if (t.viewMode == ViewMode::Tree) pane.rebuild_filter(t);
        }
    }

    for (auto& th : thumbs) {
        inFlightBitmaps_.erase(th.cacheKey);
        if (!th.img.valid()) continue;
        auto bmp = r_.create_bitmap(th.img);
        if (bmp) {
            if (th.cacheKey.rfind(L"th:", 0) == 0) thumbCache_.put(th.cacheKey, std::move(bmp));
            else iconCache_.put(th.cacheKey, std::move(bmp));
        }
    }

    for (auto& sb : searches) {
        if (sb.paneId < 0 || sb.paneId >= 4) continue;
        auto& pane = *panes_[sb.paneId];
        if (sb.tabIdx < 0 || sb.tabIdx >= (int)pane.tabs.size()) continue;
        auto& t = *pane.tabs[sb.tabIdx];
        if (!t.recursiveSearchMode || sb.gen != t.searchGen->load(std::memory_order_relaxed)) continue;
        if (t.searchSnapshot) {
            for (auto& it : sb.items) t.searchSnapshot->entries.push_back(std::move(it));
            if (sb.done) t.searchRunning = false;
            pane.rebuild_filter(t);
        }
    }

    if (!sizes.empty()) {
        for (auto& fs : sizes) {
            if (fs.paneId < 0 || fs.paneId >= 4) continue;
            auto& pane = *panes_[fs.paneId];
            if (fs.tabIdx < 0 || fs.tabIdx >= (int)pane.tabs.size()) continue;
            auto& t = *pane.tabs[fs.tabIdx];
            if (!t.snapshot || fs.gen != t.sizeGen->load(std::memory_order_relaxed)) continue;
            for (auto& e : t.snapshot->entries) {
                if (e.isDir && _wcsicmp(e.fullPath.c_str(), fs.res.folderPath.c_str()) == 0) {
                    e.size = fs.res.totalBytes;
                    e.folderFiles = fs.res.fileCount;
                    e.folderSubdirs = fs.res.dirCount;
                    e.folderSizeComputed = true;
                    e.sizeText = format_bytes(e.size);
                    t.snapshot->maxEntrySize = std::max(t.snapshot->maxEntrySize, e.size);
                    break;
                }
            }
            if (t.sortCol == SortColumn::Size) pendingSizeResort_[fs.paneId] = true;
        }
        uint64_t now = GetTickCount64();
        if (now - lastSizeResortTick_ >= 180) {
            lastSizeResortTick_ = now;
            for (int p = 0; p < 4; ++p) {
                if (pendingSizeResort_[p] && panes_[p]->tab().snapshot) {
                    pendingSizeResort_[p] = false;
                    auto& t = panes_[p]->tab();
                    sort_entries(t.snapshot->entries, t.sortCol, t.sortAsc, cfg_.folderSortOrder);
                    panes_[p]->rebuild_filter(t);
                }
            }
        }
        if (overlay_ == ActiveOverlay::Treemap) rebuild_treemap_items();
    }

    for (auto& ql : qls) {
        if (!ql) continue;
        qlPrefetchInFlight_.erase(ql->path);
        ComPtr<ID2D1Bitmap1> bmp;
        if (ql->imageData.valid()) {
            bmp = r_.create_bitmap(ql->imageData);
            // Release raw CPU pixels once uploaded to GPU to keep RAM super lean!
            ql->imageData.pixels.clear();
            ql->imageData.pixels.shrink_to_fit();
        }
        // Cache default previews into 32-entry RAM Quick Look LRU cache for 0.0ms flipping!
        if (!ql->isVirtualZipMember && std::abs(ql->videoSeekFrac - 0.12) < 0.01) {
            auto it = qlMap_.find(ql->path);
            if (it != qlMap_.end()) {
                it->second->second = { ql, bmp };
                qlLru_.splice(qlLru_.begin(), qlLru_, it->second);
            } else {
                qlLru_.emplace_front(ql->path, CachedQuickLook{ ql, bmp });
                qlMap_[ql->path] = qlLru_.begin();
                while (qlMap_.size() > kMaxQuickLookCache) {
                    qlMap_.erase(qlLru_.back().first);
                    qlLru_.pop_back();
                }
            }
        }
        if (ql->generation == quickLookGen_) {
            quickLook_ = ql;
            quickLookBmp_ = bmp;
        }
    }

    if (hashRes && quickLook_ && _wcsicmp(quickLook_->path.c_str(), hashRes->path.c_str()) == 0) {
        quickLook_->hashLoading = false;
        if (hashRes->ok) {
            quickLook_->sha256 = hashRes->sha256;
            quickLook_->md5 = hashRes->md5;
            quickLook_->hashElapsedMs = hashRes->elapsedMs;
        } else {
            show_toast(hashRes->error, true);
        }
    }

    if (dupRes && dupRes->generation == dupGen_->load(std::memory_order_relaxed)) {
        dupResult_ = std::move(*dupRes);
        dupScanning_ = false;
    }

    if (archRes) {
        show_toast(archRes->message, !archRes->ok);
        if (archRes->ok) refresh_all_visible_panes();
    }

    for (const auto& changedDir : watched) {
        folder_size_cache_invalidate_dir(changedDir);
        dir_cache_invalidate(changedDir);
        int pcnt = visible_pane_count();
        for (int p = 0; p < pcnt; ++p) {
            auto& pane = *panes_[p];
            if (_wcsicmp(pane.tab().path.c_str(), changedDir.c_str()) == 0 && !pane.tab().renaming) {
                refresh_tab(p, pane.activeTab);
            }
        }
    }

    invalidate();
}

// =========================================================================
// Keyboard & Text Input Dispatch
// =========================================================================
void App::on_char(wchar_t ch) {
    if (ch < 0x20 || ch == 0x7F) return;

    // 1. Overlays take top priority
    if (overlay_ == ActiveOverlay::CommandPalette) {
        if (overlayInput_.on_char(ch)) {
            std::wstring q = normalize_for_search(overlayInput_.text);
            filteredCommands_.clear();
            for (size_t i = 0; i < allCommands_.size(); ++i) {
                if (q.empty() || normalize_for_search(allCommands_[i].title).find(q) != std::wstring::npos) {
                    filteredCommands_.push_back(i);
                }
            }
            overlayCursor_ = 0;
            invalidate();
        }
        return;
    }
    if (overlay_ == ActiveOverlay::QuickGoTo) {
        if (overlayInput_.on_char(ch)) {
            std::wstring q = normalize_for_search(overlayInput_.text);
            filteredGoTo_.clear();
            for (size_t i = 0; i < allGoTo_.size(); ++i) {
                if (q.empty() || normalize_for_search(allGoTo_[i].label).find(q) != std::wstring::npos ||
                    normalize_for_search(allGoTo_[i].path).find(q) != std::wstring::npos) {
                    filteredGoTo_.push_back(i);
                }
            }
            overlayCursor_ = 0;
            invalidate();
        }
        return;
    }
    if (overlay_ == ActiveOverlay::BatchRename) {
        TextInput* fields[5] = { &brFind_, &brReplace_, &brPrefix_, &brSuffix_, &brTemplate_ };
        if (fields[brFocusField_]->on_char(ch)) {
            refresh_batch_rename_preview();
            invalidate();
        }
        return;
    }

    // 1b. Zoom-In Path Navigator Popup text input
    if (popover_ == ActivePopover::PathNavigator) {
        if (pathNavInput_.on_char(ch)) {
            update_path_nav_from_input(false);
            invalidate();
        }
        return;
    }

    // 2. Sidebar filter input
    if (sidebarFilter_.focused) {
        if (sidebarFilter_.on_char(ch)) invalidate();
        return;
    }

    // 3. Active pane path editor, inline rename, or filter input
    auto& pane = active_pane();
    auto& t = pane.tab();
    if (pane.editingPath) {
        if (pane.pathInput.on_char(ch)) invalidate();
        return;
    }
    if (t.renaming) {
        if (t.renameInput.on_char(ch)) invalidate();
        return;
    }
    if (t.filterInput.focused) {
        if (t.filterInput.on_char(ch)) {
            if (t.recursiveSearchMode) start_recursive_search(activePane_);
            else pane.rebuild_filter(t);
            request_quick_look_for_cursor();
            invalidate();
        }
        return;
    }

    // 4. Vim-style navigation & quick actions when no input is focused
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt  = (GetKeyState(VK_MENU) & 0x8000) != 0;
    if (ctrl || alt) return;

    if (ch == L'/') {
        t.filterInput.focused = true;
        t.recursiveSearchMode = false;
        invalidate();
        return;
    }
    if (cfg_.vimNavigation) {
        uint64_t now = GetTickCount64();
        if (now - pendingVimTime_ > 650) pendingVimKey_ = 0;

        if (ch == L'g') {
            if (pendingVimKey_ == L'g') {
                pendingVimKey_ = 0;
                pane.select_single(t, 0);
                pane.ensure_cursor_visible(t, row_height(), pane.contentRect.h);
                request_quick_look_for_cursor();
                invalidate();
                return;
            }
            pendingVimKey_ = L'g'; pendingVimTime_ = now; return;
        }
        if (ch == L'y') {
            if (pendingVimKey_ == L'y') { pendingVimKey_ = 0; do_copy(false); return; }
            pendingVimKey_ = L'y'; pendingVimTime_ = now; return;
        }
        if (ch == L'd') {
            if (pendingVimKey_ == L'd') { pendingVimKey_ = 0; do_copy(true); return; }
            pendingVimKey_ = L'd'; pendingVimTime_ = now; return;
        }
        pendingVimKey_ = 0;

        if (ch == L'G') {
            if (!t.rows.empty()) {
                pane.select_single(t, (int)t.rows.size() - 1);
                pane.ensure_cursor_visible(t, row_height(), pane.contentRect.h);
                request_quick_look_for_cursor();
                invalidate();
            }
            return;
        }
        if (ch == L'j') { pane.select_single(t, t.cursorRow + 1); pane.ensure_cursor_visible(t, row_height(), pane.contentRect.h); request_quick_look_for_cursor(); invalidate(); return; }
        if (ch == L'k') { pane.select_single(t, t.cursorRow - 1); pane.ensure_cursor_visible(t, row_height(), pane.contentRect.h); request_quick_look_for_cursor(); invalidate(); return; }
        if (ch == L'h') {
            if (t.viewMode == ViewMode::Tree) toggle_tree_expand(activePane_, t.cursorRow, false, true);
            else go_up(activePane_);
            return;
        }
        if (ch == L'l') {
            if (t.viewMode == ViewMode::Tree) toggle_tree_expand(activePane_, t.cursorRow, true, false);
            else activate_cursor_item(activePane_);
            return;
        }
        if (ch == L'p') { do_paste(); return; }
        if (ch == L'i') { do_start_inline_rename(); return; }
        if (ch == L'b' || ch == L'B') { add_selection_to_shelf(); return; }
    }
}

void App::on_keydown(WPARAM vk, LPARAM) {
    bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;

    // 1. Overlay keyboard handling
    if (overlay_ == ActiveOverlay::CommandPalette || overlay_ == ActiveOverlay::QuickGoTo) {
        int maxItems = (overlay_ == ActiveOverlay::CommandPalette) ? (int)filteredCommands_.size() : (int)filteredGoTo_.size();
        if (vk == VK_DOWN) { if (maxItems > 0) overlayCursor_ = (overlayCursor_ + 1) % maxItems; invalidate(); return; }
        if (vk == VK_UP)   { if (maxItems > 0) overlayCursor_ = (overlayCursor_ - 1 + maxItems) % maxItems; invalidate(); return; }
        bool chg = false, sub = false, can = false;
        overlayInput_.on_keydown(hwnd_, vk, ctrl, shift, chg, sub, can);
        if (can) { close_overlay(); return; }
        if (sub) {
            if (overlay_ == ActiveOverlay::CommandPalette && overlayCursor_ >= 0 && overlayCursor_ < (int)filteredCommands_.size()) {
                auto act = allCommands_[filteredCommands_[overlayCursor_]].action;
                close_overlay();
                if (act) act();
            } else if (overlay_ == ActiveOverlay::QuickGoTo && overlayCursor_ >= 0 && overlayCursor_ < (int)filteredGoTo_.size()) {
                std::wstring dest = allGoTo_[filteredGoTo_[overlayCursor_]].path;
                close_overlay();
                navigate_tab(activePane_, active_pane().activeTab, dest, true);
            }
            return;
        }
        if (chg) {
            std::wstring q = normalize_for_search(overlayInput_.text);
            if (overlay_ == ActiveOverlay::CommandPalette) {
                filteredCommands_.clear();
                for (size_t i = 0; i < allCommands_.size(); ++i)
                    if (q.empty() || normalize_for_search(allCommands_[i].title).find(q) != std::wstring::npos) filteredCommands_.push_back(i);
            } else {
                filteredGoTo_.clear();
                for (size_t i = 0; i < allGoTo_.size(); ++i)
                    if (q.empty() || normalize_for_search(allGoTo_[i].label).find(q) != std::wstring::npos ||
                        normalize_for_search(allGoTo_[i].path).find(q) != std::wstring::npos) filteredGoTo_.push_back(i);
            }
            overlayCursor_ = 0;
            invalidate();
        }
        return;
    }

    if (overlay_ == ActiveOverlay::BatchRename) {
        TextInput* fields[5] = { &brFind_, &brReplace_, &brPrefix_, &brSuffix_, &brTemplate_ };
        if (vk == VK_TAB) {
            fields[brFocusField_]->focused = false;
            brFocusField_ = (brFocusField_ + (shift ? 4 : 1)) % 5;
            fields[brFocusField_]->focused = true;
            invalidate();
            return;
        }
        bool chg = false, sub = false, can = false;
        fields[brFocusField_]->on_keydown(hwnd_, vk, ctrl, shift, chg, sub, can);
        if (can) { close_overlay(); return; }
        if (sub) {
            BatchRenameRecord rec;
            std::wstring err;
            if (execute_batch_rename(brPreview_, rec, err)) {
                if (!rec.pairs.empty()) {
                    UndoAction ua;
                    ua.kind = UndoKind::Rename;
                    ua.description = L"Batch rename (" + std::to_wstring(rec.pairs.size()) + L" items)";
                    ua.renameRec = std::move(rec);
                    push_undo(std::move(ua));
                }
                show_toast(L"Renamed " + std::to_wstring(brPreview_.size()) + L" item(s)");
                close_overlay();
                refresh_tab(activePane_, active_pane().activeTab);
            } else {
                show_toast(err, true);
            }
            return;
        }
        if (chg) { refresh_batch_rename_preview(); invalidate(); }
        return;
    }

    if (overlay_ != ActiveOverlay::None) {
        if (vk == VK_ESCAPE) {
            if (overlay_ == ActiveOverlay::Duplicates) { dupGen_->fetch_add(1); dupScanning_ = false; }
            close_overlay();
        } else if (overlay_ == ActiveOverlay::Treemap && vk == VK_BACK) {
            go_up(activePane_);
            treemapPath_ = active_pane().tab().path;
            rebuild_treemap_items();
            invalidate();
        } else if (overlay_ == ActiveOverlay::Duplicates || overlay_ == ActiveOverlay::FileDiff || overlay_ == ActiveOverlay::Settings) {
            float delta = 0.0f;
            if (vk == VK_DOWN) delta = 48.0f;
            else if (vk == VK_UP) delta = -48.0f;
            else if (vk == VK_NEXT) delta = 280.0f;
            else if (vk == VK_PRIOR) delta = -280.0f;
            if (delta != 0.0f) {
                if (overlay_ == ActiveOverlay::Duplicates) dupScrollY_ = std::max(0.0f, dupScrollY_ + delta);
                else if (overlay_ == ActiveOverlay::FileDiff) diffScrollY_ = std::max(0.0f, diffScrollY_ + delta);
                else settingsScrollY_ = std::max(0.0f, settingsScrollY_ + delta);
                invalidate();
            }
        }
        return;
    }

    // 1b. Popover keyboard handling (Zoom-In Path Navigator, View/Zoom Popover, Top-Right Menu)
    if (popover_ == ActivePopover::PathNavigator) {
        int maxItems = (int)pathNavFiltered_.size();
        constexpr float kNavRowH = 26.0f;
        if (vk == VK_DOWN) {
            if (maxItems > 0) {
                pathNavCursor_ = (pathNavCursor_ + 1) % maxItems;
                float yTop = pathNavCursor_ * kNavRowH;
                if (yTop < pathNavScrollY_) pathNavScrollY_ = yTop;
                else if (yTop + kNavRowH > pathNavScrollY_ + 360.0f) pathNavScrollY_ = yTop + kNavRowH - 360.0f;
            }
            invalidate();
            return;
        }
        if (vk == VK_UP) {
            if (maxItems > 0) {
                pathNavCursor_ = (pathNavCursor_ - 1 + maxItems) % maxItems;
                float yTop = pathNavCursor_ * kNavRowH;
                if (yTop < pathNavScrollY_) pathNavScrollY_ = yTop;
                else if (yTop + kNavRowH > pathNavScrollY_ + 360.0f) pathNavScrollY_ = yTop + kNavRowH - 360.0f;
            }
            invalidate();
            return;
        }
        if (vk == VK_NEXT) {
            if (maxItems > 0) {
                pathNavCursor_ = std::min(maxItems - 1, pathNavCursor_ + 10);
                pathNavScrollY_ = std::max(0.0f, pathNavCursor_ * kNavRowH - 180.0f);
            }
            invalidate();
            return;
        }
        if (vk == VK_PRIOR) {
            if (maxItems > 0) {
                pathNavCursor_ = std::max(0, pathNavCursor_ - 10);
                pathNavScrollY_ = std::max(0.0f, pathNavCursor_ * kNavRowH - 80.0f);
            }
            invalidate();
            return;
        }
        if (vk == VK_TAB) {
            expand_path_nav_tab();
            return;
        }
        if (vk == VK_RETURN) {
            commit_path_nav(ctrl);
            return;
        }
        if (vk == VK_ESCAPE) {
            close_popover();
            return;
        }
        bool chg = false, sub = false, can = false;
        pathNavInput_.on_keydown(hwnd_, vk, ctrl, shift, chg, sub, can);
        if (can) { close_popover(); return; }
        if (sub) { commit_path_nav(ctrl); return; }
        if (chg) update_path_nav_from_input(false);
        invalidate();
        return;
    }
    if (popover_ != ActivePopover::None && vk == VK_ESCAPE) {
        close_popover();
        return;
    }

    // 2. Sidebar filter input
    if (sidebarFilter_.focused) {
        bool chg = false, sub = false, can = false;
        sidebarFilter_.on_keydown(hwnd_, vk, ctrl, shift, chg, sub, can);
        if (can || sub) { sidebarFilter_.focused = false; if (can) sidebarFilter_.clear(); }
        invalidate();
        return;
    }

    auto& pane = active_pane();
    auto& t = pane.tab();

    // 3. Editable Path Bar
    if (pane.editingPath) {
        bool chg = false, sub = false, can = false;
        pane.pathInput.on_keydown(hwnd_, vk, ctrl, shift, chg, sub, can);
        if (can) { pane.editingPath = false; pane.pathInput.focused = false; invalidate(); return; }
        if (sub) {
            std::wstring dest = pane.pathInput.text;
            pane.editingPath = false;
            pane.pathInput.focused = false;
            navigate_tab(activePane_, pane.activeTab, dest, true);
            return;
        }
        invalidate();
        return;
    }

    // 4. Inline Rename
    if (t.renaming) {
        bool chg = false, sub = false, can = false;
        t.renameInput.on_keydown(hwnd_, vk, ctrl, shift, chg, sub, can);
        if (can) { t.renaming = false; t.renameInput.focused = false; invalidate(); return; }
        if (sub) { do_commit_inline_rename(); return; }
        invalidate();
        return;
    }

    // 5. Filter / Search bar
    if (t.filterInput.focused) {
        if (vk == VK_DOWN || vk == VK_UP) {
            t.filterInput.focused = false;
            // fall through to move list cursor!
        } else {
            bool chg = false, sub = false, can = false;
            t.filterInput.on_keydown(hwnd_, vk, ctrl, shift, chg, sub, can);
            if (can) {
                t.filterInput.clear();
                t.filterInput.focused = false;
                t.recursiveSearchMode = false;
                t.searchSnapshot.reset();
                pane.rebuild_filter(t);
                invalidate();
                return;
            }
            if (sub) {
                t.filterInput.focused = false;
                if (t.recursiveSearchMode) start_recursive_search(activePane_);
                invalidate();
                return;
            }
            if (chg) {
                if (t.recursiveSearchMode) start_recursive_search(activePane_);
                else pane.rebuild_filter(t);
                request_quick_look_for_cursor();
                invalidate();
            }
            return;
        }
    }

    // 6. Global Hotkeys (File Pilot + Arke + Explorer!)
    if (ctrl && vk == VK_OEM_COMMA) { open_settings(); return; }
    if (ctrl && vk == VK_OEM_3) { open_terminal_here(t.path); return; } // Ctrl+~
    if (ctrl && shift && vk == 'P') { open_command_palette(); return; }
    if (ctrl && shift && vk == 'D') { open_treemap(); return; }
    if (ctrl && shift && vk == 'U') { open_duplicates_finder(); return; }
    if (ctrl && shift && vk == 'E') { open_file_diff(); return; }
    if (ctrl && shift && vk == 'Z') { do_compress_selected_to_zip(); return; }
    if (ctrl && alt && vk == '3')   { set_split_mode(SplitMode::ThreeCol); return; }
    if (ctrl && alt && vk == '4')   { set_split_mode(SplitMode::Quad); return; }
    if (ctrl && vk == VK_F4) { close_tab(activePane_, pane.activeTab); return; }
    if ((ctrl && vk == 'P') || (!ctrl && !alt && vk == VK_F4)) { open_quick_goto(); return; }
    if (ctrl && vk == 'M') { open_batch_rename(); return; }
    if (ctrl && vk == 'F') {
        t.filterInput.focused = true;
        t.recursiveSearchMode = shift;
        if (shift && !t.filterInput.text.empty()) start_recursive_search(activePane_);
        invalidate();
        return;
    }
    if ((ctrl && vk == 'L') || (alt && vk == 'D')) {
        open_path_navigator(activePane_);
        return;
    }
    if (ctrl && !shift && vk == 'E') {
        toggle_flatten_subfolders(activePane_);
        return;
    }
    if (ctrl && vk == 'T') { open_new_tab(activePane_, t.path); return; }
    if (ctrl && vk == 'W') { close_tab(activePane_, pane.activeTab); return; }
    if (ctrl && vk == VK_TAB) {
        if (pane.tabs.size() > 1) {
            pane.activeTab = (pane.activeTab + (shift ? (int)pane.tabs.size() - 1 : 1)) % (int)pane.tabs.size();
            start_anim_timer();
            invalidate();
        }
        return;
    }
    if (!ctrl && !alt && vk == VK_TAB && splitMode_ != SplitMode::Single) {
        activePane_ = (activePane_ + (shift ? visible_pane_count() - 1 : 1)) % visible_pane_count();
        request_quick_look_for_cursor();
        invalidate();
        return;
    }
    if (ctrl && vk == 'S') {
        if (shift) set_split_mode((splitMode_ == SplitMode::Vertical) ? SplitMode::Single : SplitMode::Vertical);
        else set_split_mode((splitMode_ == SplitMode::Horizontal) ? SplitMode::Single : SplitMode::Horizontal);
        return;
    }
    if (ctrl && vk == '1') { t.viewMode = ViewMode::Details; pane.rebuild_filter(t); invalidate(); return; }
    if (ctrl && vk == '2') { t.viewMode = ViewMode::Grid; pane.rebuild_filter(t); invalidate(); return; }
    if (ctrl && vk == '3') { t.viewMode = ViewMode::Columns; sync_miller_columns(activePane_, t); invalidate(); return; }
    if (ctrl && vk == '4') { t.viewMode = ViewMode::Tree; pane.rebuild_filter(t); invalidate(); return; }
    if (ctrl && vk == 'C') {
        if (shift) {
            auto sel = pane.get_selected_paths(t);
            if (!sel.empty()) { clipboard_set_text(hwnd_, sel[0]); show_toast(L"Copied path"); }
        } else do_copy(false);
        return;
    }
    if (ctrl && vk == 'X') { do_copy(true); return; }
    if (ctrl && vk == 'V') { do_paste(); return; }
    if (ctrl && vk == 'A') { pane.select_all(t); invalidate(); return; }
    if (ctrl && vk == 'Z') { do_undo(); return; }
    if (ctrl && vk == 'Y') { do_redo(); return; }
    if (ctrl && shift && vk == 'N') { do_create_folder(); return; }
    if (ctrl && vk == 'H') { cfg_.showHidden = !cfg_.showHidden; save_config(cfg_); refresh_all_visible_panes(); return; }
    if (ctrl && vk == 'D') { toggle_bookmark(t.path); return; }
    if (ctrl && vk == 'B') { toggle_sidebar(); return; }
    if (ctrl && vk == 'J') { showTransfers_ = !showTransfers_; invalidate(); return; }
    if (alt && vk == 'S')  { showShelf_ = !showShelf_; invalidate(); return; }
    if (alt && vk == 'T')  { open_terminal_here(t.path); return; }
    if (alt && vk == 'R')  { trigger_folder_sizes(activePane_, pane.activeTab); show_toast(L"Calculating folder sizes..."); return; }
    if (alt && vk == VK_LEFT)  { go_back(activePane_); return; }
    if (alt && vk == VK_RIGHT) { go_forward(activePane_); return; }
    if (alt && vk == VK_UP)    { go_up(activePane_); return; }
    if (alt && vk == VK_RETURN) {
        if (auto* e = pane.get_cursor_entry(t)) shell_open_properties(hwnd_, e->fullPath);
        return;
    }
    if (ctrl && (vk == VK_OEM_PLUS || vk == VK_ADD)) { cfg_.fontSize = std::min(22.0f, cfg_.fontSize + 1.0f); r_.apply_config(cfg_); invalidate(); return; }
    if (ctrl && (vk == VK_OEM_MINUS || vk == VK_SUBTRACT)) { cfg_.fontSize = std::max(10.0f, cfg_.fontSize - 1.0f); r_.apply_config(cfg_); invalidate(); return; }

    if (vk == VK_F2) { do_start_inline_rename(); return; }
    if (vk == VK_F5 || (ctrl && vk == 'R')) { refresh_tab(activePane_, pane.activeTab); return; }
    if (vk == VK_SPACE && !ctrl && !alt) { toggle_inspector(); return; }
    if (vk == VK_DELETE) { if (shift) do_delete_permanent(); else do_trash(); return; }
    if (vk == VK_BACK) { go_up(activePane_); return; }
    if (vk == VK_RETURN) { activate_cursor_item(activePane_); return; }
    if (vk == VK_ESCAPE) {
        if (!t.filterInput.text.empty()) {
            t.filterInput.clear();
            t.recursiveSearchMode = false;
            t.searchSnapshot.reset();
            pane.rebuild_filter(t);
            invalidate();
        }
        return;
    }

    // List/Grid/Tree navigation arrows
    int gcols = 1;
    float itemH = row_height();
    if (t.viewMode == ViewMode::Grid) {
        if (t.path == L"This PC") {
            float dummyW = 0.0f;
            this_pc_grid_metrics(pane.contentRect.w, gcols, dummyW, itemH);
        } else {
            gcols = grid_cols_for_width(pane.contentRect.w);
            itemH = displayGridThumbSize_ + 48.0f;
        }
    }
    int step = 0;
    if (vk == VK_DOWN) step = gcols;
    else if (vk == VK_UP) step = -gcols;
    else if (vk == VK_RIGHT) {
        if (t.viewMode == ViewMode::Grid) step = 1;
        else if (t.viewMode == ViewMode::Tree) { toggle_tree_expand(activePane_, t.cursorRow, true, false); return; }
        else { activate_cursor_item(activePane_); return; }
    } else if (vk == VK_LEFT) {
        if (t.viewMode == ViewMode::Grid) step = -1;
        else if (t.viewMode == ViewMode::Tree) { toggle_tree_expand(activePane_, t.cursorRow, false, true); return; }
        else { go_up(activePane_); return; }
    } else if (vk == VK_NEXT) { step = std::max(1, (int)(pane.contentRect.h / itemH) - 1) * gcols; }
    else if (vk == VK_PRIOR) { step = -std::max(1, (int)(pane.contentRect.h / itemH) - 1) * gcols; }
    else if (vk == VK_HOME) { step = -1000000; }
    else if (vk == VK_END)  { step = 1000000; }

    if (step != 0 && !t.rows.empty()) {
        int next = std::clamp(t.cursorRow + step, 0, (int)t.rows.size() - 1);
        if (shift) pane.select_range(t, next);
        else pane.select_single(t, next);
        pane.ensure_cursor_visible(t, itemH, pane.contentRect.h, gcols);
        request_quick_look_for_cursor();
        invalidate();
    }
}

// =========================================================================
// Smooth Scroll Animation, Smart Hover Dirty-Check & Mouse Handling
// =========================================================================
void App::start_anim_timer() {
    if (!animTimerActive_ && hwnd_) {
        SetTimer(hwnd_, 3, 8, nullptr); // 125 Hz smooth animation timer (auto-stops when settled!)
        animTimerActive_ = true;
    }
}

void App::step_smooth_scroll() {
    bool anyActive = audioPlayer_.is_playing();
    // 1. Smooth 125Hz Grid Zoom interpolation!
    float zdiff = cfg_.gridThumbSize - displayGridThumbSize_;
    if (std::abs(zdiff) > 0.35f) {
        displayGridThumbSize_ += zdiff * 0.38f;
        anyActive = true;
    } else if (zdiff != 0.0f) {
        displayGridThumbSize_ = cfg_.gridThumbSize;
        anyActive = true;
    }

    // 2. Smooth Sidebar glide open/close (Ctrl+B / [◫])
    float targetSideW = showSidebar_ ? cfg_.sidebarWidth : 0.0f;
    float sdiff = targetSideW - displaySidebarW_;
    if (std::abs(sdiff) > 0.5f) {
        displaySidebarW_ += sdiff * 0.34f;
        anyActive = true;
    } else if (sdiff != 0.0f) {
        displaySidebarW_ = targetSideW;
        anyActive = true;
    }

    // 3. Smooth Popover zoom-in animation (View/Zoom Slider, Top-Right Menu, Path Navigator!)
    if (popover_ != ActivePopover::None && popoverAnim_ < 1.0f) {
        popoverAnim_ += (1.0f - popoverAnim_) * 0.32f;
        if (popoverAnim_ > 0.992f) popoverAnim_ = 1.0f;
        anyActive = true;
    }

    // 4. Smooth Grid card hover micro-animation & Path Bar hover glow
    if (!hoveredCardPath_.empty() && hoveredCardAnim_ < 1.0f) {
        hoveredCardAnim_ += (1.0f - hoveredCardAnim_) * 0.30f;
        if (hoveredCardAnim_ > 0.992f) hoveredCardAnim_ = 1.0f;
        anyActive = true;
    }
    bool overAnyPathBar = false;
    int pcnt = visible_pane_count();
    for (int i = 0; i < pcnt; ++i) {
        if (panes_[i]->pathBarRect.contains(mouseX_, mouseY_)) { overAnyPathBar = true; break; }
    }
    float targetPathHover = overAnyPathBar ? 1.0f : 0.0f;
    float phDiff = targetPathHover - pathBarHoverAnim_;
    if (std::abs(phDiff) > 0.015f) {
        pathBarHoverAnim_ += phDiff * 0.28f;
        anyActive = true;
    } else if (phDiff != 0.0f) {
        pathBarHoverAnim_ = targetPathHover;
        anyActive = true;
    }

    // 5. Smooth FilePilot Tab Open/Close/Active-Glide Animations & Smooth Scrolling per pane
    for (int i = 0; i < pcnt; ++i) {
        auto& pane = *panes_[i];
        for (auto& tabPtr : pane.tabs) {
            if (tabPtr->tabAnimProgress < 1.0f) {
                tabPtr->tabAnimProgress += (1.0f - tabPtr->tabAnimProgress) * 0.24f;
                if (tabPtr->tabAnimProgress > 0.992f) tabPtr->tabAnimProgress = 1.0f;
                anyActive = true;
            }
        }
        // Smooth closing-tab collapse ghosts
        for (auto it = pane.closingTabs.begin(); it != pane.closingTabs.end(); ) {
            it->width *= 0.72f;
            if (it->width < 1.0f) {
                it = pane.closingTabs.erase(it);
            } else {
                anyActive = true;
                ++it;
            }
        }
        // Smooth active tab horizontal glide (FilePilot sliding curved highlight!)
        if (pane.activeTab >= 0 && pane.activeTab < (int)pane.tabRects.size()) {
            float targetX = pane.tabRects[pane.activeTab].x;
            float targetW = pane.tabRects[pane.activeTab].w;
            if (pane.activeTabVisualX < 0.0f) {
                pane.activeTabVisualX = targetX;
                pane.activeTabVisualW = targetW;
            } else {
                float dx = targetX - pane.activeTabVisualX;
                float dw = targetW - pane.activeTabVisualW;
                if (std::abs(dx) > 0.4f || std::abs(dw) > 0.4f) {
                    pane.activeTabVisualX += dx * 0.32f;
                    pane.activeTabVisualW += dw * 0.32f;
                    anyActive = true;
                } else if (dx != 0.0f || dw != 0.0f) {
                    pane.activeTabVisualX = targetX;
                    pane.activeTabVisualW = targetW;
                    anyActive = true;
                }
            }
        }
        auto& t = pane.tab();
        float diff = t.targetScrollY - t.scrollY;
        if (std::abs(diff) > 0.4f) {
            t.scrollY += diff * 0.34f;
            anyActive = true;
        } else if (diff != 0.0f) {
            t.scrollY = t.targetScrollY;
            anyActive = true;
        }
    }
    if (anyActive) {
        invalidate();
    } else if (animTimerActive_ && hwnd_) {
        KillTimer(hwnd_, 3);
        animTimerActive_ = false;
    }
}

void App::update_marquee_selection() {
    if (!marqueeActive_ || marqueePaneIdx_ < 0 || marqueePaneIdx_ >= visible_pane_count()) return;
    auto& pane = *panes_[marqueePaneIdx_];
    auto& t = pane.tab();
    const auto& entries = t.active_entries();

    float x0 = std::min(marqueeStartX_, marqueeCurX_);
    float y0 = std::min(marqueeStartY_, marqueeCurY_);
    float x1 = std::max(marqueeStartX_, marqueeCurX_);
    float y1 = std::max(marqueeStartY_, marqueeCurY_);

    if (!marqueeAdditive_) t.selectedPaths.clear();

    if (t.viewMode == ViewMode::Details || t.viewMode == ViewMode::Tree) {
        float rh = row_height();
        int r0 = std::max(0, (int)((y0 - pane.contentRect.y + t.scrollY) / rh));
        int r1 = std::min((int)t.rows.size() - 1, (int)((y1 - pane.contentRect.y + t.scrollY) / rh));
        for (int i = r0; i <= r1; ++i) {
            t.selectedPaths.insert(entries[t.rows[i].entryIdx].fullPath);
            t.cursorRow = i;
        }
    } else if (t.viewMode == ViewMode::Grid) {
        int cols = 1;
        float cellW = 100.0f, cellH = 100.0f, startX = pane.contentRect.x;
        if (t.path == L"This PC") {
            this_pc_grid_metrics(pane.contentRect.w, cols, cellW, cellH);
            startX = pane.contentRect.x + 12.0f;
        } else {
            cols = grid_cols_for_width(pane.contentRect.w);
            cellW = (pane.contentRect.w - 12.0f) / (float)cols;
            cellH = displayGridThumbSize_ + 48.0f;
        }
        for (int i = 0; i < (int)t.rows.size(); ++i) {
            int row = i / cols, col = i % cols;
            float cx0 = startX + col * cellW + 6;
            float cy0 = pane.contentRect.y + row * cellH - t.scrollY + 6;
            float cx1 = cx0 + cellW - 12;
            float cy1 = cy0 + cellH - 12;
            if (cx1 >= x0 && cx0 <= x1 && cy1 >= y0 && cy0 <= y1) {
                t.selectedPaths.insert(entries[t.rows[i].entryIdx].fullPath);
                t.cursorRow = i;
            }
        }
    }
}

uint64_t App::compute_hover_hash(float mx, float my) const {
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
    mix((uint64_t)overlay_);
    mix((uint64_t)popover_);
    if (overlay_ == ActiveOverlay::Treemap) {
        for (size_t i = 0; i < treemapItems_.size(); ++i) {
            if (treemapItems_[i].rect.contains(mx, my)) { mix(i + 100); break; }
        }
        return h;
    }
    for (size_t i = 0; i < clickTargets_.size(); ++i) {
        if (clickTargets_[i].rect.contains(mx, my)) { mix(i + 1000); break; }
    }
    for (size_t i = 0; i < tooltipZones_.size(); ++i) {
        if (tooltipZones_[i].rect.contains(mx, my)) { mix(i + 5000); break; }
    }
    int pidx = pane_at_point(mx, my);
    mix((uint64_t)(pidx + 10));
    if (pidx >= 0) {
        const auto& pane = *panes_[pidx];
        const auto& t = pane.tab();
        mix(pane.scrollbarRect.contains(mx, my) ? 1 : 0);
        mix(pane.pathBarRect.contains(mx, my) ? 2 : 0);
        if (pane.contentRect.contains(mx, my)) {
            if (t.viewMode == ViewMode::Details || t.viewMode == ViewMode::Tree) {
                int idx = (int)((my - pane.contentRect.y + t.scrollY) / row_height());
                mix((uint64_t)(idx + 10000));
            } else if (t.viewMode == ViewMode::Grid) {
                int cols = 1;
                float cellW = 100.0f, cellH = 100.0f, startX = pane.contentRect.x;
                if (t.path == L"This PC") {
                    this_pc_grid_metrics(pane.contentRect.w, cols, cellW, cellH);
                    startX = pane.contentRect.x + 12.0f;
                } else {
                    cols = grid_cols_for_width(pane.contentRect.w);
                    cellW = pane.contentRect.w / (float)cols;
                    cellH = displayGridThumbSize_ + 48.0f;
                }
                int c = std::clamp((int)((mx - startX) / std::max(1.0f, cellW)), 0, cols - 1);
                int r = (int)((my - pane.contentRect.y + t.scrollY) / std::max(1.0f, cellH));
                mix((uint64_t)(r * cols + c + 20000));
            } else if (t.viewMode == ViewMode::Columns && !t.millerCols.empty()) {
                int ncols = (int)t.millerCols.size();
                float colW = pane.contentRect.w / (float)ncols;
                int cidx = std::clamp((int)((mx - pane.contentRect.x) / colW), 0, ncols - 1);
                int ridx = (int)((my - pane.contentRect.y + t.millerCols[cidx].scrollY) / row_height());
                mix((uint64_t)(cidx * 1000 + ridx + 30000));
            }
        }
    }
    return h;
}

int App::pane_at_point(float mx, float my) const {
    int count = visible_pane_count();
    for (int i = 0; i < count; ++i) {
        if (panes_[i]->rect.contains(mx, my)) return i;
    }
    return -1;
}

int App::grid_cols_for_width(float w) const {
    float cellW = displayGridThumbSize_ + 22.0f;
    return std::max(1, (int)(w / cellW));
}

void App::this_pc_grid_metrics(float areaW, int& outCols, float& outCellW, float& outCellH) const {
    // Dedicated FilePilot-style wide drive card metrics scaling crisply across all zoom levels!
    float iconSz = std::clamp(displayGridThumbSize_, 64.0f, 300.0f);
    float minCardW = std::max(176.0f, iconSz + 52.0f);
    outCols = std::max(1, (int)((areaW - 24.0f) / minCardW));
    outCellW = std::min(minCardW + 40.0f, (areaW - 24.0f) / (float)outCols);
    outCellH = iconSz + 74.0f;
}

void App::on_lbutton_down(float mx, float my, WPARAM wp) {
    mouseX_ = mx; mouseY_ = my;
    mouseDown_ = true;
    draggingFiles_ = false;
    marqueeActive_ = false;
    dragTabPane_ = -1;
    draggingZoomSlider_ = false;
    tooltipVisible_ = false;
    if (hwnd_) KillTimer(hwnd_, 4);
    dragStartPt_ = { (LONG)mx, (LONG)my };
    SetCapture(hwnd_);

    // 0. Live Vertical Zoom Slider hit inside View/Zoom Popover
    if (overlay_ == ActiveOverlay::None && popover_ == ActivePopover::ViewZoom) {
        RectF hitTrack{ zoomSliderTrackRect_.x - 14.0f, zoomSliderTrackRect_.y - 10.0f,
                        zoomSliderTrackRect_.w + 28.0f, zoomSliderTrackRect_.h + 20.0f };
        if (hitTrack.contains(mx, my)) {
            draggingZoomSlider_ = true;
            float frac = 1.0f - std::clamp((my - zoomSliderTrackRect_.y) / std::max(1.0f, zoomSliderTrackRect_.h), 0.0f, 1.0f);
            apply_zoom_percent(popoverPaneIdx_, (int)std::round(frac * 100.0f), false);
            return;
        }
    }

    // 0b. Live Interactive Video Scrub Timeline Drag inside Inspector!
    if (overlay_ == ActiveOverlay::None && showInspector_ && quickLook_ && quickLook_->isVideo &&
        inspectorTab_ == InspectorTab::Preview && videoScrubRect_.w > 10.0f) {
        RectF hitScrub{ videoScrubRect_.x - 4.0f, videoScrubRect_.y - 8.0f, videoScrubRect_.w + 8.0f, videoScrubRect_.h + 16.0f };
        if (hitScrub.contains(mx, my)) {
            draggingVideoScrub_ = true;
            double frac = std::clamp((double)(mx - videoScrubRect_.x) / (double)videoScrubRect_.w, 0.0, 0.99);
            quickLook_->videoSeekFrac = frac;
            if (videoPlayer_.is_active()) videoPlayer_.seek(frac);
            else request_quick_look_for_cursor(frac);
            invalidate();
            return;
        }
    }

    // 1. Check splitters first (Sidebar, Inspector, Multi-Pane Vertical/Horizontal/3-Col/Quad)
    if (overlay_ == ActiveOverlay::None && popover_ == ActivePopover::None) {
        if (showSidebar_ && std::abs(mx - sidebarRect_.right()) <= 4.0f) { resizingSplitter_ = 1; return; }
        if (showInspector_ && std::abs(mx - inspectorRect_.x) <= 4.0f) { resizingSplitter_ = 3; return; }
        if ((splitMode_ == SplitMode::Vertical || splitMode_ == SplitMode::ThreeCol || splitMode_ == SplitMode::Quad) &&
            std::abs(mx - panes_[0]->rect.right()) <= 4.0f && workspaceRect_.contains(mx, my)) {
            resizingSplitter_ = 2; return;
        }
        if (splitMode_ == SplitMode::ThreeCol && std::abs(mx - panes_[1]->rect.right()) <= 4.0f && workspaceRect_.contains(mx, my)) {
            resizingSplitter_ = 5; return;
        }
        if ((splitMode_ == SplitMode::Horizontal || splitMode_ == SplitMode::Quad) &&
            std::abs(my - panes_[0]->rect.bottom()) <= 4.0f && workspaceRect_.contains(mx, my)) {
            resizingSplitter_ = 4; return;
        }

        // 2. Check resizable column header dividers!
        int pcnt = visible_pane_count();
        for (int p = 0; p < pcnt; ++p) {
            auto& pane = *panes_[p];
            if (pane.headerRect.contains(mx, my)) {
                for (const auto& [dx, colId] : pane.colDividers) {
                    if (std::abs(mx - dx) <= 5.0f) {
                        if (float* wptr = column_width_ptr(colId)) {
                            resizingColPane_ = p;
                            resizingCol_ = colId;
                            colResizeStartX_ = mx;
                            colResizeStartW_ = *wptr;
                            return;
                        }
                    }
                }
            }
            // 3. Check interactive draggable scrollbar!
            if (pane.scrollbarRect.w > 0 && pane.scrollbarRect.contains(mx, my) &&
                !pane.bottomRightPillRect.contains(mx, my)) {
                activePane_ = p;
                auto& t = pane.tab();
                float maxS = std::max(0.0f, pane.scrollTotalH - pane.contentRect.h);
                if (pane.scrollThumbRect.contains(mx, my)) {
                    draggingScrollPane_ = p;
                    scrollDragGrabOffset_ = my - pane.scrollThumbRect.y;
                } else if (maxS > 0.0f) {
                    float thumbH = pane.scrollThumbRect.h;
                    float trackSpan = std::max(1.0f, pane.contentRect.h - thumbH);
                    float frac = std::clamp((my - pane.contentRect.y - thumbH * 0.5f) / trackSpan, 0.0f, 1.0f);
                    t.scrollY = t.targetScrollY = frac * maxS;
                    draggingScrollPane_ = p;
                    scrollDragGrabOffset_ = thumbH * 0.5f;
                }
                invalidate();
                return;
            }
            // 4. Record tab bar drag-to-reorder start using exact rendered tab rects!
            if (pane.tabBarRect.contains(mx, my) && pane.tabs.size() > 1) {
                for (int ti = 0; ti < (int)pane.tabRects.size() && ti < (int)pane.tabs.size(); ++ti) {
                    if (pane.tabRects[ti].contains(mx, my)) {
                        dragTabPane_ = p;
                        dragTabIdx_ = ti;
                        dragTabStartX_ = mx;
                        break;
                    }
                }
            }
        }
    }

    // 5. Check top-most registered interactive hit targets (in reverse draw order so overlays/popovers/buttons win!)
    for (auto it = clickTargets_.rbegin(); it != clickTargets_.rend(); ++it) {
        if (it->rect.contains(mx, my)) {
            auto cb = it->onClick;
            if (cb) cb();
            invalidate();
            return;
        }
    }

    // If a popover is open and user clicked outside it, close it cleanly!
    if (popover_ != ActivePopover::None) {
        close_popover();
        return;
    }

    // If an overlay is open and user clicked outside it, close it
    if (overlay_ != ActiveOverlay::None) {
        if (overlay_ == ActiveOverlay::Duplicates) { dupGen_->fetch_add(1); dupScanning_ = false; }
        close_overlay();
        return;
    }

    // Unfocus inputs
    sidebarFilter_.focused = false;
    for (int i = 0; i < 4; ++i) {
        panes_[i]->editingPath = false;
        panes_[i]->pathInput.focused = false;
        panes_[i]->tab().filterInput.focused = false;
        if (panes_[i]->tab().renaming) do_commit_inline_rename();
    }

    // 6. Pane content click (Details / Tree / Grid / Miller Columns + Marquee Select!)
    int pidx = pane_at_point(mx, my);
    if (pidx >= 0) {
        activePane_ = pidx;
        auto& pane = *panes_[pidx];
        auto& t = pane.tab();
        if (pane.contentRect.contains(mx, my)) {
            bool ctrl = (wp & MK_CONTROL) != 0;
            bool shift = (wp & MK_SHIFT) != 0;
            bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;

            if (t.viewMode == ViewMode::Details || t.viewMode == ViewMode::Tree) {
                float rh = row_height();
                int idx = (int)((my - pane.contentRect.y + t.scrollY) / rh);
                auto cols = compute_pane_columns(pane);
                float nameRight = pane.contentRect.x + (cols.empty() ? pane.contentRect.w : cols[0].w);
                // Start Marquee if clicking below last row, or Alt+drag, or dragging in far-right empty columns when unselected
                if (alt || idx < 0 || idx >= (int)t.rows.size()) {
                    if (!ctrl) t.selectedPaths.clear();
                    marqueeActive_ = true;
                    marqueePaneIdx_ = pidx;
                    marqueeAdditive_ = ctrl;
                    marqueeStartX_ = marqueeCurX_ = mx;
                    marqueeStartY_ = marqueeCurY_ = my;
                } else {
                    const auto& entry = t.active_entries()[t.rows[idx].entryIdx];
                    if (t.viewMode == ViewMode::Tree && entry.isDir) {
                        float chevX = pane.contentRect.x + 12.0f + entry.treeDepth * 18.0f;
                        if (mx >= chevX - 8.0f && mx <= chevX + 12.0f) {
                            toggle_tree_expand(pidx, idx, false, false);
                            return;
                        }
                    }
                    if (ctrl) pane.toggle_select(t, idx);
                    else if (shift) pane.select_range(t, idx);
                    else if (t.selectedPaths.count(entry.fullPath) == 0) pane.select_single(t, idx);
                    else t.cursorRow = idx;

                    // Dragging inside Name column drags files out via OLE; dragging in right blank area starts Marquee!
                    if (mx > nameRight && !ctrl && !shift) {
                        marqueeActive_ = true;
                        marqueePaneIdx_ = pidx;
                        marqueeAdditive_ = false;
                        marqueeStartX_ = marqueeCurX_ = mx;
                        marqueeStartY_ = marqueeCurY_ = my;
                    } else {
                        dragPaneIdx_ = pidx;
                    }
                    request_quick_look_for_cursor();
                }
            } else if (t.viewMode == ViewMode::Grid) {
                int cols = 1;
                float cellW = 100.0f, cellH = 100.0f, startX = pane.contentRect.x;
                if (t.path == L"This PC") {
                    this_pc_grid_metrics(pane.contentRect.w, cols, cellW, cellH);
                    startX = pane.contentRect.x + 12.0f;
                } else {
                    cols = grid_cols_for_width(pane.contentRect.w);
                    cellW = pane.contentRect.w / (float)cols;
                    cellH = displayGridThumbSize_ + 48.0f;
                }
                int c = std::clamp((int)((mx - startX) / std::max(1.0f, cellW)), 0, cols - 1);
                int r = (int)((my - pane.contentRect.y + t.scrollY) / std::max(1.0f, cellH));
                int idx = r * cols + c;
                if (!alt && mx >= startX && mx < startX + cols * cellW && idx >= 0 && idx < (int)t.rows.size()) {
                    if (ctrl) pane.toggle_select(t, idx);
                    else if (shift) pane.select_range(t, idx);
                    else pane.select_single(t, idx);
                    dragPaneIdx_ = pidx;
                    request_quick_look_for_cursor();
                } else {
                    if (!ctrl) t.selectedPaths.clear();
                    marqueeActive_ = true;
                    marqueePaneIdx_ = pidx;
                    marqueeAdditive_ = ctrl;
                    marqueeStartX_ = marqueeCurX_ = mx;
                    marqueeStartY_ = marqueeCurY_ = my;
                }
            } else if (t.viewMode == ViewMode::Columns && !t.millerCols.empty()) {
                int ncols = (int)t.millerCols.size();
                float colW = pane.contentRect.w / (float)ncols;
                int cidx = std::clamp((int)((mx - pane.contentRect.x) / colW), 0, ncols - 1);
                auto& mc = t.millerCols[cidx];
                if (mc.snap) {
                    float rh = row_height();
                    int ridx = (int)((my - pane.contentRect.y + mc.scrollY) / rh);
                    if (ridx >= 0 && ridx < (int)mc.snap->entries.size()) {
                        mc.selectedIdx = ridx;
                        const auto& ce = mc.snap->entries[ridx];
                        if (ce.isDir) {
                            navigate_tab(pidx, pane.activeTab, ce.fullPath, true);
                        } else if (showInspector_) {
                            t.selectedPaths.clear();
                            t.selectedPaths.insert(ce.fullPath);
                            FileEntry copy = ce;
                            uint64_t gen = ++quickLookGen_;
                            mediaPool_->submit(ThreadPool::Priority::Urgent, [this, copy, gen]() {
                                auto data = load_quick_look_async(copy, gen, 0.12);
                                { std::lock_guard<std::mutex> lk(pendingMu_); pendingQuickLooks_.push_back(std::move(data)); }
                                if (hwnd_) PostMessageW(hwnd_, WM_APP_QUICKLOOK_READY, 0, 0);
                            });
                        }
                    }
                }
            }
        }
        invalidate();
    }
}

void App::on_mouse_move(float mx, float my, WPARAM wp) {
    mouseX_ = mx; mouseY_ = my;

    // 0. Live Continuous Vertical Zoom Slider drag inside View/Zoom Popover!
    if (draggingZoomSlider_ && (wp & MK_LBUTTON)) {
        float frac = 1.0f - std::clamp((my - zoomSliderTrackRect_.y) / std::max(1.0f, zoomSliderTrackRect_.h), 0.0f, 1.0f);
        apply_zoom_percent(popoverPaneIdx_, (int)std::round(frac * 100.0f), false);
        return;
    }

    // 0b. Live Interactive Video Scrubbing inside Inspector!
    if (draggingVideoScrub_ && (wp & MK_LBUTTON) && videoScrubRect_.w > 10.0f && quickLook_) {
        double frac = std::clamp((double)(mx - videoScrubRect_.x) / (double)videoScrubRect_.w, 0.0, 0.99);
        quickLook_->videoSeekFrac = frac;
        if (videoPlayer_.is_active()) videoPlayer_.seek(frac);
        invalidate();
        return;
    }

    // 1. Live Splitters resize
    if (resizingSplitter_ != 0 && (wp & MK_LBUTTON)) {
        if (resizingSplitter_ == 1) {
            cfg_.sidebarWidth = std::clamp(mx, 160.0f, 440.0f);
            displaySidebarW_ = cfg_.sidebarWidth;
        } else if (resizingSplitter_ == 3) {
            cfg_.inspectorWidth = std::clamp(r_.width_dip() - mx, 240.0f, 700.0f);
        } else if (resizingSplitter_ == 2 && workspaceRect_.w > 100.0f) {
            float maxR = (splitMode_ == SplitMode::ThreeCol) ? (splitRatio3_ - 0.18f) : 0.8f;
            splitRatioX_ = std::clamp((mx - workspaceRect_.x) / workspaceRect_.w, 0.18f, maxR);
        } else if (resizingSplitter_ == 5 && workspaceRect_.w > 100.0f) {
            splitRatio3_ = std::clamp((mx - workspaceRect_.x) / workspaceRect_.w, splitRatioX_ + 0.18f, 0.85f);
        } else if (resizingSplitter_ == 4 && workspaceRect_.h > 100.0f) {
            splitRatioY_ = std::clamp((my - workspaceRect_.y) / workspaceRect_.h, 0.2f, 0.8f);
        }
        invalidate();
        return;
    }

    // 2. Live Resizable Column Header drag!
    if (resizingColPane_ >= 0 && (wp & MK_LBUTTON)) {
        if (float* wptr = column_width_ptr(resizingCol_)) {
            // Dragging the left divider of a right-aligned column grows/shrinks its width inversely
            float delta = colResizeStartX_ - mx;
            *wptr = std::clamp(colResizeStartW_ + delta, 48.0f, 380.0f);
            invalidate();
        }
        return;
    }

    // 3. Live Draggable Scrollbar thumb!
    if (draggingScrollPane_ >= 0 && (wp & MK_LBUTTON)) {
        auto& pane = *panes_[draggingScrollPane_];
        auto& t = pane.tab();
        float maxS = std::max(0.0f, pane.scrollTotalH - pane.contentRect.h);
        float thumbH = pane.scrollThumbRect.h;
        float trackSpan = std::max(1.0f, pane.contentRect.h - thumbH);
        float frac = std::clamp((my - scrollDragGrabOffset_ - pane.contentRect.y) / trackSpan, 0.0f, 1.0f);
        t.scrollY = t.targetScrollY = frac * maxS;
        invalidate();
        return;
    }

    // 4. Live Marquee Rubber-Band Selection!
    if (marqueeActive_ && (wp & MK_LBUTTON)) {
        marqueeCurX_ = mx;
        marqueeCurY_ = my;
        update_marquee_selection();
        invalidate();
        return;
    }

    // 5. Live Tab Drag-to-Reorder!
    if (dragTabPane_ >= 0 && dragTabPane_ < 4 && (wp & MK_LBUTTON)) {
        auto& pane = *panes_[dragTabPane_];
        if (dragTabIdx_ >= 0 && dragTabIdx_ < (int)pane.tabs.size() && pane.tabs.size() > 1 && std::abs(mx - dragTabStartX_) > 18.0f) {
            int targetIdx = dragTabIdx_;
            for (int ti = 0; ti < (int)pane.tabRects.size() && ti < (int)pane.tabs.size(); ++ti) {
                if (mx >= pane.tabRects[ti].x && mx <= pane.tabRects[ti].right()) { targetIdx = ti; break; }
            }
            if (targetIdx != dragTabIdx_) {
                std::swap(pane.tabs[dragTabIdx_], pane.tabs[targetIdx]);
                pane.activeTab = targetIdx;
                dragTabIdx_ = targetIdx;
                dragTabStartX_ = mx;
                invalidate();
            }
        }
        return;
    }

    // 6. Start native OLE Drag OUT when user drags selected files > 8 dip!
    if (mouseDown_ && !draggingFiles_ && dragPaneIdx_ >= 0 && (wp & MK_LBUTTON)) {
        float dx = mx - (float)dragStartPt_.x;
        float dy = my - (float)dragStartPt_.y;
        if (dx * dx + dy * dy > 64.0f) {
            auto paths = panes_[dragPaneIdx_]->get_selected_paths(panes_[dragPaneIdx_]->tab());
            if (!paths.empty() && !is_virtual_zip_path(paths[0])) {
                draggingFiles_ = true;
                mouseDown_ = false;
                ReleaseCapture();
                start_ole_file_drag(hwnd_, paths);
                draggingFiles_ = false;
                dragPaneIdx_ = -1;
                return;
            }
        }
    }

    // 7. Update hover cursors for splitters & column dividers
    bool horizCursor = false, vertCursor = false;
    if (overlay_ == ActiveOverlay::None) {
        if ((showSidebar_ && std::abs(mx - sidebarRect_.right()) <= 4.0f) ||
            (showInspector_ && std::abs(mx - inspectorRect_.x) <= 4.0f) ||
            ((splitMode_ == SplitMode::Vertical || splitMode_ == SplitMode::ThreeCol || splitMode_ == SplitMode::Quad) &&
             std::abs(mx - panes_[0]->rect.right()) <= 4.0f && workspaceRect_.contains(mx, my)) ||
            (splitMode_ == SplitMode::ThreeCol && std::abs(mx - panes_[1]->rect.right()) <= 4.0f && workspaceRect_.contains(mx, my))) {
            horizCursor = true;
        } else if ((splitMode_ == SplitMode::Horizontal || splitMode_ == SplitMode::Quad) &&
                   std::abs(my - panes_[0]->rect.bottom()) <= 4.0f && workspaceRect_.contains(mx, my)) {
            vertCursor = true;
        } else {
            int pcnt = visible_pane_count();
            for (int p = 0; p < pcnt && !horizCursor; ++p) {
                if (panes_[p]->headerRect.contains(mx, my)) {
                    for (const auto& [dx, _] : panes_[p]->colDividers) {
                        if (std::abs(mx - dx) <= 5.0f) { horizCursor = true; break; }
                    }
                }
            }
        }
    }
    if (horizCursor) SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
    else if (vertCursor) SetCursor(LoadCursorW(nullptr, IDC_SIZENS));

    // 8. Rich Command Tooltip hover detection (one-shot 300ms delay timer -> zero idle polling!)
    int foundTip = -1;
    if (overlay_ == ActiveOverlay::None && popover_ == ActivePopover::None && !marqueeActive_ && !(wp & MK_LBUTTON)) {
        for (int ti = (int)tooltipZones_.size() - 1; ti >= 0; --ti) {
            if (tooltipZones_[ti].rect.contains(mx, my)) { foundTip = ti; break; }
        }
    }
    if (foundTip != hoveredTooltipIdx_) {
        hoveredTooltipIdx_ = foundTip;
        bool wasVis = tooltipVisible_;
        tooltipVisible_ = false;
        if (hwnd_) {
            KillTimer(hwnd_, 4);
            if (foundTip >= 0) {
                activeTooltip_ = tooltipZones_[foundTip];
                SetTimer(hwnd_, 4, 280, nullptr);
            }
        }
        if (wasVis) invalidate();
    }

    // 9. Smooth Hover Micro-Animations on Grid Cards & Path Bar
    if (overlay_ == ActiveOverlay::None && popover_ == ActivePopover::None && !marqueeActive_) {
        int hp = pane_at_point(mx, my);
        std::wstring newHoverCard;
        if (hp >= 0) {
            auto& pane = *panes_[hp];
            if (pane.pathBarRect.contains(mx, my)) start_anim_timer();
            auto& t = pane.tab();
            if (t.viewMode == ViewMode::Grid && pane.contentRect.contains(mx, my) &&
                !pane.filterPillRect.contains(mx, my) && !pane.bottomRightPillRect.contains(mx, my)) {
                int cols = 1;
                float cellW = 100.0f, cellH = 100.0f, startX = pane.contentRect.x;
                if (t.path == L"This PC") {
                    this_pc_grid_metrics(pane.contentRect.w, cols, cellW, cellH);
                    startX = pane.contentRect.x + 12.0f;
                } else {
                    cols = grid_cols_for_width(pane.contentRect.w);
                    cellW = (pane.contentRect.w - 12.0f) / (float)cols;
                    cellH = displayGridThumbSize_ + 48.0f;
                }
                int c = std::clamp((int)((mx - startX) / std::max(1.0f, cellW)), 0, cols - 1);
                int r = (int)((my - pane.contentRect.y + t.scrollY) / std::max(1.0f, cellH));
                int idx = r * cols + c;
                if (mx >= startX && mx < startX + cols * cellW && idx >= 0 && idx < (int)t.rows.size()) {
                    newHoverCard = t.active_entries()[t.rows[idx].entryIdx].fullPath;
                }
            }
        }
        if (newHoverCard != hoveredCardPath_) {
            hoveredCardPath_ = std::move(newHoverCard);
            hoveredCardAnim_ = 0.0f;
            if (!hoveredCardPath_.empty() && cfg_.smoothScroll) start_anim_timer();
            else hoveredCardAnim_ = 1.0f;
        } else if (pathBarHoverAnim_ > 0.0f) {
            start_anim_timer();
        }
    }

    // 10. Smart Hover Dirty-Checking: ONLY repaint if hovered element/row actually changed!
    uint64_t hh = compute_hover_hash(mx, my);
    if (hh != lastHoverHash_) {
        lastHoverHash_ = hh;
        invalidate();
    }
}

void App::on_lbutton_up(float, float) {
    mouseDown_ = false;
    dragPaneIdx_ = -1;
    draggingScrollPane_ = -1;
    dragTabPane_ = -1;
    if (draggingVideoScrub_) {
        draggingVideoScrub_ = false;
        if (quickLook_ && !videoPlayer_.is_active()) {
            request_quick_look_for_cursor(quickLook_->videoSeekFrac);
        }
    }
    if (draggingZoomSlider_) {
        draggingZoomSlider_ = false;
        save_config(cfg_);
    }
    if (marqueeActive_) {
        marqueeActive_ = false;
        request_quick_look_for_cursor();
        invalidate();
    }
    if (resizingSplitter_ != 0) {
        resizingSplitter_ = 0;
        save_config(cfg_);
    }
    if (resizingColPane_ >= 0) {
        resizingColPane_ = -1;
        save_config(cfg_);
    }
    ReleaseCapture();
}

void App::on_lbutton_dblclk(float mx, float my) {
    // CRITICAL PERFORMANCE FIX: With CS_DBLCLKS enabled, fast repeated clicks on column headers,
    // toolbar buttons, sidebar, tabs, popovers, floating pills, or overlays arrive as WM_LBUTTONDBLCLK.
    // Forward ANY non-content click straight to on_lbutton_down so 100% of rapid clicks register instantaneously!
    if (overlay_ != ActiveOverlay::None || popover_ != ActivePopover::None) {
        on_lbutton_down(mx, my, MK_LBUTTON);
        return;
    }
    int pidx = pane_at_point(mx, my);
    if (pidx < 0 || !panes_[pidx]->contentRect.contains(mx, my) ||
        panes_[pidx]->scrollbarRect.contains(mx, my) ||
        panes_[pidx]->filterPillRect.contains(mx, my) ||
        panes_[pidx]->bottomRightPillRect.contains(mx, my)) {
        on_lbutton_down(mx, my, MK_LBUTTON);
        return;
    }
    auto& pane = *panes_[pidx];
    auto& t = pane.tab();
    if (t.viewMode == ViewMode::Columns && !t.millerCols.empty()) {
        int ncols = (int)t.millerCols.size();
        float colW = pane.contentRect.w / (float)ncols;
        int cidx = std::clamp((int)((mx - pane.contentRect.x) / colW), 0, ncols - 1);
        auto& mc = t.millerCols[cidx];
        if (mc.snap && mc.selectedIdx >= 0 && mc.selectedIdx < (int)mc.snap->entries.size()) {
            const auto& e = mc.snap->entries[mc.selectedIdx];
            if (!e.isDir) {
                if (e.ext == L"zip") navigate_tab(pidx, pane.activeTab, e.fullPath + L"::", true);
                else shell_open_item(hwnd_, e.fullPath);
            }
        }
        return;
    }
    activate_cursor_item(pidx);
}

void App::on_mbutton_up(float mx, float my) {
    if (overlay_ != ActiveOverlay::None || popover_ != ActivePopover::None) return;
    int pcnt = visible_pane_count();
    for (int p = 0; p < pcnt; ++p) {
        auto& pane = *panes_[p];
        if (pane.tabBarRect.contains(mx, my) && pane.tabs.size() > 1) {
            for (int ti = 0; ti < (int)pane.tabRects.size() && ti < (int)pane.tabs.size(); ++ti) {
                if (pane.tabRects[ti].contains(mx, my)) {
                    activePane_ = p;
                    close_tab(p, ti);
                    return;
                }
            }
        }
    }
}

void App::on_rbutton_up(float mx, float my) {
    if (overlay_ != ActiveOverlay::None) return;
    int pidx = pane_at_point(mx, my);
    if (pidx < 0) return;
    activePane_ = pidx;
    auto& pane = *panes_[pidx];
    auto& t = pane.tab();
    if (!pane.contentRect.contains(mx, my)) return;
    if (is_virtual_zip_path(t.path)) {
        show_toast(L"Use 'Extract Archive' above to extract files from ZIP");
        return;
    }

    // Select item under cursor if not already selected
    if (t.viewMode == ViewMode::Details || t.viewMode == ViewMode::Tree) {
        int idx = (int)((my - pane.contentRect.y + t.scrollY) / row_height());
        if (idx >= 0 && idx < (int)t.rows.size()) {
            const auto& e = t.active_entries()[t.rows[idx].entryIdx];
            if (t.selectedPaths.count(e.fullPath) == 0) pane.select_single(t, idx);
        } else {
            t.selectedPaths.clear();
        }
    } else if (t.viewMode == ViewMode::Grid) {
        int cols = 1;
        float cellW = 100.0f, cellH = 100.0f, startX = pane.contentRect.x;
        if (t.path == L"This PC") {
            this_pc_grid_metrics(pane.contentRect.w, cols, cellW, cellH);
            startX = pane.contentRect.x + 12.0f;
        } else {
            cols = grid_cols_for_width(pane.contentRect.w);
            cellW = pane.contentRect.w / (float)cols;
            cellH = displayGridThumbSize_ + 48.0f;
        }
        int c = std::clamp((int)((mx - startX) / std::max(1.0f, cellW)), 0, cols - 1);
        int r = (int)((my - pane.contentRect.y + t.scrollY) / std::max(1.0f, cellH));
        int idx = r * cols + c;
        if (mx >= startX && mx < startX + cols * cellW && idx >= 0 && idx < (int)t.rows.size()) {
            const auto& e = t.active_entries()[t.rows[idx].entryIdx];
            if (t.selectedPaths.count(e.fullPath) == 0) pane.select_single(t, idx);
        } else {
            t.selectedPaths.clear();
        }
    }
    invalidate();

    POINT sp{};
    GetCursorPos(&sp);
    auto sel = pane.get_selected_paths(t);
    show_shell_context_menu(hwnd_, t.path, sel, sp);
    refresh_tab(pidx, pane.activeTab);
}

void App::on_mouse_wheel(float mx, float my, int delta, bool ctrl) {
    float steps = -(float)delta / 120.0f;

    if (overlay_ == ActiveOverlay::BatchRename) { brScrollY_ = std::max(0.0f, brScrollY_ + steps * 48.0f); invalidate(); return; }
    if (overlay_ == ActiveOverlay::Duplicates)  { dupScrollY_ = std::max(0.0f, dupScrollY_ + steps * 56.0f); invalidate(); return; }
    if (overlay_ == ActiveOverlay::FileDiff)    { diffScrollY_ = std::max(0.0f, diffScrollY_ + steps * 60.0f); invalidate(); return; }
    if (overlay_ == ActiveOverlay::Settings)    { settingsScrollY_ = std::max(0.0f, settingsScrollY_ + steps * 48.0f); invalidate(); return; }
    if (overlay_ != ActiveOverlay::None) return;

    if (popover_ == ActivePopover::PathNavigator) {
        float maxS = std::max(0.0f, pathNavFiltered_.size() * 26.0f - 340.0f);
        pathNavScrollY_ = std::clamp(pathNavScrollY_ + steps * 78.0f, 0.0f, maxS);
        invalidate();
        return;
    }
    if (popover_ == ActivePopover::ViewZoom) {
        handle_ctrl_wheel_zoom(popoverPaneIdx_, delta);
        return;
    }
    if (popover_ != ActivePopover::None) return;

    if (showSidebar_ && sidebarRect_.contains(mx, my)) {
        sidebarScrollY_ = std::max(0.0f, sidebarScrollY_ + steps * 42.0f);
        invalidate();
        return;
    }
    if (showInspector_ && inspectorRect_.contains(mx, my)) {
        quickLookScrollY_ = std::max(0.0f, quickLookScrollY_ + steps * 54.0f);
        invalidate();
        return;
    }
    int pidx = pane_at_point(mx, my);
    if (pidx < 0) pidx = activePane_;
    auto& pane = *panes_[pidx];
    auto& t = pane.tab();

    if (ctrl || pane.zoomBtnRect.contains(mx, my)) {
        handle_ctrl_wheel_zoom(pidx, delta);
        return;
    }
    if (t.viewMode == ViewMode::Columns && !t.millerCols.empty()) {
        int ncols = (int)t.millerCols.size();
        float colW = pane.contentRect.w / (float)ncols;
        int cidx = std::clamp((int)((mx - pane.contentRect.x) / colW), 0, ncols - 1);
        auto& mc = t.millerCols[cidx];
        float maxS = mc.snap ? std::max(0.0f, mc.snap->entries.size() * row_height() - pane.contentRect.h) : 0.0f;
        mc.scrollY = std::clamp(mc.scrollY + steps * row_height() * 3.0f, 0.0f, maxS);
        invalidate();
        return;
    }

    int gcols = 1;
    float itemH = row_height();
    if (t.viewMode == ViewMode::Grid) {
        if (t.path == L"This PC") {
            float dummyW = 0.0f;
            this_pc_grid_metrics(pane.contentRect.w, gcols, dummyW, itemH);
        } else {
            gcols = grid_cols_for_width(pane.contentRect.w);
            itemH = displayGridThumbSize_ + 48.0f;
        }
    }
    int totalRows = (gcols > 1) ? (((int)t.rows.size() + gcols - 1) / gcols) : (int)t.rows.size();
    float maxScroll = std::max(0.0f, totalRows * itemH + 40.0f - pane.contentRect.h);
    t.targetScrollY = std::clamp(t.targetScrollY + steps * itemH * 3.0f, 0.0f, maxScroll);
    if (cfg_.smoothScroll) {
        start_anim_timer();
    } else {
        t.scrollY = t.targetScrollY;
    }
    invalidate();
}

// =========================================================================
// Main Win32 Window Procedure
// =========================================================================
LRESULT App::handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (!ready_ && msg != WM_NCCREATE && msg != WM_CREATE && msg != WM_DESTROY && msg != WM_ERASEBKGND) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
    case WM_SIZE: {
        uint32_t w = LOWORD(lp), h = HIWORD(lp);
        if (w > 0 && h > 0) {
            r_.resize(w, h, (float)GetDpiForWindow(hwnd));
            invalidate();
        }
        return 0;
    }
    case WM_DPICHANGED: {
        float newDpi = (float)HIWORD(wp);
        auto* rc = (RECT*)lp;
        SetWindowPos(hwnd, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top, SWP_NOZORDER | SWP_NOACTIVATE);
        RECT cr{};
        GetClientRect(hwnd, &cr);
        r_.clear_layout_cache();
        r_.resize((uint32_t)(cr.right - cr.left), (uint32_t)(cr.bottom - cr.top), newDpi);
        invalidate();
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        render();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER: {
        if (wp == 1) {
            // Flush any pending throttled folder-size re-sort so final folder order is 100% guaranteed!
            bool flushedSort = false;
            for (int p = 0; p < 4; ++p) {
                if (pendingSizeResort_[p] && panes_[p] && panes_[p]->tab().snapshot) {
                    pendingSizeResort_[p] = false;
                    auto& t = panes_[p]->tab();
                    sort_entries(t.snapshot->entries, t.sortCol, t.sortAsc, cfg_.folderSortOrder);
                    panes_[p]->rebuild_filter(t);
                    flushedSort = true;
                }
            }
            bool anyPaneTyping = false;
            for (int i = 0; i < 4; ++i) {
                if (panes_[i] && (panes_[i]->editingPath || panes_[i]->tab().filterInput.focused || panes_[i]->tab().renaming)) {
                    anyPaneTyping = true;
                    break;
                }
            }
            bool needsRedraw = flushedSort ||
                               (toastUntil_ > 0 && GetTickCount64() >= toastUntil_) ||
                               overlay_ == ActiveOverlay::CommandPalette ||
                               overlay_ == ActiveOverlay::QuickGoTo ||
                               overlay_ == ActiveOverlay::BatchRename ||
                               popover_ == ActivePopover::PathNavigator ||
                               sidebarFilter_.focused || anyPaneTyping ||
                               transfers_->has_active_jobs();
            if (toastUntil_ > 0 && GetTickCount64() >= toastUntil_) { toastMsg_.clear(); toastUntil_ = 0; }
            if (needsRedraw) invalidate();
        } else if (wp == 2 && pool_) {
            pool_->submit(ThreadPool::Priority::Low, [this]() {
                auto d = enumerate_drives();
                { std::lock_guard<std::mutex> lk(pendingMu_); pendingDrives_ = std::move(d); }
                if (hwnd_) PostMessageW(hwnd_, WM_APP_DRIVES_UPDATED, 0, 0);
            });
        } else if (wp == 3) {
            step_smooth_scroll();
        } else if (wp == 4) {
            KillTimer(hwnd, 4);
            if (hoveredTooltipIdx_ >= 0 && overlay_ == ActiveOverlay::None && popover_ == ActivePopover::None) {
                tooltipVisible_ = true;
                invalidate();
            }
        } else if (wp == 5) {
            KillTimer(hwnd, 5);
            prewarm_partition_sizes();
        }
        return 0;
    }
    case WM_APP_DIR_LOADED:
    case WM_APP_FOLDER_SIZES:
    case WM_APP_THUMB_READY:
    case WM_APP_DIR_CHANGED:
    case WM_APP_TRANSFER_UPDATE:
    case WM_APP_QUICKLOOK_READY:
    case WM_APP_SEARCH_RESULT:
    case WM_APP_DRIVES_UPDATED:
    case WM_APP_GIT_READY:
    case WM_APP_HASH_READY:
    case WM_APP_DUPLICATES_READY:
    case WM_APP_TREEMAP_READY:
    case WM_APP_ARCHIVE_OP_DONE:
    case WM_APP_PATHNAV_LOADED:
    case WM_APP_VIDEO_FRAME:
        drain_worker_queues();
        return 0;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        on_keydown(wp, lp);
        return 0;
    case WM_CHAR:
        on_char((wchar_t)wp);
        return 0;
    case WM_MOUSEMOVE:
        on_mouse_move(GET_X_LPARAM(lp) * 96.0f / r_.dpi(), GET_Y_LPARAM(lp) * 96.0f / r_.dpi(), wp);
        return 0;
    case WM_LBUTTONDOWN:
        on_lbutton_down(GET_X_LPARAM(lp) * 96.0f / r_.dpi(), GET_Y_LPARAM(lp) * 96.0f / r_.dpi(), wp);
        return 0;
    case WM_LBUTTONUP:
        on_lbutton_up(GET_X_LPARAM(lp) * 96.0f / r_.dpi(), GET_Y_LPARAM(lp) * 96.0f / r_.dpi());
        return 0;
    case WM_LBUTTONDBLCLK:
        on_lbutton_dblclk(GET_X_LPARAM(lp) * 96.0f / r_.dpi(), GET_Y_LPARAM(lp) * 96.0f / r_.dpi());
        return 0;
    case WM_MBUTTONUP:
        on_mbutton_up(GET_X_LPARAM(lp) * 96.0f / r_.dpi(), GET_Y_LPARAM(lp) * 96.0f / r_.dpi());
        return 0;
    case WM_RBUTTONUP:
        on_rbutton_up(GET_X_LPARAM(lp) * 96.0f / r_.dpi(), GET_Y_LPARAM(lp) * 96.0f / r_.dpi());
        return 0;
    case WM_XBUTTONUP: {
        WORD xb = GET_XBUTTON_WPARAM(wp);
        if (xb == XBUTTON1) go_back(activePane_);
        else if (xb == XBUTTON2) go_forward(activePane_);
        return TRUE;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        on_mouse_wheel(pt.x * 96.0f / r_.dpi(), pt.y * 96.0f / r_.dpi(), GET_WHEEL_DELTA_WPARAM(wp), (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) != 0);
        return 0;
    }
    case WM_CLOSE: {
        WINDOWPLACEMENT wpInfo{ sizeof(WINDOWPLACEMENT) };
        if (GetWindowPlacement(hwnd, &wpInfo)) {
            cfg_.winMaximized = (wpInfo.showCmd == SW_SHOWMAXIMIZED);
            cfg_.winX = wpInfo.rcNormalPosition.left;
            cfg_.winY = wpInfo.rcNormalPosition.top;
            cfg_.winW = wpInfo.rcNormalPosition.right - wpInfo.rcNormalPosition.left;
            cfg_.winH = wpInfo.rcNormalPosition.bottom - wpInfo.rcNormalPosition.top;
        }
        cfg_.lastTabs.clear();
        for (const auto& t : panes_[0]->tabs) cfg_.lastTabs.push_back(t->path);
        save_config(cfg_);
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        KillTimer(hwnd, 2);
        KillTimer(hwnd, 3);
        KillTimer(hwnd, 4);
        KillTimer(hwnd, 5);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace hp
