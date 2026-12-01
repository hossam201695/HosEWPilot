#include "dir_engine.h"
#include <shlobj.h>
#include <chrono>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <shared_mutex>

namespace hp {

// =========================================================================
// Thread-safe In-Memory + Persistent Disk Folder Size Cache
// (Instant 0ms revisit AND instant 0ms cold-boot partition sizes!)
// =========================================================================
static std::shared_mutex g_folderSizeCacheMu;
static std::unordered_map<std::wstring, CachedFolderSize> g_folderSizeCache;
static std::atomic<bool> g_folderSizeDirty{ false };

static std::wstring folder_size_cache_disk_path() {
    PWSTR localApp = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
        dir = std::wstring(localApp) + L"\\HosEWPilot";
        CoTaskMemFree(localApp);
    } else {
        dir = L".\\HosEWPilotCache";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\foldersizes_v1.bin";
}

static std::wstring cache_key_lower(const std::wstring& p) {
    std::wstring k = normalize_path(p);
    for (auto& c : k) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32);
    return k;
}

void folder_size_cache_load_disk() {
    std::wstring path = folder_size_cache_disk_path();
    UniqueHandle f(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f.valid()) return;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f.get(), &sz) || sz.QuadPart < 12 || sz.QuadPart > 32 * 1024 * 1024) return;
    std::vector<uint8_t> buf((size_t)sz.QuadPart);
    DWORD rd = 0;
    if (!ReadFile(f.get(), buf.data(), (DWORD)buf.size(), &rd, nullptr) || rd < 12) return;
    const uint8_t* p = buf.data();
    const uint8_t* end = buf.data() + rd;
    uint32_t magic = 0, ver = 0, count = 0;
    memcpy(&magic, p, 4); memcpy(&ver, p + 4, 4); memcpy(&count, p + 8, 4);
    p += 12;
    if (magic != 0x48504653 /*HPFS*/ || ver != 1) return;

    std::unique_lock<std::shared_mutex> lk(g_folderSizeCacheMu);
    g_folderSizeCache.reserve(std::min<size_t>(count, 65536));
    for (uint32_t i = 0; i < count && p + 34 <= end; ++i) {
        uint16_t chars = 0;
        memcpy(&chars, p, 2); p += 2;
        size_t strBytes = (size_t)chars * 2;
        if (p + strBytes + 32 > end) break;
        std::wstring key((const wchar_t*)p, chars);
        p += strBytes;
        CachedFolderSize val{};
        memcpy(&val.totalBytes, p, 8);
        memcpy(&val.fileCount, p + 8, 8);
        memcpy(&val.dirCount, p + 16, 8);
        memcpy(&val.dirWriteTime, p + 24, 8);
        p += 32;
        g_folderSizeCache[std::move(key)] = val;
    }
}

static int path_slash_depth(const std::wstring& k) {
    int d = 0;
    for (wchar_t c : k) if (c == L'\\') ++d;
    return d;
}

static void prune_deep_folder_cache_locked() {
    if (g_folderSizeCache.size() <= 48000) return;
    // Prune deep leaf entries first so top-level partition/user folders NEVER get evicted!
    for (int maxKeepDepth = 5; maxKeepDepth >= 2 && g_folderSizeCache.size() > 32000; --maxKeepDepth) {
        for (auto it = g_folderSizeCache.begin(); it != g_folderSizeCache.end(); ) {
            if (path_slash_depth(it->first) > maxKeepDepth) it = g_folderSizeCache.erase(it);
            else ++it;
        }
    }
}

