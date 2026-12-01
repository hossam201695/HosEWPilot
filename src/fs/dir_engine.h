#pragma once
#include "fs_types.h"
#include "../core/config.h"
#include "../core/thread_pool.h"
#include <functional>

namespace hp {

// Enumerate logical drives with labels, free/total space, and SSD/HDD detection
std::vector<DriveInfo> enumerate_drives();
// Build an instant 0.0ms DirSnapshot for "This PC" from already-enumerated drives
std::shared_ptr<DirSnapshot> make_this_pc_snapshot(const std::vector<DriveInfo>& drives, uint64_t generation);

// Enumerate standard Windows user places (This PC, User Home, Desktop, Downloads, Documents, Music, Pictures, Videos, Recycle Bin)
std::vector<KnownPlace> enumerate_known_places();

// Fast directory enumeration using FindFirstFileExW + FIND_FIRST_EX_LARGE_FETCH.
// Supports optional recursive subfolder flattening (Toggle Subfolders Ctrl+E).
std::shared_ptr<DirSnapshot> enumerate_directory(
    const std::wstring& path,
    uint64_t generation,
    bool showHidden,
    bool showSystem,
    SortColumn sortCol,
    bool sortAsc,
    const std::atomic<uint64_t>* cancelGen = nullptr,
    FolderSortOrder folderOrder = FolderSortOrder::FoldersFirst,
    bool flattenSubfolders = false
);

// Sort an existing entry vector using fast inline natural comparator & configurable folder order
void sort_entries(std::vector<FileEntry>& entries, SortColumn col, bool asc, FolderSortOrder folderOrder = FolderSortOrder::FoldersFirst);

// O(N) instant reverse when toggling same sort column Asc <-> Desc
void flip_sorted_entries(std::vector<FileEntry>& entries, FolderSortOrder folderOrder = FolderSortOrder::FoldersFirst);

// Thread-safe in-memory + persistent disk Folder Size Cache (instant 0ms revisit & cold-boot partitions!)
struct CachedFolderSize {
    uint64_t totalBytes = 0;
    uint64_t fileCount = 0;
    uint64_t dirCount = 0;
    uint64_t dirWriteTime = 0; // FILETIME packed for stale detection
};
void folder_size_cache_load_disk();
void folder_size_cache_save_disk();
bool folder_size_cache_get(const std::wstring& folderPath, CachedFolderSize& out, uint64_t expectedWriteTime = 0);
void folder_size_cache_put(const std::wstring& folderPath, const CachedFolderSize& val);
void folder_size_cache_invalidate_dir(const std::wstring& changedDir);

// Instant Arabic-normalized & fuzzy filter with match character positions for highlight
std::vector<FilteredRow> filter_entries(const std::vector<FileEntry>& entries, const std::wstring& query);

// Compute recursive folder size & counts (skips reparse points and cloud-only placeholders without downloading!)
struct FolderSizeResult {
    std::wstring folderPath;
    uint64_t totalBytes = 0;
    uint64_t fileCount = 0;
    uint64_t dirCount = 0;
    bool completed = false;
};

FolderSizeResult compute_folder_size(
    const std::wstring& folderPath,
    const std::atomic<uint64_t>* cancelGen,
    uint64_t expectedGen
);

// Recursive background file search (with Arabic normalization + cancellation)
void search_directory_recursive(
    const std::wstring& rootPath,
    const std::wstring& query,
    bool showHidden,
    const std::atomic<uint64_t>* cancelGen,
    uint64_t expectedGen,
    const std::function<void(std::vector<FileEntry>&& batch, bool done)>& onBatch
);

// Live overlapped ReadDirectoryChangesW watcher for instant UI updates
class DirWatcher {
public:
    DirWatcher() = default;
    ~DirWatcher() { stop(); }
    DirWatcher(const DirWatcher&) = delete;
    DirWatcher& operator=(const DirWatcher&) = delete;

    void watch(const std::wstring& path, std::function<void(const std::wstring&)> onChanged);
    void stop();
    std::wstring current_path() const;

private:
    std::mutex mu_;
    std::wstring path_;
    std::thread thread_;
    UniqueHandle stopEvent_;
};

} // namespace hp
