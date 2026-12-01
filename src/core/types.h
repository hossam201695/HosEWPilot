#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <wrl/client.h>
#include <winioctl.h>
#include <shlwapi.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <optional>
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace hp {

using Microsoft::WRL::ComPtr;

// Custom WM_APP notifications posted from worker threads to the main UI window
constexpr UINT WM_APP_DIR_LOADED      = WM_APP + 1;
constexpr UINT WM_APP_FOLDER_SIZES    = WM_APP + 2;
constexpr UINT WM_APP_THUMB_READY     = WM_APP + 3;
constexpr UINT WM_APP_DIR_CHANGED     = WM_APP + 4;
constexpr UINT WM_APP_TRANSFER_UPDATE = WM_APP + 5;
constexpr UINT WM_APP_QUICKLOOK_READY = WM_APP + 6;
constexpr UINT WM_APP_SEARCH_RESULT   = WM_APP + 7;
constexpr UINT WM_APP_DRIVES_UPDATED  = WM_APP + 8;
constexpr UINT WM_APP_GIT_READY       = WM_APP + 9;
constexpr UINT WM_APP_HASH_READY      = WM_APP + 10;
constexpr UINT WM_APP_DUPLICATES_READY= WM_APP + 11;
constexpr UINT WM_APP_TREEMAP_READY   = WM_APP + 12;
constexpr UINT WM_APP_ARCHIVE_OP_DONE = WM_APP + 13;
constexpr UINT WM_APP_PATHNAV_LOADED  = WM_APP + 14;
constexpr UINT WM_APP_VIDEO_FRAME     = WM_APP + 15;

// Strict RAII wrapper for Win32 HANDLEs
struct UniqueHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) : h(handle) {}
    ~UniqueHandle() { reset(); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& o) noexcept : h(o.h) { o.h = INVALID_HANDLE_VALUE; }
    UniqueHandle& operator=(UniqueHandle&& o) noexcept {
        if (this != &o) { reset(); h = o.h; o.h = INVALID_HANDLE_VALUE; }
        return *this;
    }
    void reset(HANDLE nh = INVALID_HANDLE_VALUE) {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) CloseHandle(h);
        h = nh;
    }
    bool valid() const { return h != INVALID_HANDLE_VALUE && h != nullptr; }
    HANDLE get() const { return h; }
};

struct UniqueFindHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    UniqueFindHandle() = default;
    explicit UniqueFindHandle(HANDLE handle) : h(handle) {}
    ~UniqueFindHandle() { if (h != INVALID_HANDLE_VALUE && h != nullptr) FindClose(h); }
    UniqueFindHandle(const UniqueFindHandle&) = delete;
    UniqueFindHandle& operator=(const UniqueFindHandle&) = delete;
    bool valid() const { return h != INVALID_HANDLE_VALUE && h != nullptr; }
    HANDLE get() const { return h; }
};

// Geometry primitives
struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool contains(float px, float py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
    RectF inset(float pad) const { return { x + pad, y + pad, std::max(0.0f, w - pad * 2.0f), std::max(0.0f, h - pad * 2.0f) }; }
    RectF inset(float px, float py) const { return { x + px, y + py, std::max(0.0f, w - px * 2.0f), std::max(0.0f, h - py * 2.0f) }; }
};

// UTF-8 <-> UTF-16 conversions
inline std::string wide_to_utf8(std::wstring_view w) {
    if (w.empty()) return {};
    int sz = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (sz <= 0) return {};
    std::string out((size_t)sz, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), sz, nullptr, nullptr);
    return out;
}

inline std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    int sz = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (sz <= 0) return {};
    std::wstring out((size_t)sz, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), sz);
    return out;
}