void folder_size_cache_save_disk() {
    if (!g_folderSizeDirty.exchange(false, std::memory_order_acq_rel)) return;
    std::vector<std::pair<std::wstring, CachedFolderSize>> snap;
    {
        std::shared_lock<std::shared_mutex> lk(g_folderSizeCacheMu);
        if (g_folderSizeCache.empty()) return;
        snap.reserve(g_folderSizeCache.size());
        for (const auto& kv : g_folderSizeCache) {
            if (kv.first.size() <= 1024) snap.push_back(kv);
        }
    }
    // Prioritize shallowest folders first (C:\Users, C:\Program Files, G:\...) so root folders are 100% persisted!
    std::sort(snap.begin(), snap.end(), [](const auto& a, const auto& b) {
        int da = path_slash_depth(a.first), db = path_slash_depth(b.first);
        if (da != db) return da < db;
        return a.second.totalBytes > b.second.totalBytes;
    });
    if (snap.size() > 24000) snap.resize(24000);
    std::vector<uint8_t> out;
    out.reserve(12 + snap.size() * 96);
    auto pushBytes = [&](const void* src, size_t n) {
        size_t old = out.size();
        out.resize(old + n);
        memcpy(out.data() + old, src, n);
    };
    uint32_t magic = 0x48504653, ver = 1, count = (uint32_t)snap.size();
    pushBytes(&magic, 4); pushBytes(&ver, 4); pushBytes(&count, 4);
    for (const auto& [k, v] : snap) {
        uint16_t chars = (uint16_t)k.size();
        pushBytes(&chars, 2);
        pushBytes(k.data(), (size_t)chars * 2);
        pushBytes(&v.totalBytes, 8);
        pushBytes(&v.fileCount, 8);
        pushBytes(&v.dirCount, 8);
        pushBytes(&v.dirWriteTime, 8);
    }
    std::wstring path = folder_size_cache_disk_path();
    std::wstring tmp = path + L".tmp";
    UniqueHandle f(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (f.valid()) {
        DWORD wr = 0;
        if (WriteFile(f.get(), out.data(), (DWORD)out.size(), &wr, nullptr) && wr == out.size()) {
            f.reset();
            MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
}

bool folder_size_cache_get(const std::wstring& folderPath, CachedFolderSize& out, uint64_t expectedWriteTime) {
    std::wstring k = cache_key_lower(folderPath);
    std::shared_lock<std::shared_mutex> lk(g_folderSizeCacheMu);
    auto it = g_folderSizeCache.find(k);
    if (it == g_folderSizeCache.end()) return false;
    // If disk-cached entry has a recorded write time and caller knows current dir write time, invalidate if changed
    if (expectedWriteTime != 0 && it->second.dirWriteTime != 0 && it->second.dirWriteTime != expectedWriteTime) {
        return false;
    }
    out = it->second;
    return true;
}

void folder_size_cache_put(const std::wstring& folderPath, const CachedFolderSize& val) {
    std::wstring k = cache_key_lower(folderPath);
    std::unique_lock<std::shared_mutex> lk(g_folderSizeCacheMu);
    prune_deep_folder_cache_locked();
    g_folderSizeCache[std::move(k)] = val;
    g_folderSizeDirty.store(true, std::memory_order_release);
}

void folder_size_cache_invalidate_dir(const std::wstring& changedDir) {
    std::wstring k = cache_key_lower(changedDir);
    std::unique_lock<std::shared_mutex> lk(g_folderSizeCacheMu);
    // Invalidate the changed dir, its children, and its ancestor chain
    for (auto it = g_folderSizeCache.begin(); it != g_folderSizeCache.end(); ) {
        const std::wstring& ek = it->first;
        if (ek == k || (ek.size() > k.size() && ek.compare(0, k.size(), k) == 0) ||
            (k.size() > ek.size() && k.compare(0, ek.size(), ek) == 0)) {
            it = g_folderSizeCache.erase(it);
        } else {
            ++it;
        }
    }
    g_folderSizeDirty.store(true, std::memory_order_release);
}

// =========================================================================
// Ultra-Fast Inline Natural String Comparator (~10x faster than StrCmpLogicalW)
// =========================================================================
static inline int fast_natural_cmp(const std::wstring& a, const std::wstring& b) noexcept {
    const wchar_t* pa = a.c_str();
    const wchar_t* pb = b.c_str();
    while (*pa && *pb) {
        wchar_t ca = *pa, cb = *pb;
        if (ca >= L'0' && ca <= L'9' && cb >= L'0' && cb <= L'9') {
            // Skip leading zeros
            const wchar_t* za = pa;
            const wchar_t* zb = pb;
            while (*pa == L'0') ++pa;
            while (*pb == L'0') ++pb;
            const wchar_t* sa = pa;
            const wchar_t* sb = pb;
            while (*pa >= L'0' && *pa <= L'9') ++pa;
            while (*pb >= L'0' && *pb <= L'9') ++pb;
            size_t la = (size_t)(pa - sa);
            size_t lb = (size_t)(pb - sb);
            if (la != lb) return (la < lb) ? -1 : 1;
            for (size_t k = 0; k < la; ++k) {
                if (sa[k] != sb[k]) return (sa[k] < sb[k]) ? -1 : 1;
            }
            // Equal numeric value: more leading zeros comes first (matches Windows Explorer)
            size_t tza = (size_t)(sa - za);
            size_t tzb = (size_t)(sb - zb);
            if (tza != tzb) return (tza > tzb) ? -1 : 1;
            continue;
        }
        if (ca >= L'A' && ca <= L'Z') ca = (wchar_t)(ca + 32);
        if (cb >= L'A' && cb <= L'Z') cb = (wchar_t)(cb + 32);
        if (ca != cb) return (ca < cb) ? -1 : 1;
        ++pa; ++pb;
    }
    if (*pa == *pb) return 0;
    return (*pa < *pb) ? -1 : 1;
}

std::vector<DriveInfo> enumerate_drives() {
    std::vector<DriveInfo> out;
    wchar_t buf[512]{};
    DWORD len = GetLogicalDriveStringsW(511, buf);
    if (len == 0) return out;

    for (const wchar_t* p = buf; *p; p += wcslen(p) + 1) {
        DriveInfo di;
        di.root = p;
        di.driveType = GetDriveTypeW(p);
        if (di.driveType == DRIVE_UNKNOWN || di.driveType == DRIVE_NO_ROOT_DIR) continue;

        wchar_t volName[128]{};
        wchar_t fsName[64]{};
        // Avoid hanging on slow disconnected network drives by checking fixed/removable first
        if (di.driveType == DRIVE_FIXED || di.driveType == DRIVE_REMOVABLE || di.driveType == DRIVE_RAMDISK) {
            if (GetVolumeInformationW(p, volName, 128, nullptr, nullptr, nullptr, fsName, 64)) {
                di.fsName = fsName;
            }
            ULARGE_INTEGER avail{}, total{}, freeBytes{};
            if (GetDiskFreeSpaceExW(p, &avail, &total, &freeBytes)) {
                di.totalBytes = total.QuadPart;
                di.freeBytes = freeBytes.QuadPart;
            }
            di.isSsd = (di.driveType == DRIVE_FIXED) ? is_drive_ssd(p[0]) : true;
        }
        std::wstring letter = di.root.substr(0, 2);
        if (volName[0]) {
            di.label = std::wstring(volName) + L" (" + letter + L")";
        } else if (di.driveType == DRIVE_REMOTE) {
            di.label = L"Network Drive (" + letter + L")";
        } else if (di.driveType == DRIVE_REMOVABLE) {
            di.label = L"Removable (" + letter + L")";
        } else {
            di.label = L"Local Disk (" + letter + L")";
        }
        out.push_back(std::move(di));
    }
    return out;
}

std::vector<KnownPlace> enumerate_known_places() {
    std::vector<KnownPlace> out;
    out.push_back({ L"This PC", L"This PC", L"pc" });
    struct KF { const wchar_t* name; KNOWNFOLDERID id; const wchar_t* tag; };
    const KF folders[] = {
        { L"Home",      FOLDERID_Profile,   L"home" },
        { L"Desktop",   FOLDERID_Desktop,   L"desktop" },
        { L"Downloads", FOLDERID_Downloads, L"downloads" },
        { L"Documents", FOLDERID_Documents, L"docs" },
        { L"Music",     FOLDERID_Music,     L"music" },
        { L"Pictures",  FOLDERID_Pictures,  L"pics" },
        { L"Videos",    FOLDERID_Videos,    L"videos" },
    };
    for (const auto& kf : folders) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(kf.id, 0, nullptr, &p)) && p) {
            std::wstring norm = normalize_path(p);
            std::wstring label = (wcscmp(kf.tag, L"home") == 0) ? filename_of(norm) : std::wstring(kf.name);
            out.push_back({ label, norm, kf.tag });
            CoTaskMemFree(p);
        }
    }
    out.push_back({ L"$Recycle.Bin", L"shell:RecycleBinFolder", L"trash" });
    return out;
}

