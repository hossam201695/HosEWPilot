#include "extra_tools.h"
#include <bcrypt.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <chrono>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hp {

static std::wstring lower_path_key(const std::wstring& p) {
    std::wstring k = normalize_path(p);
    for (auto& c : k) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32);
    return k;
}

static std::wstring hex_encode(const uint8_t* data, size_t len) {
    static const wchar_t kHex[] = L"0123456789abcdef";
    std::wstring out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

// =========================================================================
// 1. Hardware-Accelerated CNG SHA-256 & MD5
// =========================================================================
static bool cng_hash_buffer(LPCWSTR algId, const uint8_t* data, size_t len, std::vector<uint8_t>& out) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    DWORD hashLen = 0, cbData = 0;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&hAlg, algId, nullptr, 0) == 0) {
        if (BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, (PUCHAR)&hashLen, sizeof(hashLen), &cbData, 0) == 0 && hashLen > 0) {
            if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
                if (BCryptHashData(hHash, (PUCHAR)data, (ULONG)len, 0) == 0) {
                    out.resize(hashLen);
                    if (BCryptFinishHash(hHash, out.data(), hashLen, 0) == 0) ok = true;
                }
                BCryptDestroyHash(hHash);
            }
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return ok;
}

FileHashResult compute_file_hashes(const std::wstring& path, const std::atomic<uint64_t>* cancelGen, uint64_t expectedGen) {
    auto t0 = std::chrono::steady_clock::now();
    FileHashResult res;
    res.path = path;

    UniqueHandle f(CreateFileW(to_long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!f.valid()) { res.error = L"Cannot open file for hashing."; return res; }

    BCRYPT_ALG_HANDLE hAlg256 = nullptr, hAlgMd5 = nullptr;
    BCRYPT_HASH_HANDLE hHash256 = nullptr, hHashMd5 = nullptr;
    DWORD len256 = 0, lenMd5 = 0, cb = 0;

    auto cleanup = [&]() {
        if (hHash256) BCryptDestroyHash(hHash256);
        if (hHashMd5) BCryptDestroyHash(hHashMd5);
        if (hAlg256) BCryptCloseAlgorithmProvider(hAlg256, 0);
        if (hAlgMd5) BCryptCloseAlgorithmProvider(hAlgMd5, 0);
    };

    if (BCryptOpenAlgorithmProvider(&hAlg256, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0 ||
        BCryptOpenAlgorithmProvider(&hAlgMd5, BCRYPT_MD5_ALGORITHM, nullptr, 0) != 0) {
        cleanup();
        res.error = L"CNG crypto provider failed.";
        return res;
    }
    BCryptGetProperty(hAlg256, BCRYPT_HASH_LENGTH, (PUCHAR)&len256, sizeof(len256), &cb, 0);
    BCryptGetProperty(hAlgMd5, BCRYPT_HASH_LENGTH, (PUCHAR)&lenMd5, sizeof(lenMd5), &cb, 0);
    if (BCryptCreateHash(hAlg256, &hHash256, nullptr, 0, nullptr, 0, 0) != 0 ||
        BCryptCreateHash(hAlgMd5, &hHashMd5, nullptr, 0, nullptr, 0, 0) != 0) {
        cleanup();
        res.error = L"CNG hash init failed.";
        return res;
    }

    constexpr size_t kBuf = 4 * 1024 * 1024;
    std::vector<uint8_t> buf(kBuf);
    DWORD got = 0;
    while (ReadFile(f.get(), buf.data(), (DWORD)buf.size(), &got, nullptr) && got > 0) {
        if (cancelGen && cancelGen->load(std::memory_order_relaxed) != expectedGen) {
            cleanup();
            res.error = L"Cancelled.";
            return res;
        }
        BCryptHashData(hHash256, buf.data(), got, 0);
        BCryptHashData(hHashMd5, buf.data(), got, 0);
        res.bytesHashed += got;
    }

    std::vector<uint8_t> d256(len256), dMd5(lenMd5);
    BCryptFinishHash(hHash256, d256.data(), len256, 0);
    BCryptFinishHash(hHashMd5, dMd5.data(), lenMd5, 0);
    cleanup();

    res.sha256 = hex_encode(d256.data(), d256.size());
    res.md5 = hex_encode(dMd5.data(), dMd5.size());
    res.ok = true;
    auto t1 = std::chrono::steady_clock::now();
    res.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

// =========================================================================
// 2. Fast 3-Stage Duplicate File Finder
// =========================================================================
static std::wstring compute_partial_hash_8k(const std::wstring& path, uint64_t size) {
    UniqueHandle f(CreateFileW(to_long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f.valid()) return {};
    std::vector<uint8_t> sample;
    sample.reserve(8192);
    uint8_t chunk[4096];
    DWORD got = 0;
    if (ReadFile(f.get(), chunk, 4096, &got, nullptr) && got > 0) {
        sample.insert(sample.end(), chunk, chunk + got);
    }
    if (size > 4096) {
        LARGE_INTEGER pos{};
        pos.QuadPart = (LONGLONG)(size > 8192 ? size - 4096 : 4096);
        SetFilePointerEx(f.get(), pos, nullptr, FILE_BEGIN);
        if (ReadFile(f.get(), chunk, 4096, &got, nullptr) && got > 0) {
            sample.insert(sample.end(), chunk, chunk + got);
        }
    }
    std::vector<uint8_t> digest;
    if (!cng_hash_buffer(BCRYPT_SHA256_ALGORITHM, sample.data(), sample.size(), digest)) return {};
    return hex_encode(digest.data(), digest.size());
}

DuplicateScanResult find_duplicate_files(
    const std::wstring& rootPath,
    uint64_t generation,
    const std::atomic<uint64_t>* cancelGen
) {
    auto t0 = std::chrono::steady_clock::now();
    DuplicateScanResult out;
    out.rootPath = rootPath;
    out.generation = generation;
    if (rootPath.empty() || rootPath == L"This PC" || is_virtual_zip_path(rootPath)) {
        out.completed = true;
        return out;
    }

    // Stage 1: Group all non-empty local files by exact byte size
    std::unordered_map<uint64_t, std::vector<std::wstring>> bySize;
    std::vector<std::wstring> stack;
    stack.push_back(normalize_path(rootPath));

    uint64_t ops = 0;
    while (!stack.empty()) {
        if ((++ops & 0x3F) == 0 && cancelGen && cancelGen->load(std::memory_order_relaxed) != generation) return out;
        std::wstring cur = std::move(stack.back());
        stack.pop_back();

        WIN32_FIND_DATAW fd{};
        UniqueFindHandle fh(FindFirstFileExW(
            to_long_path(join_path(cur, L"*")).c_str(),
            FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH
        ));
        if (!fh.valid()) continue;
        do {
            if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) continue;
            if (detect_cloud_status(fd.dwFileAttributes) == CloudStatus::CloudOnly) continue; // never hydrate OneDrive!
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                // Skip symlinks/junctions and sensitive VCS / Windows system metadata dirs so deleting duplicates never corrupts repos!
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
                    _wcsicmp(fd.cFileName, L".git") != 0 &&
                    _wcsicmp(fd.cFileName, L"$RECYCLE.BIN") != 0 &&
                    _wcsicmp(fd.cFileName, L"System Volume Information") != 0) {
                    stack.push_back(join_path(cur, fd.cFileName));
                }
            } else {
                uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
                out.totalFilesScanned++;
                if (sz > 0) bySize[sz].push_back(join_path(cur, fd.cFileName));
            }
        } while (FindNextFileW(fh.get(), &fd));
    }

    // Stage 2 & 3: Partial 8KB hash -> Full CNG SHA-256 verification
    for (auto& [sz, paths] : bySize) {
        if (paths.size() < 2) continue;
        if (cancelGen && cancelGen->load(std::memory_order_relaxed) != generation) return out;

        std::unordered_map<std::wstring, std::vector<std::wstring>> byPartial;
        for (const auto& p : paths) {
            if (cancelGen && cancelGen->load(std::memory_order_relaxed) != generation) return out;
            std::wstring ph = compute_partial_hash_8k(p, sz);
            if (!ph.empty()) byPartial[ph].push_back(p);
        }

        for (auto& [ph, pPaths] : byPartial) {
            if (pPaths.size() < 2) continue;
            if (sz <= 8192) {
                // Already hashed entire file!
                DuplicateGroup g;
                g.fileSize = sz;
                g.sha256 = ph;
                g.paths = std::move(pPaths);
                out.totalWastedBytes += g.wastedBytes();
                out.groups.push_back(std::move(g));
            } else {
                std::unordered_map<std::wstring, std::vector<std::wstring>> byFull;
                for (const auto& p : pPaths) {
                    if (cancelGen && cancelGen->load(std::memory_order_relaxed) != generation) return out;
                    auto hr = compute_file_hashes(p, cancelGen, generation);
                    if (hr.ok) byFull[hr.sha256].push_back(p);
                }
                for (auto& [fh256, fPaths] : byFull) {
                    if (fPaths.size() < 2) continue;
                    DuplicateGroup g;
                    g.fileSize = sz;
                    g.sha256 = fh256;
                    g.paths = std::move(fPaths);
                    out.totalWastedBytes += g.wastedBytes();
                    out.groups.push_back(std::move(g));
                }
            }
        }
    }

    std::sort(out.groups.begin(), out.groups.end(), [](const DuplicateGroup& a, const DuplicateGroup& b) {
        return a.wastedBytes() > b.wastedBytes();
    });
    auto t1 = std::chrono::steady_clock::now();
    out.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    out.completed = true;
    return out;
}

// =========================================================================
// 3. Squarified Treemap Layout (Bruls-Huizing-van Wijk algorithm)
// =========================================================================
static void layout_strip(std::vector<TreemapItem>& items, size_t start, size_t end, const RectF& area, bool horizontal, double stripSum) {
    if (stripSum <= 0.0 || start >= end) return;
    float pos = horizontal ? area.y : area.x;
    for (size_t i = start; i < end; ++i) {
        double frac = (double)items[i].size / stripSum;
        if (horizontal) {
            float h = (float)(area.h * frac);
            items[i].rect = { area.x, pos, area.w, h };
            pos += h;
        } else {
            float w = (float)(area.w * frac);
            items[i].rect = { pos, area.y, w, area.h };
            pos += w;
        }
    }
}

void compute_treemap_layout(std::vector<TreemapItem>& items, const RectF& bounds) {
    // Filter out zero-size items & sort descending
    items.erase(std::remove_if(items.begin(), items.end(), [](const TreemapItem& it) { return it.size == 0; }), items.end());
    std::sort(items.begin(), items.end(), [](const TreemapItem& a, const TreemapItem& b) { return a.size > b.size; });
    if (items.empty() || bounds.w <= 4.0f || bounds.h <= 4.0f) return;

    double totalSize = 0.0;
    for (const auto& it : items) totalSize += (double)it.size;
    if (totalSize <= 0.0) return;

    RectF rem = bounds;
    double remSize = totalSize;
    size_t idx = 0;

    while (idx < items.size() && rem.w > 1.0f && rem.h > 1.0f && remSize > 0.0) {
        bool layVerticalStrip = (rem.w >= rem.h);
        float shortSide = layVerticalStrip ? rem.h : rem.w;
        double totalArea = (double)rem.w * (double)rem.h;

        auto worstAspect = [&](size_t s, size_t e, double sumBytes) -> double {
            double stripArea = totalArea * (sumBytes / remSize);
            double stripW = stripArea / std::max(1.0, (double)shortSide);
            double worst = 0.0;
            for (size_t k = s; k < e; ++k) {
                double a = totalArea * ((double)items[k].size / remSize);
                double h = a / std::max(0.001, stripW);
                double r = std::max(stripW / std::max(0.001, h), h / std::max(0.001, stripW));
                if (r > worst) worst = r;
            }
            return worst;
        };

        size_t end = idx + 1;
        double sumBytes = (double)items[idx].size;
        double bestWorst = worstAspect(idx, end, sumBytes);
        while (end < items.size()) {
            double nextSum = sumBytes + (double)items[end].size;
            double nextWorst = worstAspect(idx, end + 1, nextSum);
            if (nextWorst <= bestWorst) {
                sumBytes = nextSum;
                bestWorst = nextWorst;
                ++end;
            } else {
                break;
            }
        }

        double frac = sumBytes / remSize;
        if (layVerticalStrip) {
            float sw = (float)(rem.w * frac);
            layout_strip(items, idx, end, { rem.x, rem.y, sw, rem.h }, true, sumBytes);
            rem.x += sw;
            rem.w -= sw;
        } else {
            float sh = (float)(rem.h * frac);
            layout_strip(items, idx, end, { rem.x, rem.y, rem.w, sh }, false, sumBytes);
            rem.y += sh;
            rem.h -= sh;
        }
        remSize -= sumBytes;
        idx = end;
    }
}

// =========================================================================
// 4. Git Repo Status & Branch Scanner (UTF-8 / Arabic safe via git -z)
// =========================================================================
static std::wstring find_git_root(const std::wstring& startDir) {
    if (startDir.empty() || startDir == L"This PC" || is_virtual_zip_path(startDir)) return {};
    std::wstring cur = normalize_path(startDir);
    for (int depth = 0; depth < 24; ++depth) {
        std::wstring dotGit = join_path(cur, L".git");
        if (GetFileAttributesW(to_long_path(dotGit).c_str()) != INVALID_FILE_ATTRIBUTES) {
            return cur;
        }
        std::wstring p = parent_path(cur);
        if (p == cur || p == L"This PC") break;
        cur = p;
    }
    return {};
}

static bool run_hidden_process_capture(const std::wstring& cmdLine, std::string& outStdout, DWORD timeoutMs = 4000) {
    SECURITY_ATTRIBUTES sa{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdLine;
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (!ok) { CloseHandle(hRead); return false; }

    outStdout.clear();
    char buf[4096];
    DWORD got = 0;
    auto deadline = GetTickCount64() + timeoutMs;
    while (ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
        outStdout.append(buf, got);
        if (outStdout.size() > 4 * 1024 * 1024 || GetTickCount64() > deadline) break;
    }
    DWORD waitRes = WaitForSingleObject(pi.hProcess, 1500);
    if (waitRes == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 1);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(hRead);
    return exitCode == 0;
}

GitRepoStatus query_git_status(const std::wstring& dirPath) {
    GitRepoStatus st;
    st.dirPath = normalize_path(dirPath);
    st.repoRoot = find_git_root(st.dirPath);
    if (st.repoRoot.empty()) return st;

    st.isRepo = true;
    std::wstring cmd = L"git -C \"" + st.repoRoot + L"\" -c core.quotepath=false status --porcelain=v1 -b -z --untracked-files=normal";
    std::string raw;
    if (!run_hidden_process_capture(cmd, raw, 3000)) return st;

    // Parse NUL-delimited records from git status -z
    size_t i = 0;
    while (i < raw.size()) {
        size_t nul = raw.find('\0', i);
        if (nul == std::string::npos) nul = raw.size();
        std::string rec = raw.substr(i, nul - i);
        i = nul + 1;
        if (rec.size() < 3) continue;

        if (rec[0] == '#' && rec[1] == '#' && rec[2] == ' ') {
            std::string b = rec.substr(3);
            size_t dots = b.find("...");
            if (dots != std::string::npos) b = b.substr(0, dots);
            size_t sp = b.find(' ');
            if (sp != std::string::npos && b.rfind("No commits yet on ", 0) == 0) b = b.substr(18);
            st.branch = utf8_to_wide(b);
            continue;
        }

        char x = rec[0], y = rec[1];
        std::string relUtf8 = rec.substr(3);
        if (x == 'R' || x == 'C') {
            // Skip original path NUL record
            size_t nul2 = raw.find('\0', i);
            i = (nul2 == std::string::npos) ? raw.size() : (nul2 + 1);
        }

        GitStatus gs = GitStatus::None;
        if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) gs = GitStatus::Conflict;
        else if (x == '?' && y == '?') gs = GitStatus::Untracked;
        else if (x == 'R') gs = GitStatus::Renamed;
        else if (x == 'A') gs = GitStatus::Added;
        else if (x == 'D' || y == 'D') gs = GitStatus::Deleted;
        else if (x == 'M' || y == 'M') gs = GitStatus::Modified;
        if (gs == GitStatus::None) continue;

        std::wstring relW = utf8_to_wide(relUtf8);
        std::wstring full = normalize_path(join_path(st.repoRoot, relW));
        st.fileStatuses[lower_path_key(full)] = gs;

        // Bubble up status to ancestor directories inside the repo!
        std::wstring anc = parent_path(full);
        std::wstring rootLow = lower_path_key(st.repoRoot);
        while (!anc.empty() && anc != L"This PC") {
            std::wstring ak = lower_path_key(anc);
            if (ak.size() < rootLow.size()) break;
            auto it = st.fileStatuses.find(ak);
            if (it == st.fileStatuses.end() || it->second == GitStatus::Untracked) {
                st.fileStatuses[ak] = (gs == GitStatus::Untracked) ? GitStatus::Untracked : GitStatus::Modified;
            }
            if (ak == rootLow) break;
            std::wstring p = parent_path(anc);
            if (p == anc) break;
            anc = p;
        }
    }
    return st;
}

// =========================================================================
// 5. Native Archive Compress & Extract (Windows 11 built-in bsdtar tar.exe)
// =========================================================================
ArchiveOpResult compress_paths_to_zip(const std::vector<std::wstring>& paths, const std::wstring& destZipPath) {
    ArchiveOpResult res;
    res.outputPath = destZipPath;
    if (paths.empty()) { res.message = L"No files selected to compress."; return res; }
    std::wstring baseDir = parent_path(paths[0]);
    std::wstring cmd = L"tar.exe -a --options hdrcharset=UTF-8 -cf \"" + destZipPath + L"\" -C \"" + baseDir + L"\"";
    for (const auto& p : paths) {
        cmd += L" \"" + filename_of(p) + L"\"";
    }
    std::string out;
    if (run_hidden_process_capture(cmd, out, 60000)) {
        res.ok = true;
        res.message = L"Compressed " + std::to_wstring(paths.size()) + L" item(s) to " + filename_of(destZipPath);
    } else {
        res.message = L"Archive compression failed.";
    }
    return res;
}

ArchiveOpResult extract_archive_to_dir(const std::wstring& archivePath, const std::wstring& destDir) {
    ArchiveOpResult res;
    res.outputPath = destDir;
    CreateDirectoryW(to_long_path(destDir).c_str(), nullptr);
    std::wstring cmd = L"tar.exe -xf \"" + archivePath + L"\" -C \"" + destDir + L"\"";
    std::string out;
    if (run_hidden_process_capture(cmd, out, 120000)) {
        res.ok = true;
        res.message = L"Extracted " + filename_of(archivePath) + L" to " + filename_of(destDir);
    } else {
        res.message = L"Extraction failed (unsupported format or encrypted archive).";
    }
    return res;
}

std::wstring extract_single_zip_member_to_temp(const std::wstring& archivePath, const std::wstring& internalPath) {
    wchar_t tmpDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpDir);
    std::wstring cacheDir = std::wstring(tmpDir) + L"HosEWPilotZipCache";
    CreateDirectoryW(cacheDir.c_str(), nullptr);
    std::wstring cmd = L"tar.exe -xf \"" + archivePath + L"\" -C \"" + cacheDir + L"\" \"" + internalPath + L"\"";
    std::string out;
    if (!run_hidden_process_capture(cmd, out, 15000)) return {};
    std::wstring rel = internalPath;
    for (auto& c : rel) if (c == L'/') c = L'\\';
    std::wstring extracted = join_path(cacheDir, rel);
    if (GetFileAttributesW(to_long_path(extracted).c_str()) != INVALID_FILE_ATTRIBUTES) return extracted;
    return {};
}