// Arabic-aware & case-insensitive normalization for fast, intuitive filtering!
// Normalizes Alef variants (أ إ آ ٱ -> ا), Teh Marbuta (ة -> ه), Alef Maksura (ى -> ي),
// strips Arabic tashkeel/diacritics (064B..065F, 0670) & Tatweel (0640), and lowercases Latin.
inline wchar_t normalize_search_char(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return (wchar_t)(c + 32);
    if (c == 0x0622 || c == 0x0623 || c == 0x0625 || c == 0x0671) return 0x0627; // Alef forms -> ا
    if (c == 0x0629) return 0x0647; // ة -> ه
    if (c == 0x0649) return 0x064A; // ى -> ي
    return (wchar_t)towlower(c);
}

inline bool is_arabic_diacritic_or_tatweel(wchar_t c) {
    return (c >= 0x064B && c <= 0x065F) || c == 0x0670 || c == 0x0640;
}

inline std::wstring normalize_for_search(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (is_arabic_diacritic_or_tatweel(c)) continue;
        out.push_back(normalize_search_char(c));
    }
    return out;
}

// Virtual ZIP path helpers: "C:\path\archive.zip::inner/dir"
inline bool is_virtual_zip_path(const std::wstring& p) {
    return p.find(L"::") != std::wstring::npos;
}

inline bool split_virtual_zip_path(const std::wstring& p, std::wstring& outArchive, std::wstring& outInner) {
    size_t sep = p.find(L"::");
    if (sep == std::wstring::npos) return false;
    outArchive = p.substr(0, sep);
    outInner = p.substr(sep + 2);
    for (auto& c : outInner) if (c == L'\\') c = L'/';
    while (!outInner.empty() && outInner.front() == L'/') outInner.erase(outInner.begin());
    while (!outInner.empty() && outInner.back() == L'/') outInner.pop_back();
    return true;
}

// Path helpers
inline std::wstring normalize_path(std::wstring p) {
    // Trim leading/trailing whitespace and stray quotes (e.g. Windows CLI "D:\" -> D:")
    while (!p.empty() && (p.front() == L' ' || p.front() == L'\t' || p.front() == L'"')) p.erase(p.begin());
    while (!p.empty() && (p.back() == L' ' || p.back() == L'\t' || p.back() == L'"')) p.pop_back();
    std::wstring arch, inner;
    if (split_virtual_zip_path(p, arch, inner)) {
        std::wstring na = normalize_path(arch);
        return na + L"::" + inner;
    }
    for (auto& c : p) {
        if (c == L'/') c = L'\\';
    }
    // Remove duplicate backslashes except leading UNC "\\"
    std::wstring res;
    res.reserve(p.size());
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == L'\\' && i > 1 && p[i - 1] == L'\\') continue;
        res.push_back(p[i]);
    }
    // Keep trailing slash for drive roots like "C:\"
    if (res.size() == 2 && res[1] == L':') {
        res.push_back(L'\\');
    } else if (res.size() > 3 && res.back() == L'\\') {
        res.pop_back();
    }
    return res;
}

inline std::wstring join_path(const std::wstring& base, const std::wstring& child) {
    if (base.empty()) return child;
    if (is_virtual_zip_path(base)) {
        if (base.size() >= 2 && base.substr(base.size() - 2) == L"::") return base + child;
        return base + L'/' + child;
    }
    if (base.back() == L'\\' || base.back() == L'/') return base + child;
    return base + L'\\' + child;
}

inline std::wstring parent_path(const std::wstring& p) {
    if (p.empty() || p == L"This PC") return L"This PC";
    std::wstring arch, inner;
    if (split_virtual_zip_path(p, arch, inner)) {
        if (inner.empty()) return parent_path(arch);
        size_t sl = inner.find_last_of(L'/');
        if (sl == std::wstring::npos) return arch + L"::";
        return arch + L"::" + inner.substr(0, sl);
    }
    std::wstring n = normalize_path(p);
    if (n.size() <= 3 && n.size() >= 2 && n[1] == L':') return L"This PC";
    size_t pos = n.find_last_of(L'\\');
    if (pos == std::wstring::npos) return L"This PC";
    if (pos <= 2 && n.size() >= 2 && n[1] == L':') return n.substr(0, 3);
    if (pos == 1 && n[0] == L'\\') return L"This PC";
    return n.substr(0, pos);
}