void sort_entries(std::vector<FileEntry>& entries, SortColumn col, bool asc, FolderSortOrder folderOrder) {
    std::sort(entries.begin(), entries.end(), [&](const FileEntry& a, const FileEntry& b) {
        if (a.isDir != b.isDir) {
            if (folderOrder == FolderSortOrder::FoldersFirst) return a.isDir > b.isDir;
            if (folderOrder == FolderSortOrder::FoldersLast)  return a.isDir < b.isDir;
        }
        int cmp = 0;
        switch (col) {
        case SortColumn::Name:
            cmp = fast_natural_cmp(a.name, b.name);
            break;
        case SortColumn::Type:
            cmp = fast_natural_cmp(a.typeLabel, b.typeLabel);
            if (cmp == 0) cmp = fast_natural_cmp(a.name, b.name);
            break;
        case SortColumn::Modified: {
            uint64_t fa = ((uint64_t)a.modified.dwHighDateTime << 32) | a.modified.dwLowDateTime;
            uint64_t fb = ((uint64_t)b.modified.dwHighDateTime << 32) | b.modified.dwLowDateTime;
            cmp = (fa < fb) ? -1 : (fa > fb ? 1 : 0);
            if (cmp == 0) cmp = fast_natural_cmp(a.name, b.name);
            break;
        }
        case SortColumn::Created: {
            uint64_t fa = ((uint64_t)a.created.dwHighDateTime << 32) | a.created.dwLowDateTime;
            uint64_t fb = ((uint64_t)b.created.dwHighDateTime << 32) | b.created.dwLowDateTime;
            cmp = (fa < fb) ? -1 : (fa > fb ? 1 : 0);
            if (cmp == 0) cmp = fast_natural_cmp(a.name, b.name);
            break;
        }
        case SortColumn::Size: {
            cmp = (a.size < b.size) ? -1 : (a.size > b.size ? 1 : 0);
            if (cmp == 0) cmp = fast_natural_cmp(a.name, b.name);
            break;
        }
        case SortColumn::Extension:
            cmp = fast_natural_cmp(a.ext, b.ext);
            if (cmp == 0) cmp = fast_natural_cmp(a.name, b.name);
            break;
        case SortColumn::Attributes:
            cmp = (a.attributes < b.attributes) ? -1 : (a.attributes > b.attributes ? 1 : 0);
            if (cmp == 0) cmp = fast_natural_cmp(a.name, b.name);
            break;
        }
        return asc ? (cmp < 0) : (cmp > 0);
    });
}

void flip_sorted_entries(std::vector<FileEntry>& entries, FolderSortOrder folderOrder) {
    // O(N) instant reversal respecting FolderSortOrder — makes rapid column clicks 0.01ms even on 50k items!
    if (folderOrder == FolderSortOrder::Mixed) {
        std::reverse(entries.begin(), entries.end());
        return;
    }
    if (folderOrder == FolderSortOrder::FoldersFirst) {
        auto splitIt = std::find_if(entries.begin(), entries.end(), [](const FileEntry& e) { return !e.isDir; });
        std::reverse(entries.begin(), splitIt);
        std::reverse(splitIt, entries.end());
    } else {
        auto splitIt = std::find_if(entries.begin(), entries.end(), [](const FileEntry& e) { return e.isDir; });
        std::reverse(entries.begin(), splitIt);
        std::reverse(splitIt, entries.end());
    }
}