// =========================================================================
// 6. Terminal Launcher & UAC Elevation
// =========================================================================
bool open_terminal_here(const std::wstring& dirPath) {
    std::wstring workDir = (dirPath.empty() || dirPath == L"This PC" || is_virtual_zip_path(dirPath)) ? L"C:\\" : normalize_path(dirPath);
    // 1. Try Windows Terminal (wt.exe)
    HINSTANCE r = ShellExecuteW(nullptr, L"open", L"wt.exe", (L"-d \"" + workDir + L"\"").c_str(), workDir.c_str(), SW_SHOWNORMAL);
    if ((INT_PTR)r > 32) return true;
    // 2. Fallback to PowerShell 7 (pwsh.exe)
    r = ShellExecuteW(nullptr, L"open", L"pwsh.exe", L"-NoExit", workDir.c_str(), SW_SHOWNORMAL);
    if ((INT_PTR)r > 32) return true;
    // 3. Fallback to Windows PowerShell
    r = ShellExecuteW(nullptr, L"open", L"powershell.exe", L"-NoExit", workDir.c_str(), SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

bool is_process_elevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION elev{};
    DWORD cb = sizeof(elev);
    bool isAdmin = false;
    if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &cb)) {
        isAdmin = (elev.TokenIsElevated != 0);
    }
    CloseHandle(tok);
    return isAdmin;
}

