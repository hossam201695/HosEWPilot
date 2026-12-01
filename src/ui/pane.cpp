#include "pane.h"

namespace hp {

void PaneState::rebuild_tree_flat(TabState& t) {
    t.treeFlatEntries.clear();
    if (!t.snapshot) return;

    std::function<void(const std::vector<FileEntry>&, int)> emit = [&](const std::vector<FileEntry>& list, int depth) {
        for (const auto& e : list) {
            FileEntry copy = e;
            copy.treeDepth = depth;
            bool exp = copy.isDir && t.expandedDirs.count(copy.fullPath) > 0;
            copy.treeExpanded = exp;
            t.treeFlatEntries.push_back(copy);
            if (exp && depth < 6) {
                auto it = t.treeChildCache.find(copy.fullPath);
                if (it != t.treeChildCache.end() && it->second) {
                    emit(it->second->entries, depth + 1);
                }
            }
        }
    };
    emit(t.snapshot->entries, 0);
}

void PaneState::rebuild_filter(TabState& t) {
    if (t.viewMode == ViewMode::Tree) {
        rebuild_tree_flat(t);
    }
    const auto& entries = t.active_entries();
    auto rawRows = filter_entries(entries, t.filterInput.text);
    if (!t.showFolders || !t.showFiles) {
        t.rows.clear();
        t.rows.reserve(rawRows.size());
        for (auto& r : rawRows) {
            const auto& e = entries[r.entryIdx];
            if (e.isDrive) { t.rows.push_back(std::move(r)); continue; }
            if (e.isDir && !t.showFolders) continue;
            if (!e.isDir && !t.showFiles) continue;
            t.rows.push_back(std::move(r));
        }
    } else {
        t.rows = std::move(rawRows);
    }
    clamp_cursor(t);
}

void PaneState::clamp_cursor(TabState& t) {
    if (t.rows.empty()) {
        t.cursorRow = 0;
        t.anchorRow = 0;
        return;
    }
    t.cursorRow = std::clamp(t.cursorRow, 0, (int)t.rows.size() - 1);
    t.anchorRow = std::clamp(t.anchorRow, 0, (int)t.rows.size() - 1);
}

void PaneState::ensure_cursor_visible(TabState& t, float rowHeight, float viewportH, int gridCols, bool smooth) {
    if (t.rows.empty() || viewportH <= 1.0f || rowHeight <= 1.0f) return;
    int visRow = (gridCols > 1) ? (t.cursorRow / gridCols) : t.cursorRow;
    float itemTop = visRow * rowHeight;
    float itemBot = itemTop + rowHeight;
    if (itemTop < t.targetScrollY) {
        t.targetScrollY = itemTop;
    } else if (itemBot > t.targetScrollY + viewportH) {
        t.targetScrollY = itemBot - viewportH;
    }
    int totalRows = (gridCols > 1) ? (((int)t.rows.size() + gridCols - 1) / gridCols) : (int)t.rows.size();
    float maxScroll = std::max(0.0f, totalRows * rowHeight - viewportH);
    t.targetScrollY = std::clamp(t.targetScrollY, 0.0f, maxScroll);
    if (!smooth) t.scrollY = t.targetScrollY;
}

const FileEntry* PaneState::get_cursor_entry(const TabState& t) const {
    const auto& entries = t.active_entries();
    if (t.rows.empty() || t.cursorRow < 0 || t.cursorRow >= (int)t.rows.size()) return nullptr;
    uint32_t idx = t.rows[t.cursorRow].entryIdx;
    if (idx >= entries.size()) return nullptr;
    return &entries[idx];
}

std::vector<std::wstring> PaneState::get_selected_paths(const TabState& t) const {
    std::vector<std::wstring> out;
    const auto& entries = t.active_entries();
    if (!t.selectedPaths.empty()) {
        for (const auto& r : t.rows) {
            const auto& e = entries[r.entryIdx];
            if (t.selectedPaths.count(e.fullPath) > 0 && !e.isDrive) {
                out.push_back(e.fullPath);
            }
        }
    }
    if (out.empty()) {
        if (const FileEntry* ce = get_cursor_entry(t); ce && !ce->isDrive) {
            out.push_back(ce->fullPath);
        }
    }
    return out;
}

void PaneState::select_single(TabState& t, int rowIdx) {
    if (t.rows.empty()) return;
    rowIdx = std::clamp(rowIdx, 0, (int)t.rows.size() - 1);
    t.cursorRow = rowIdx;
    t.anchorRow = rowIdx;
    t.selectedPaths.clear();
    const auto& entries = t.active_entries();
    t.selectedPaths.insert(entries[t.rows[rowIdx].entryIdx].fullPath);
}

void PaneState::toggle_select(TabState& t, int rowIdx) {
    if (t.rows.empty()) return;
    rowIdx = std::clamp(rowIdx, 0, (int)t.rows.size() - 1);
    t.cursorRow = rowIdx;
    t.anchorRow = rowIdx;
    const auto& entries = t.active_entries();
    const auto& p = entries[t.rows[rowIdx].entryIdx].fullPath;
    if (t.selectedPaths.count(p)) t.selectedPaths.erase(p);
    else t.selectedPaths.insert(p);
}

void PaneState::select_range(TabState& t, int toRow) {
    if (t.rows.empty()) return;
    toRow = std::clamp(toRow, 0, (int)t.rows.size() - 1);
    t.cursorRow = toRow;
    t.selectedPaths.clear();
    int lo = std::min(t.anchorRow, toRow);
    int hi = std::max(t.anchorRow, toRow);
    const auto& entries = t.active_entries();
    for (int i = lo; i <= hi; ++i) {
        t.selectedPaths.insert(entries[t.rows[i].entryIdx].fullPath);
    }
}

void PaneState::select_all(TabState& t) {
    t.selectedPaths.clear();
    const auto& entries = t.active_entries();
    for (const auto& r : t.rows) {
        t.selectedPaths.insert(entries[r.entryIdx].fullPath);
    }
}

} // namespace hp