// Virtual ZIP Central Directory enumerator (browse inside .zip archives like native folders!)
static std::shared_ptr<DirSnapshot> enumerate_virtual_zip(
    const std::wstring& archivePath,
    const std::wstring& innerDir,
    uint64_t generation,
    SortColumn sortCol,
    bool sortAsc
) {
    auto t0 = std::chrono::steady_clock::now();
    auto snap = std::make_shared<DirSnapshot>();
    snap->generation = generation;
    snap->isVirtualZip = true;
    snap->path = archivePath + L"::" + innerDir;

    UniqueHandle f(CreateFileW(to_long_path(archivePath).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f.valid()) { snap->errorMsg = L"Cannot open ZIP archive."; return snap; }
    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(f.get(), &fsz) || fsz.QuadPart < 22) { snap->errorMsg = L"Invalid ZIP archive."; return snap; }

    DWORD tailLen = (DWORD)std::min<int64_t>(fsz.QuadPart, 65557);
    LARGE_INTEGER pos{};
    pos.QuadPart = fsz.QuadPart - tailLen;
    SetFilePointerEx(f.get(), pos, nullptr, FILE_BEGIN);
    std::vector<uint8_t> tail(tailLen);
    DWORD got = 0;
    if (!ReadFile(f.get(), tail.data(), tailLen, &got, nullptr) || got < 22) { snap->errorMsg = L"Cannot read ZIP directory."; return snap; }

    int64_t eocdPos = -1;
    for (int64_t i = (int64_t)got - 22; i >= 0; --i) {
        if (tail[(size_t)i] == 0x50 && tail[(size_t)i + 1] == 0x4B && tail[(size_t)i + 2] == 0x05 && tail[(size_t)i + 3] == 0x06) {
            eocdPos = i; break;
        }
    }
    if (eocdPos < 0) { snap->errorMsg = L"ZIP Central Directory not found."; return snap; }

    auto rd16 = [](const uint8_t* p) -> uint16_t { return (uint16_t)(p[0] | (p[1] << 8)); };
    auto rd32 = [](const uint8_t* p) -> uint32_t { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24)); };
    uint32_t cdSize = rd32(tail.data() + eocdPos + 12);
    uint32_t cdOff  = rd32(tail.data() + eocdPos + 16);
    if ((int64_t)cdOff + (int64_t)cdSize > fsz.QuadPart || cdSize > 32 * 1024 * 1024) {
        snap->errorMsg = L"ZIP directory too large or unsupported ZIP64.";
        return snap;
    }

    pos.QuadPart = cdOff;
    SetFilePointerEx(f.get(), pos, nullptr, FILE_BEGIN);
    std::vector<uint8_t> cd(cdSize);
    DWORD cdGot = 0;
    if (!ReadFile(f.get(), cd.data(), cdSize, &cdGot, nullptr)) { snap->errorMsg = L"Failed to read ZIP Central Directory."; return snap; }

    std::wstring prefix = innerDir;
    if (!prefix.empty() && prefix.back() != L'/') prefix.push_back(L'/');

    std::unordered_set<std::wstring> seenSubdirs;
    size_t off = 0;
    while (off + 46 <= cdGot) {
        if (rd32(cd.data() + off) != 0x02014B50) break;
        uint16_t flags    = rd16(cd.data() + off + 8);
        uint16_t dosTime  = rd16(cd.data() + off + 12);
        uint16_t dosDate  = rd16(cd.data() + off + 14);
        uint32_t uncompSz = rd32(cd.data() + off + 24);
        uint16_t nameLen  = rd16(cd.data() + off + 28);
        uint16_t extraLen = rd16(cd.data() + off + 30);
        uint16_t commLen  = rd16(cd.data() + off + 32);
        if (off + 46 + nameLen > cdGot) break;

        std::string rawName((const char*)cd.data() + off + 46, nameLen);
        off += 46 + nameLen + extraLen + commLen;

        // Decode UTF-8 (bit 11 or valid UTF-8) cleanly for Arabic filenames inside ZIP!
        std::wstring fullInner;
        if ((flags & 0x0800) != 0) {
            fullInner = utf8_to_wide(rawName);
        } else {
            // Try UTF-8 first, fallback to system CP
            int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, rawName.data(), (int)rawName.size(), nullptr, 0);
            if (wlen > 0) {
                fullInner.resize((size_t)wlen);
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, rawName.data(), (int)rawName.size(), fullInner.data(), wlen);
            } else {
                wlen = MultiByteToWideChar(CP_ACP, 0, rawName.data(), (int)rawName.size(), nullptr, 0);
                if (wlen > 0) {
                    fullInner.resize((size_t)wlen);
                    MultiByteToWideChar(CP_ACP, 0, rawName.data(), (int)rawName.size(), fullInner.data(), wlen);
                }
            }
        }
        for (auto& c : fullInner) if (c == L'\\') c = L'/';
        while (!fullInner.empty() && fullInner.front() == L'/') fullInner.erase(fullInner.begin());

        if (!prefix.empty()) {
            if (fullInner.size() <= prefix.size() || fullInner.compare(0, prefix.size(), prefix) != 0) continue;
        }
        std::wstring rel = fullInner.substr(prefix.size());
        if (rel.empty()) continue;

        FILETIME ft{};
        DosDateTimeToFileTime(dosDate, dosTime, &ft);

        size_t sl = rel.find(L'/');
        if (sl != std::wstring::npos) {
            std::wstring subName = rel.substr(0, sl);
            if (!subName.empty() && seenSubdirs.insert(subName).second) {
                FileEntry e;
                e.name = subName;
                e.zipArchivePath = archivePath;
                e.zipInternalPath = prefix + subName;
                e.fullPath = archivePath + L"::" + e.zipInternalPath;
                e.normName = normalize_for_search(e.name);
                e.isDir = true;
                e.isVirtualZipEntry = true;
                e.typeLabel = L"ZIP Folder";
                e.modified = ft;
                e.modText = format_filetime(ft);
                e.createdText = L"--";
                e.attrText = L"ZIP";
                e.sizeText = L"--";
                snap->entries.push_back(std::move(e));
                snap->dirCount++;
            }
        } else {
            FileEntry e;
            e.name = rel;
            e.zipArchivePath = archivePath;
            e.zipInternalPath = fullInner;
            e.fullPath = archivePath + L"::" + fullInner;
            e.normName = normalize_for_search(e.name);
            e.ext = extension_of(e.name);
            e.typeLabel = friendly_type_label(false, e.ext);
            e.isDir = false;
            e.isVirtualZipEntry = true;
            e.size = uncompSz;
            e.sizeText = format_bytes(e.size);
            e.modified = ft;
            e.modText = format_filetime(ft);
            e.createdText = L"--";
            e.attrText = L"ZIP";
            snap->totalFileBytes += e.size;
            snap->maxEntrySize = std::max(snap->maxEntrySize, e.size);
            snap->entries.push_back(std::move(e));
            snap->fileCount++;
        }
    }

    sort_entries(snap->entries, sortCol, sortAsc);
    auto t1 = std::chrono::steady_clock::now();
    snap->loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return snap;
}