bool relaunch_as_admin(const std::wstring& currentPath) {
    wchar_t exePath[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return false;
    std::wstring params;
    if (!currentPath.empty() && currentPath != L"This PC" && !is_virtual_zip_path(currentPath)) {
        std::wstring p = normalize_path(currentPath);
        if (p.size() == 3 && p[1] == L':' && p[2] == L'\\') p.pop_back(); // avoid \" escaping!
        params = L"\"" + p + L"\"";
    }
    SHELLEXECUTEINFOW sei{ sizeof(SHELLEXECUTEINFOW) };
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpParameters = params.empty() ? nullptr : params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

// =========================================================================
// 7. Side-by-Side Text Diff Engine (LCS DP, Arabic UTF-8/UTF-16 safe)
// =========================================================================
static std::vector<std::wstring> read_lines_for_diff(const std::wstring& path, std::wstring& errOut) {
    UniqueHandle f(CreateFileW(to_long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f.valid()) { errOut = L"Cannot open: " + filename_of(path); return {}; }
    LARGE_INTEGER sz{};
    GetFileSizeEx(f.get(), &sz);
    DWORD toRead = (DWORD)std::min<int64_t>(sz.QuadPart, 512 * 1024);
    std::vector<uint8_t> raw(toRead);
    DWORD got = 0;
    if (toRead > 0) ReadFile(f.get(), raw.data(), toRead, &got, nullptr);
    raw.resize(got);

    std::wstring text;
    if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        size_t chars = (raw.size() - 2) / 2;
        text.resize(chars);
        memcpy(text.data(), raw.data() + 2, chars * 2);
    } else {
        size_t start = (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) ? 3 : 0;
        text = utf8_to_wide(std::string_view((const char*)raw.data() + start, raw.size() - start));
    }

    std::vector<std::wstring> lines;
    std::wstring cur;
    for (wchar_t c : text) {
        if (c == L'\r') continue;
        if (c == L'\n') {
            lines.push_back(std::move(cur));
            cur.clear();
            if (lines.size() >= 1200) break;
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty() || lines.empty()) lines.push_back(std::move(cur));
    return lines;
}

FileDiffResult compute_text_diff(const std::wstring& leftPath, const std::wstring& rightPath) {
    FileDiffResult res;
    res.leftPath = leftPath;
    res.rightPath = rightPath;
    res.leftName = filename_of(leftPath);
    res.rightName = filename_of(rightPath);

    auto A = read_lines_for_diff(leftPath, res.error);
    if (!res.error.empty()) return res;
    auto B = read_lines_for_diff(rightPath, res.error);
    if (!res.error.empty()) return res;

    // Trim common prefix & suffix for instant speed on large mostly-identical files
    size_t pre = 0;
    while (pre < A.size() && pre < B.size() && A[pre] == B[pre]) ++pre;
    size_t suf = 0;
    while (suf < (A.size() - pre) && suf < (B.size() - pre) &&
           A[A.size() - 1 - suf] == B[B.size() - 1 - suf]) ++suf;

    for (size_t i = 0; i < pre; ++i) {
        res.rows.push_back({ DiffRowKind::Equal, (int)i + 1, (int)i + 1, A[i], B[i] });
    }

    size_t m = A.size() - pre - suf;
    size_t n = B.size() - pre - suf;

    if (m * n <= 400000) {
        // Exact LCS DP on the differing middle window
        std::vector<uint32_t> dp((m + 1) * (n + 1), 0);
        auto at = [&](size_t i, size_t j) -> uint32_t& { return dp[i * (n + 1) + j]; };
        for (size_t i = m; i-- > 0; ) {
            for (size_t j = n; j-- > 0; ) {
                if (A[pre + i] == B[pre + j]) at(i, j) = at(i + 1, j + 1) + 1;
                else at(i, j) = std::max(at(i + 1, j), at(i, j + 1));
            }
        }
        size_t i = 0, j = 0;
        while (i < m || j < n) {
            if (i < m && j < n && A[pre + i] == B[pre + j]) {
                res.rows.push_back({ DiffRowKind::Equal, (int)(pre + i + 1), (int)(pre + j + 1), A[pre + i], B[pre + j] });
                ++i; ++j;
            } else if (j < n && (i == m || at(i, j + 1) >= at(i + 1, j))) {
                res.rows.push_back({ DiffRowKind::Added, 0, (int)(pre + j + 1), L"", B[pre + j] });
                res.addedCount++;
                ++j;
            } else {
                res.rows.push_back({ DiffRowKind::Removed, (int)(pre + i + 1), 0, A[pre + i], L"" });
                res.removedCount++;
                ++i;
            }
        }
    } else {
        // Fallback linear side-by-side compare for huge differing files
        size_t k = std::max(m, n);
        for (size_t d = 0; d < k; ++d) {
            bool hasL = d < m, hasR = d < n;
            if (hasL && hasR) {
                bool eq = (A[pre + d] == B[pre + d]);
                res.rows.push_back({ eq ? DiffRowKind::Equal : DiffRowKind::Modified, (int)(pre + d + 1), (int)(pre + d + 1), A[pre + d], B[pre + d] });
                if (!eq) res.modifiedCount++;
            } else if (hasL) {
                res.rows.push_back({ DiffRowKind::Removed, (int)(pre + d + 1), 0, A[pre + d], L"" });
                res.removedCount++;
            } else {
                res.rows.push_back({ DiffRowKind::Added, 0, (int)(pre + d + 1), L"", B[pre + d] });
                res.addedCount++;
            }
        }
    }

    for (size_t s = 0; s < suf; ++s) {
        size_t ai = A.size() - suf + s;
        size_t bi = B.size() - suf + s;
        res.rows.push_back({ DiffRowKind::Equal, (int)ai + 1, (int)bi + 1, A[ai], B[bi] });
    }
    return res;
}

// =========================================================================
// 8. Quick Look Audio Preview Player (WinMM MCI)
// =========================================================================
bool AudioPreviewPlayer::play(const std::wstring& path) {
    stop();
    std::wstring openCmd = L"open \"" + path + L"\" alias hp_audio";
    if (mciSendStringW(openCmd.c_str(), nullptr, 0, nullptr) != 0) return false;
    mciSendStringW(L"set hp_audio time format milliseconds", nullptr, 0, nullptr);
    if (mciSendStringW(L"play hp_audio", nullptr, 0, nullptr) != 0) {
        mciSendStringW(L"close hp_audio", nullptr, 0, nullptr);
        return false;
    }
    playing_ = true;
    paused_ = false;
    currentPath_ = path;
    return true;
}

void AudioPreviewPlayer::toggle_pause() {
    if (!playing_) return;
    if (paused_) {
        mciSendStringW(L"resume hp_audio", nullptr, 0, nullptr);
        paused_ = false;
    } else {
        mciSendStringW(L"pause hp_audio", nullptr, 0, nullptr);
        paused_ = true;
    }
}

void AudioPreviewPlayer::stop() {
    if (playing_) {
        mciSendStringW(L"stop hp_audio", nullptr, 0, nullptr);
        mciSendStringW(L"close hp_audio", nullptr, 0, nullptr);
    }
    playing_ = false;
    paused_ = false;
    currentPath_.clear();
}

std::pair<uint64_t, uint64_t> AudioPreviewPlayer::get_progress() const {
    if (!playing_) return { 0, 0 };
    wchar_t posBuf[64]{}, lenBuf[64]{};
    mciSendStringW(L"status hp_audio position", posBuf, 64, nullptr);
    mciSendStringW(L"status hp_audio length", lenBuf, 64, nullptr);
    return { _wcstoui64(posBuf, nullptr, 10), _wcstoui64(lenBuf, nullptr, 10) };
}

} // namespace hp