inline std::wstring filename_of(const std::wstring& p) {
    if (p == L"This PC") return L"This PC";
    std::wstring arch, inner;
    if (split_virtual_zip_path(p, arch, inner)) {
        if (inner.empty()) return filename_of(arch);
        size_t sl = inner.find_last_of(L'/');
        return (sl == std::wstring::npos) ? inner : inner.substr(sl + 1);
    }
    if (p.size() <= 3 && p.size() >= 2 && p[1] == L':') return p.substr(0, 2);
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return p;
    if (pos + 1 >= p.size()) return p;
    return p.substr(pos + 1);
}

inline std::wstring extension_of(const std::wstring& name) {
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) return {};
    std::wstring ext = name.substr(dot + 1);
    for (auto& c : ext) c = (wchar_t)towlower(c);
    return ext;
}

inline std::wstring to_long_path(const std::wstring& p) {
    if (p.size() < 240) return p;
    if (p.rfind(L"\\\\?\\", 0) == 0) return p;
    if (p.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + p.substr(2);
    return L"\\\\?\\" + p;
}

inline std::wstring format_bytes(uint64_t bytes) {
    static const wchar_t* kUnits[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    double v = (double)bytes;
    int u = 0;
    while (v >= 1024.0 && u < 4) { v /= 1024.0; ++u; }
    wchar_t buf[64];
    if (u == 0) swprintf_s(buf, L"%llu B", (unsigned long long)bytes);
    else if (v >= 100.0) swprintf_s(buf, L"%.0f %s", v, kUnits[u]);
    else if (v >= 10.0) swprintf_s(buf, L"%.1f %s", v, kUnits[u]);
    else swprintf_s(buf, L"%.2f %s", v, kUnits[u]);
    return buf;
}

inline std::wstring format_speed(double bytesPerSec) {
    if (bytesPerSec < 1.0) return L"0 B/s";
    return format_bytes((uint64_t)bytesPerSec) + L"/s";
}

inline std::wstring format_filetime(const FILETIME& ft) {
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) return L"--";
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) return L"--";
    wchar_t buf[64];
    swprintf_s(buf, L"%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

// Detect whether a drive root ("C:\") is SSD/NVMe (no seek penalty) or HDD (rotational)
inline bool is_drive_ssd(wchar_t driveLetter) {
    wchar_t devPath[16];
    swprintf_s(devPath, L"\\\\.\\%c:", (wchar_t)towupper(driveLetter));
    UniqueHandle h(CreateFileW(devPath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!h.valid()) return true; // safe default on modern systems
    STORAGE_PROPERTY_QUERY q{};
    q.PropertyId = StorageDeviceSeekPenaltyProperty;
    q.QueryType = PropertyStandardQuery;
    DEVICE_SEEK_PENALTY_DESCRIPTOR d{};
    DWORD ret = 0;
    if (DeviceIoControl(h.get(), IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &d, sizeof(d), &ret, nullptr)) {
        return !d.IncursSeekPenalty;
    }
    return true;
}

inline wchar_t drive_letter_of(const std::wstring& p) {
    if (p.size() >= 2 && p[1] == L':') return (wchar_t)towupper(p[0]);
    return 0;
}

inline bool is_same_volume(const std::wstring& a, const std::wstring& b) {
    wchar_t da = drive_letter_of(a);
    wchar_t db = drive_letter_of(b);
    return da != 0 && da == db;
}

inline bool has_rtl_chars(std::wstring_view s) {
    for (wchar_t c : s) {
        if ((c >= 0x0590 && c <= 0x06FF) || (c >= 0x0750 && c <= 0x077F) ||
            (c >= 0x08A0 && c <= 0x08FF) || (c >= 0xFB50 && c <= 0xFEFF)) {
            return true;
        }
    }
    return false;
}

} // namespace hp