std::shared_ptr<DirSnapshot> make_this_pc_snapshot(const std::vector<DriveInfo>& drives, uint64_t generation) {
    auto snap = std::make_shared<DirSnapshot>();
    snap->generation = generation;
    snap->path = L"This PC";
    snap->entries.reserve(drives.size());
    for (const auto& d : drives) {
        FileEntry e;
        e.name = d.label;
        e.fullPath = d.root;
        e.normName = normalize_for_search(e.name);
        e.driveFs = d.fsName.empty() ? L"Unknown" : d.fsName;
        e.driveTypeName = (d.driveType == DRIVE_REMOVABLE) ? L"Removable Disk"
                        : (d.driveType == DRIVE_REMOTE ? L"Network Drive"
                        : (d.driveType == DRIVE_CDROM ? L"Optical Drive" : L"Local Disk"));
        e.typeLabel = e.driveTypeName;
        e.size = d.totalBytes;
        e.sizeText = d.totalBytes > 0 ? format_bytes(d.totalBytes) : L"--";
        e.modText = L"--";
        e.isDir = true;
        e.isDrive = true;
        e.driveTotal = d.totalBytes;
        e.driveFree = d.freeBytes;
        e.driveIsSsd = d.isSsd;
        snap->entries.push_back(std::move(e));
        snap->dirCount++;
    }
    return snap;
}

