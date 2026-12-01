#pragma once
#include "fs_types.h"
#include <unordered_map>
#include <functional>
#include <atomic>

namespace hp {

// =========================================================================
// 1. Hardware-Accelerated CNG File Hashes (SHA-256 & MD5 via bcrypt.dll)
// =========================================================================
struct FileHashResult {
    std::wstring path;
    std::wstring sha256;
    std::wstring md5;
    uint64_t bytesHashed = 0;
    double elapsedMs = 0.0;
    bool ok = false;
    std::wstring error;
};

FileHashResult compute_file_hashes(const std::wstring& path, const std::atomic<uint64_t>* cancelGen = nullptr, uint64_t expectedGen = 0);

// =========================================================================
// 2. Fast 3-Stage Duplicate File Finder (Size -> 8KB Partial -> Full SHA-256)
// =========================================================================
struct DuplicateGroup {
    uint64_t fileSize = 0;
    std::wstring sha256;
    std::vector<std::wstring> paths;
    uint64_t wastedBytes() const { return paths.size() > 1 ? fileSize * (paths.size() - 1) : 0; }
};

struct DuplicateScanResult {
    std::wstring rootPath;
    uint64_t generation = 0;
    std::vector<DuplicateGroup> groups;
    uint64_t totalFilesScanned = 0;
    uint64_t totalWastedBytes = 0;
    double elapsedMs = 0.0;
    bool completed = false;
};

DuplicateScanResult find_duplicate_files(
    const std::wstring& rootPath,
    uint64_t generation,
    const std::atomic<uint64_t>* cancelGen
);

// =========================================================================
// 3. Squarified Disk Space Treemap Layout Engine
// =========================================================================
struct TreemapItem {
    std::wstring name;
    std::wstring fullPath;
    uint64_t size = 0;
    bool isDir = false;
    std::wstring category; // "dir", "video", "image", "audio", "archive", "code", "doc", "other"
    RectF rect{};
};

void compute_treemap_layout(std::vector<TreemapItem>& items, const RectF& bounds);

// =========================================================================
// 4. Git Repository Branch & File Status (UTF-8 / Arabic safe via -z)
// =========================================================================
struct GitRepoStatus {
    std::wstring dirPath;
    std::wstring repoRoot;
    std::wstring branch;
    std::unordered_map<std::wstring, GitStatus> fileStatuses; // lowercase full path -> status
    bool isRepo = false;
};

GitRepoStatus query_git_status(const std::wstring& dirPath);

// =========================================================================
// 5. Native Archive Compress & Extract (ZIP/7z/RAR/TAR via Windows tar.exe)
// =========================================================================
struct ArchiveOpResult {
    bool ok = false;
    std::wstring message;
    std::wstring outputPath;
};

ArchiveOpResult compress_paths_to_zip(const std::vector<std::wstring>& paths, const std::wstring& destZipPath);
ArchiveOpResult extract_archive_to_dir(const std::wstring& archivePath, const std::wstring& destDir);
std::wstring extract_single_zip_member_to_temp(const std::wstring& archivePath, const std::wstring& internalPath);

// =========================================================================
// 6. Terminal Launcher & UAC Administrator Elevation
// =========================================================================
bool open_terminal_here(const std::wstring& dirPath);
bool is_process_elevated();
bool relaunch_as_admin(const std::wstring& currentPath);

// =========================================================================
// 7. Side-by-Side Text File Diff Engine (Arabic / UTF-8 / UTF-16 safe)
// =========================================================================
enum class DiffRowKind : uint8_t { Equal = 0, Added, Removed, Modified };

struct DiffRow {
    DiffRowKind kind = DiffRowKind::Equal;
    int leftLineNo = 0;  // 0 if blank
    int rightLineNo = 0; // 0 if blank
    std::wstring leftText;
    std::wstring rightText;
};

struct FileDiffResult {
    std::wstring leftPath;
    std::wstring rightPath;
    std::wstring leftName;
    std::wstring rightName;
    std::vector<DiffRow> rows;
    int addedCount = 0;
    int removedCount = 0;
    int modifiedCount = 0;
    std::wstring error;
};

FileDiffResult compute_text_diff(const std::wstring& leftPath, const std::wstring& rightPath);

// =========================================================================
// 8. Quick Look Audio Preview Player (WinMM MCI, non-blocking)
// =========================================================================
class AudioPreviewPlayer {
public:
    AudioPreviewPlayer() = default;
    ~AudioPreviewPlayer() { stop(); }

    bool play(const std::wstring& path);
    void toggle_pause();
    void stop();
    bool is_playing() const { return playing_ && !paused_; }
    bool is_active() const { return playing_; }
    bool is_paused() const { return paused_; }
    std::wstring current_path() const { return currentPath_; }
    // Returns [positionMs, durationMs]
    std::pair<uint64_t, uint64_t> get_progress() const;

private:
    bool playing_ = false;
    bool paused_ = false;
    std::wstring currentPath_;
};

} // namespace hp
