#pragma once
#include "../core/types.h"
#include <atomic>
#include <unordered_map>

namespace hp {

enum class CloudStatus : uint8_t {
    None = 0,
    CloudOnly,        // Online-only OneDrive/Cloud placeholder (do NOT hydrate!)
    LocallyAvailable, // Synced locally
    AlwaysAvailable   // Pinned offline
};

enum class GitStatus : uint8_t {
    None = 0,
    Modified,
    Added,
    Untracked,
    Deleted,
    Renamed,
    Conflict
};

enum class SortColumn : int {
    Name = 0,
    Type = 1,
    Modified = 2,
    Size = 3,
    Created = 4,
    Extension = 5,
    Attributes = 6
};

struct FileEntry {
    std::wstring name;
    std::wstring fullPath;
    std::wstring normName;   // Arabic + case normalized for instant filtering
    std::wstring ext;        // lowercase without dot
    std::wstring typeLabel;  // e.g. "File folder", "MP4 Video", "PNG Image"
    std::wstring modText;    // pre-formatted modified date
    std::wstring createdText;// pre-formatted created date
    std::wstring attrText;   // e.g. "R H S A"
    std::wstring sizeText;   // pre-formatted size or "--"

    uint64_t size = 0;
    uint64_t folderFiles = 0;
    uint64_t folderSubdirs = 0;
    bool folderSizeComputed = false;

    FILETIME modified{};
    FILETIME created{};
    DWORD attributes = 0;
    CloudStatus cloud = CloudStatus::None;
    GitStatus gitStatus = GitStatus::None;

    bool isDir = false;
    bool isHidden = false;
    bool isSystem = false;
    bool isReparse = false;
    bool isDrive = false;

    // For Virtual ZIP Archive browsing
    bool isVirtualZipEntry = false;
    std::wstring zipArchivePath;
    std::wstring zipInternalPath;

    // For Tree View mode
    int treeDepth = 0;
    bool treeExpanded = false;

    // For Drive entries in "This PC"
    uint64_t driveTotal = 0;
    uint64_t driveFree = 0;
    bool driveIsSsd = true;
    std::wstring driveFs;
    std::wstring driveTypeName;
};

struct DriveInfo {
    std::wstring root;   // e.g. L"C:\\"
    std::wstring label;  // e.g. L"Local Disk (C:)"
    std::wstring fsName; // e.g. L"NTFS"
    uint64_t totalBytes = 0;
    uint64_t freeBytes = 0;
    UINT driveType = DRIVE_FIXED;
    bool isSsd = true;
};

struct KnownPlace {
    std::wstring name;
    std::wstring path;
    std::wstring iconTag;
};

struct DirSnapshot {
    std::wstring path;
    uint64_t generation = 0;
    std::vector<FileEntry> entries;
    std::wstring errorMsg;
    uint64_t totalFileBytes = 0;
    uint64_t maxEntrySize = 0;
    uint32_t dirCount = 0;
    uint32_t fileCount = 0;
    double loadMs = 0.0;
    bool isVirtualZip = false;
    std::wstring gitBranch;
};

inline std::wstring format_attributes(DWORD attr) {
    std::wstring s;
    if (attr & FILE_ATTRIBUTE_READONLY) s += L'R';
    if (attr & FILE_ATTRIBUTE_HIDDEN)   s += L'H';
    if (attr & FILE_ATTRIBUTE_SYSTEM)   s += L'S';
    if (attr & FILE_ATTRIBUTE_ARCHIVE)  s += L'A';
    if (attr & FILE_ATTRIBUTE_COMPRESSED) s += L'C';
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) s += L'L';
    return s.empty() ? L"--" : s;
}

struct FilteredRow {
    uint32_t entryIdx = 0;
    int score = 0;
    std::vector<uint32_t> matchPositions; // character indices in FileEntry::name for highlight!
};