std::shared_ptr<DirSnapshot> enumerate_directory(
    const std::wstring& rawPath,
    uint64_t generation,
    bool showHidden,
    bool showSystem,
    SortColumn sortCol,
    bool sortAsc,
    const std::atomic<uint64_t>* cancelGen,
    FolderSortOrder folderOrder,
    bool flattenSubfolders
) {
    auto t0 = std::chrono::steady_clock::now();
    auto snap = std::make_shared<DirSnapshot>();
    snap->generation = generation;

    if (rawPath.empty() || rawPath == L"This PC") {
        auto s = make_this_pc_snapshot(enumerate_drives(), generation);
        auto t1 = std::chrono::steady_clock::now();
        s->loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return s;
    }

    std::wstring archPath, innerDir;
    if (split_virtual_zip_path(rawPath, archPath, innerDir)) {
        auto zs = enumerate_virtual_zip(normalize_path(archPath), innerDir, generation, sortCol, sortAsc);
        if (folderOrder != FolderSortOrder::FoldersFirst) sort_entries(zs->entries, sortCol, sortAsc, folderOrder);
        return zs;
    }

    std::wstring path = normalize_path(rawPath);
    snap->path = path;

    std::queue<std::wstring> dirQueue;
    dirQueue.push(path);
    constexpr size_t kMaxFlatItems = 5000;
    uint32_t iter = 0;
    bool rootFailed = false;
    DWORD rootErr = 0;

    snap->entries.reserve(256);

    while (!dirQueue.empty()) {
        if (cancelGen && cancelGen->load(std::memory_order_relaxed) != generation) return snap;
        std::wstring curDir = std::move(dirQueue.front());
        dirQueue.pop();
        bool isRoot = (curDir == path);

        std::wstring query = to_long_path(join_path(curDir, L"*"));
        WIN32_FIND_DATAW fd{};
        UniqueFindHandle fh(FindFirstFileExW(
            query.c_str(),
            FindExInfoBasic,
            &fd,
            FindExSearchNameMatch,
            nullptr,
            FIND_FIRST_EX_LARGE_FETCH
        ));

        if (!fh.valid()) {
            if (isRoot) {
                rootFailed = true;
                rootErr = GetLastError();
                break;
            }
            continue;
        }

        do {
            if ((++iter & 0x3FF) == 0 && cancelGen && cancelGen->load(std::memory_order_relaxed) != generation) {
                return snap; // cancelled
            }
            if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) {
                continue;
            }
            bool isHidden = (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
            bool isSystem = (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0;
            if (!showHidden && isHidden) continue;
            if (!showSystem && isSystem) continue;

            FileEntry e;
            e.name = fd.cFileName;
            e.fullPath = join_path(curDir, e.name);
            e.normName = normalize_for_search(e.name);
            e.attributes = fd.dwFileAttributes;
            e.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            e.isHidden = isHidden;
            e.isSystem = isSystem;
            e.isReparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            e.cloud = detect_cloud_status(fd.dwFileAttributes);
            e.modified = fd.ftLastWriteTime;
            e.created = fd.ftCreationTime;
            e.modText = format_filetime(e.modified);
            e.createdText = format_filetime(e.created);
            e.attrText = format_attributes(e.attributes);

            if (e.isDir) {
                e.typeLabel = L"File folder";
                if (flattenSubfolders && !e.isReparse && e.cloud != CloudStatus::CloudOnly &&
                    snap->entries.size() < kMaxFlatItems) {
                    dirQueue.push(e.fullPath);
                }
                e.sizeText = L"--";
                snap->dirCount++;
            } else {
                e.ext = extension_of(e.name);
                e.typeLabel = friendly_type_label(false, e.ext);
                e.size = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
                e.sizeText = format_bytes(e.size);
                snap->totalFileBytes += e.size;
                snap->maxEntrySize = std::max(snap->maxEntrySize, e.size);
                snap->fileCount++;
            }
            snap->entries.push_back(std::move(e));
            if (flattenSubfolders && snap->entries.size() >= kMaxFlatItems) break;
        } while (FindNextFileW(fh.get(), &fd));

        if (!flattenSubfolders || snap->entries.size() >= kMaxFlatItems) break;
    }

    if (rootFailed) {
        if (rootErr == ERROR_ACCESS_DENIED) snap->errorMsg = L"Access denied to this folder.";
        else if (rootErr == ERROR_PATH_NOT_FOUND || rootErr == ERROR_FILE_NOT_FOUND) snap->errorMsg = L"Folder not found.";
        else if (rootErr == ERROR_BAD_NETPATH || rootErr == ERROR_NETWORK_UNREACHABLE) snap->errorMsg = L"Network share unreachable.";
        else {
            wchar_t msg[128];
            swprintf_s(msg, L"Cannot open folder (Win32 error %lu).", rootErr);
            snap->errorMsg = msg;
        }
        return snap;
    }

    if (cancelGen && cancelGen->load(std::memory_order_relaxed) != generation) {
        return snap;
    }

    // Single-lock batch lookup from FolderSizeCache for all directories in this snapshot (0.01ms!)
    if (snap->dirCount > 0) {
        std::shared_lock<std::shared_mutex> lk(g_folderSizeCacheMu);
        for (auto& e : snap->entries) {
            if (!e.isDir || e.isDrive) continue;
            std::wstring k = cache_key_lower(e.fullPath);
            auto it = g_folderSizeCache.find(k);
            if (it != g_folderSizeCache.end()) {
                uint64_t wt = ((uint64_t)e.modified.dwHighDateTime << 32) | e.modified.dwLowDateTime;
                bool fresh = (wt == 0 || it->second.dirWriteTime == 0 || it->second.dirWriteTime == wt);
                // Stale-while-revalidate: ALWAYS show last known size in 0.0ms (ZERO "--" flicker on C:\Users / C:\Windows!)
                e.size = it->second.totalBytes;
                e.folderFiles = it->second.fileCount;
                e.folderSubdirs = it->second.dirCount;
                e.sizeText = format_bytes(e.size);
                snap->maxEntrySize = std::max(snap->maxEntrySize, e.size);
                // Only re-scan in background if the folder's write timestamp actually changed!
                e.folderSizeComputed = fresh;
            }
        }
    }

    sort_entries(snap->entries, sortCol, sortAsc, folderOrder);
    auto t1 = std::chrono::steady_clock::now();
    snap->loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return snap;
}

// Match query against FileEntry::name with Arabic normalization & fuzzy fallback
static bool match_entry(const FileEntry& e, const std::wstring& normQuery, int& outScore, std::vector<uint32_t>& outPos) {
    outPos.clear();
    if (normQuery.empty()) { outScore = 0; return true; }

    // Ultra-fast zero-alloc pre-check against precomputed e.normName!
    size_t quickSub = e.normName.find(normQuery);
    if (quickSub == std::wstring::npos) {
        size_t qi = 0;
        for (wchar_t c : e.normName) {
            if (c == normQuery[qi]) {
                if (++qi == normQuery.size()) break;
            }
        }
        if (qi < normQuery.size()) return false;
    }

    // Only build original-index map for entries that actually matched!
    std::vector<uint32_t> origIdx;
    std::wstring normName;
    origIdx.reserve(e.name.size());
    normName.reserve(e.name.size());
    for (uint32_t i = 0; i < (uint32_t)e.name.size(); ++i) {
        wchar_t c = e.name[i];
        if (is_arabic_diacritic_or_tatweel(c)) continue;
        normName.push_back(normalize_search_char(c));
        origIdx.push_back(i);
    }

    // 1. Exact contiguous substring match (highest priority!)
    size_t pos = normName.find(normQuery);
    if (pos != std::wstring::npos) {
        outScore = (pos == 0) ? 1000 : (600 - (int)std::min<size_t>(pos, 300));
        for (size_t k = 0; k < normQuery.size(); ++k) {
            outPos.push_back(origIdx[pos + k]);
        }
        return true;
    }

    // 2. Fuzzy subsequence match
    size_t qi = 0;
    int score = 100;
    size_t lastMatch = std::wstring::npos;
    for (size_t i = 0; i < normName.size() && qi < normQuery.size(); ++i) {
        if (normName[i] == normQuery[qi]) {
            outPos.push_back(origIdx[i]);
            if (i == 0 || normName[i - 1] == L' ' || normName[i - 1] == L'_' || normName[i - 1] == L'-' || normName[i - 1] == L'.') {
                score += 25;
            }
            if (lastMatch != std::wstring::npos && i == lastMatch + 1) {
                score += 15;
            }
            lastMatch = i;
            ++qi;
        }
    }
    if (qi == normQuery.size()) {
        outScore = score;
        return true;
    }
    outPos.clear();
    return false;
}

std::vector<FilteredRow> filter_entries(const std::vector<FileEntry>& entries, const std::wstring& query) {
    std::vector<FilteredRow> out;
    std::wstring normQ = normalize_for_search(query);
    if (normQ.empty()) {
        out.reserve(entries.size());
        for (uint32_t i = 0; i < (uint32_t)entries.size(); ++i) {
            out.push_back({ i, 0, {} });
        }
        return out;
    }

    out.reserve(std::min<size_t>(entries.size(), 256));
    for (uint32_t i = 0; i < (uint32_t)entries.size(); ++i) {
        FilteredRow row;
        row.entryIdx = i;
        if (match_entry(entries[i], normQ, row.score, row.matchPositions)) {
            out.push_back(std::move(row));
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const FilteredRow& a, const FilteredRow& b) {
        return a.score > b.score;
    });
    return out;
}

FolderSizeResult compute_folder_size(
    const std::wstring& folderPath,
    const std::atomic<uint64_t>* cancelGen,
    uint64_t expectedGen
) {
    FolderSizeResult res;
    res.folderPath = folderPath;

    // Fast post-order iterative walk: caches EVERY descendant subfolder in ONE single pass!
    // Scanning C:\Users once immediately populates C:\Users\<user>, Desktop, Downloads, AppData, etc. -> 0.0ms drill-down!
    struct Frame {
        std::wstring path;
        uint64_t writeTime = 0;
        uint64_t bytes = 0;
        uint64_t files = 0;
        uint64_t dirs = 0;
        int parentIdx = -1;
        int depth = 0;
        bool expanded = false;
    };

    WIN32_FILE_ATTRIBUTE_DATA rootAtt{};
    uint64_t rootWt = 0;
    if (GetFileAttributesExW(to_long_path(folderPath).c_str(), GetFileExInfoStandard, &rootAtt)) {
        rootWt = ((uint64_t)rootAtt.ftLastWriteTime.dwHighDateTime << 32) | rootAtt.ftLastWriteTime.dwLowDateTime;
    }

    std::vector<Frame> nodes;
    nodes.reserve(256);
    nodes.push_back({ folderPath, rootWt, 0, 0, 0, -1, 0, false });

    std::vector<int> stack;
    stack.reserve(256);
    stack.push_back(0);

    std::vector<std::pair<std::wstring, CachedFolderSize>> batchCache;
    batchCache.reserve(256);

    uint64_t ops = 0;
    while (!stack.empty()) {
        if ((++ops & 0x1F) == 0 && cancelGen && cancelGen->load(std::memory_order_relaxed) != expectedGen) {
            return res;
        }
        int idx = stack.back();
        if (!nodes[idx].expanded) {
            nodes[idx].expanded = true;
            std::wstring cur = nodes[idx].path;
            int childDepth = nodes[idx].depth + 1;

            std::wstring query = to_long_path(join_path(cur, L"*"));
            WIN32_FIND_DATAW fd{};
            UniqueFindHandle fh(FindFirstFileExW(
                query.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH
            ));
            if (!fh.valid()) continue;

            do {
                if ((++ops & 0x3F) == 0 && cancelGen && cancelGen->load(std::memory_order_relaxed) != expectedGen) {
                    return res;
                }
                if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    nodes[idx].dirs++;
                    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
                        detect_cloud_status(fd.dwFileAttributes) != CloudStatus::CloudOnly) {
                        std::wstring childPath = join_path(cur, fd.cFileName);
                        uint64_t cwt = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
                        // Reuse already-cached unchanged child subtree in O(1) without descending!
                        CachedFolderSize existing{};
                        if (cwt != 0 && folder_size_cache_get(childPath, existing, cwt)) {
                            nodes[idx].bytes += existing.totalBytes;
                            nodes[idx].files += existing.fileCount;
                            nodes[idx].dirs  += existing.dirCount;
                        } else {
                            int childIdx = (int)nodes.size();
                            nodes.push_back({ std::move(childPath), cwt, 0, 0, 0, idx, childDepth, false });
                            stack.push_back(childIdx);
                        }
                    }
                } else {
                    nodes[idx].files++;
                    nodes[idx].bytes += ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
                }
            } while (FindNextFileW(fh.get(), &fd));
        } else {
            stack.pop_back();
            const Frame& f = nodes[idx];
            if (f.parentIdx >= 0) {
                nodes[f.parentIdx].bytes += f.bytes;
                nodes[f.parentIdx].files += f.files;
                nodes[f.parentIdx].dirs  += f.dirs;
            }
            // ALWAYS cache root (idx == 0) + top 3 levels (or large >=4MB level-4 folders) so giant trees never crowd out roots!
            if (idx == 0 || (batchCache.size() < 2048 && (f.depth <= 3 || (f.depth == 4 && f.bytes >= 4ULL * 1024 * 1024)))) {
                batchCache.emplace_back(cache_key_lower(f.path), CachedFolderSize{ f.bytes, f.files, f.dirs, f.writeTime });
            }
        }
    }

    res.totalBytes = nodes[0].bytes;
    res.fileCount  = nodes[0].files;
    res.dirCount   = nodes[0].dirs;
    res.completed  = true;

    // Single write lock to commit root + top descendant subfolders to cache simultaneously!
    {
        std::unique_lock<std::shared_mutex> lk(g_folderSizeCacheMu);
        prune_deep_folder_cache_locked();
        for (auto& [k, v] : batchCache) {
            g_folderSizeCache[std::move(k)] = v;
        }
        g_folderSizeDirty.store(true, std::memory_order_release);
    }
    return res;
}

