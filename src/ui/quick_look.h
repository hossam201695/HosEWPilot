#pragma once
#include "../core/types.h"
#include "../fs/fs_types.h"
#include "../fs/shell_interop.h"
#include "../render/d2d_renderer.h"

namespace hp {

enum class PreviewKind : int {
    None = 0,
    Loading,
    Folder,
    Image,
    Text,
    Archive,
    MediaOrDoc,
    Hex,
    CloudPlaceholder,
    Error
};

struct ZipEntryInfo {
    std::wstring name;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    bool isDir = false;
};

struct QuickLookData {
    std::wstring path;
    std::wstring name;
    std::wstring typeLabel;
    std::wstring sizeText;
    std::wstring modText;
    std::wstring encodingLabel;
    uint64_t generation = 0;
    PreviewKind kind = PreviewKind::None;

    BgraImage imageData; // decoded WIC image or high-res Shell preview (PDF/video/PSD/Office)
    uint32_t origImgW = 0, origImgH = 0;

    std::vector<std::wstring> textLines;
    std::vector<std::wstring> hexLines;
    std::vector<ZipEntryInfo> zipEntries;
    std::vector<std::pair<std::wstring, std::wstring>> metadata;
    std::wstring message;

    // Audio / Video playback & on-demand CNG checksums
    bool isAudio = false;
    bool isVideo = false;
    double videoDurationSec = 0.0;
    double videoSeekFrac = 0.12;
    bool isVirtualZipMember = false;
    std::wstring localPreviewPath; // real disk path (or extracted temp path for virtual ZIP member)
    bool hashLoading = false;
    std::wstring sha256;
    std::wstring md5;
    double hashElapsedMs = 0.0;
};

// Runs on background media thread — never blocks UI, never hydrates OneDrive cloud-only files!
std::shared_ptr<QuickLookData> load_quick_look_async(const FileEntry& entry, uint64_t generation, double videoSeekFrac = 0.12);
// On-demand fast 4KB hex + ASCII dump for the Inspector's Hex preview tab
std::vector<std::wstring> load_hex_dump_lines(const std::wstring& path, size_t maxBytes = 4096);

} // namespace hp