inline CloudStatus detect_cloud_status(DWORD attr) {
    // Win10/11 Cloud Filter attributes (never opens or hydrates files!)
    constexpr DWORD kRecallOnOpen       = 0x00040000; // FILE_ATTRIBUTE_RECALL_ON_OPEN
    constexpr DWORD kRecallOnDataAccess = 0x00400000; // FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS
    constexpr DWORD kPinned             = 0x00080000; // FILE_ATTRIBUTE_PINNED
    constexpr DWORD kUnpinned           = 0x00100000; // FILE_ATTRIBUTE_UNPINNED
    if ((attr & kRecallOnDataAccess) || (attr & kRecallOnOpen) || (attr & FILE_ATTRIBUTE_OFFLINE)) {
        return CloudStatus::CloudOnly;
    }
    if (attr & kPinned) return CloudStatus::AlwaysAvailable;
    if (attr & kUnpinned) return CloudStatus::LocallyAvailable;
    return CloudStatus::None;
}

inline std::wstring friendly_type_label(bool isDir, const std::wstring& ext) {
    if (isDir) return L"File folder";
    if (ext.empty()) return L"File";
    if (ext == L"mp4" || ext == L"mov" || ext == L"mkv" || ext == L"avi" || ext == L"webm") return L"Video (" + ext + L")";
    if (ext == L"mp3" || ext == L"wav" || ext == L"flac" || ext == L"aac" || ext == L"ogg" || ext == L"m4a") return L"Audio (" + ext + L")";
    if (ext == L"png" || ext == L"jpg" || ext == L"jpeg" || ext == L"webp" || ext == L"gif" || ext == L"bmp" || ext == L"svg" || ext == L"ico" || ext == L"tif" || ext == L"tiff") return L"Image (" + ext + L")";
    if (ext == L"prproj") return L"Premiere Pro Project";
    if (ext == L"aep") return L"After Effects Project";
    if (ext == L"psd") return L"Photoshop Document";
    if (ext == L"ai") return L"Illustrator Artwork";
    if (ext == L"mogrt") return L"Motion Graphics Template";
    if (ext == L"pdf") return L"PDF Document";
    if (ext == L"zip" || ext == L"rar" || ext == L"7z" || ext == L"tar" || ext == L"gz") return L"Archive (" + ext + L")";
    if (ext == L"exe") return L"Application";
    if (ext == L"dll") return L"System Library";
    if (ext == L"txt" || ext == L"md" || ext == L"log") return L"Text Document";
    if (ext == L"json" || ext == L"xml" || ext == L"yaml" || ext == L"yml" || ext == L"ini" || ext == L"toml") return L"Config (" + ext + L")";
    if (ext == L"cpp" || ext == L"h" || ext == L"hpp" || ext == L"c" || ext == L"rs" || ext == L"py" || ext == L"js" || ext == L"ts" || ext == L"tsx" || ext == L"jsx" || ext == L"html" || ext == L"css") return L"Source (" + ext + L")";
    if (ext == L"doc" || ext == L"docx") return L"Word Document";
    if (ext == L"xls" || ext == L"xlsx" || ext == L"csv") return L"Spreadsheet";
    if (ext == L"ppt" || ext == L"pptx") return L"Presentation";
    if (ext == L"lnk") return L"Shortcut";
    std::wstring up = ext;
    for (auto& c : up) c = (wchar_t)towupper(c);
    return up + L" File";
}

inline std::wstring display_name_of(const FileEntry& e, bool showExtensions) {
    if (showExtensions || e.isDir || e.isDrive) return e.name;
    size_t dot = e.name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) return e.name.substr(0, dot);
    return e.name;
}

inline bool is_recent_filetime(const FILETIME& ft, uint64_t nowFt100ns) {
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    if (t == 0 || t > nowFt100ns) return false;
    constexpr uint64_t k24Hours100ns = 24ULL * 3600ULL * 10000000ULL;
    return (nowFt100ns - t) <= k24Hours100ns;
}

} // namespace hp