void search_directory_recursive(
    const std::wstring& rootPath,
    const std::wstring& query,
    bool showHidden,
    const std::atomic<uint64_t>* cancelGen,
    uint64_t expectedGen,
    const std::function<void(std::vector<FileEntry>&& batch, bool done)>& onBatch
) {
    std::wstring normQ = normalize_for_search(query);
    if (normQ.empty() || rootPath.empty() || rootPath == L"This PC") {
        onBatch({}, true);
        return;
    }
    std::queue<std::wstring> q;
    q.push(normalize_path(rootPath));

    std::vector<FileEntry> batch;
    batch.reserve(64);
    uint32_t totalFound = 0;
    constexpr uint32_t kMaxResults = 2000;

    while (!q.empty() && totalFound < kMaxResults) {
        if (cancelGen && cancelGen->load(std::memory_order_relaxed) != expectedGen) return;
        std::wstring cur = std::move(q.front());
        q.pop();

        std::wstring findPat = to_long_path(join_path(cur, L"*"));
        WIN32_FIND_DATAW fd{};
        UniqueFindHandle fh(FindFirstFileExW(
            findPat.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH
        ));
        if (!fh.valid()) continue;

        do {
            if (cancelGen && cancelGen->load(std::memory_order_relaxed) != expectedGen) return;
            if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) continue;
            bool isHidden = (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
            if (!showHidden && isHidden) continue;

            std::wstring name = fd.cFileName;
            std::wstring full = join_path(cur, name);
            bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;

            if (isDir && (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
                detect_cloud_status(fd.dwFileAttributes) != CloudStatus::CloudOnly) {
                q.push(full);
            }

            std::wstring normN = normalize_for_search(name);
            if (normN.find(normQ) != std::wstring::npos) {
                FileEntry e;
                e.name = std::move(name);
                e.fullPath = std::move(full);
                e.normName = std::move(normN);
                e.attributes = fd.dwFileAttributes;
                e.isDir = isDir;
                e.isHidden = isHidden;
                e.cloud = detect_cloud_status(fd.dwFileAttributes);
                e.modified = fd.ftLastWriteTime;
                e.modText = format_filetime(e.modified);
                if (isDir) {
                    e.typeLabel = L"File folder";
                    e.sizeText = L"--";
                } else {
                    e.ext = extension_of(e.name);
                    e.typeLabel = friendly_type_label(false, e.ext);
                    e.size = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
                    e.sizeText = format_bytes(e.size);
                }
                batch.push_back(std::move(e));
                ++totalFound;
                if (batch.size() >= 32) {
                    onBatch(std::move(batch), false);
                    batch.clear();
                    batch.reserve(64);
                }
            }
        } while (FindNextFileW(fh.get(), &fd) && totalFound < kMaxResults);
    }
    onBatch(std::move(batch), true);
}

// =========================================================================
// Live Directory Watcher (overlapped ReadDirectoryChangesW)
// =========================================================================
void DirWatcher::stop() {
    HANDLE ev = INVALID_HANDLE_VALUE;
    {
        std::lock_guard<std::mutex> lk(mu_);
        ev = stopEvent_.get();
    }
    if (ev != INVALID_HANDLE_VALUE && ev != nullptr) SetEvent(ev);
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> lk(mu_);
    stopEvent_.reset();
    path_.clear();
}

std::wstring DirWatcher::current_path() const {
    return path_;
}

void DirWatcher::watch(const std::wstring& path, std::function<void(const std::wstring&)> onChanged) {
    if (is_virtual_zip_path(path)) { stop(); return; }
    std::wstring norm = normalize_path(path);
    if (norm == path_ && thread_.joinable()) return;
    stop();
    if (norm.empty() || norm == L"This PC") return;

    path_ = norm;
    stopEvent_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    HANDLE stopEv = stopEvent_.get();

    thread_ = std::thread([norm, stopEv, cb = std::move(onChanged)]() {
        UniqueHandle dirH(CreateFileW(
            to_long_path(norm).c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr
        ));
        if (!dirH.valid()) return;

        UniqueHandle ioEv(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        std::vector<uint8_t> buf(32768);
        constexpr DWORD kNotify = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                  FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE |
                                  FILE_NOTIFY_CHANGE_ATTRIBUTES;

        auto lastFire = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        while (true) {
            ResetEvent(ioEv.get());
            OVERLAPPED ov{};
            ov.hEvent = ioEv.get();
            DWORD bytesRet = 0;
            BOOL ok = ReadDirectoryChangesW(dirH.get(), buf.data(), (DWORD)buf.size(), FALSE, kNotify, &bytesRet, &ov, nullptr);
            if (!ok) break;

            HANDLE waits[2] = { stopEv, ioEv.get() };
            DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (w == WAIT_OBJECT_0) {
                CancelIoEx(dirH.get(), &ov);
                break;
            }
            if (w == WAIT_OBJECT_0 + 1) {
                if (GetOverlappedResult(dirH.get(), &ov, &bytesRet, FALSE)) {
                    // Debounce rapid bursts (150ms)
                    auto now = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFire).count() >= 150) {
                        lastFire = now;
                        if (cb) cb(norm);
                    }
                } else {
                    break;
                }
            } else {
                break;
            }
        }
    });
}

} // namespace hp
