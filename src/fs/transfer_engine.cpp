#include "transfer_engine.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <chrono>

namespace hp {

TransferEngine::TransferEngine(std::function<void()> onNotifyUi)
    : onNotifyUi_(std::move(onNotifyUi)) {
    dispatcher_ = std::thread([this] { dispatcher_loop(); });
}

TransferEngine::~TransferEngine() {
    shutdown_.store(true);
    {
        std::lock_guard<std::mutex> lk(jobsMu_);
        for (auto& j : jobs_) {
            j->cancelled.store(true);
            j->paused.store(false);
            std::lock_guard<std::mutex> clk(j->conflictMu);
            j->pendingResolution = ConflictAction::Skip;
            j->conflictCv.notify_all();
        }
    }
    queueCv_.notify_all();
    if (dispatcher_.joinable()) dispatcher_.join();
}

uint64_t TransferEngine::enqueue_copy(const std::vector<std::wstring>& sources, const std::wstring& destDir) {
    if (sources.empty() || destDir.empty()) return 0;
    auto job = std::make_shared<Job>();
    job->id = nextId_.fetch_add(1);
    job->kind = TransferKind::Copy;
    job->sources = sources;
    job->destDir = normalize_path(destDir);
    job->label = L"Copy " + std::to_wstring(sources.size()) + (sources.size() == 1 ? L" item" : L" items") + L" -> " + filename_of(job->destDir);
    {
        std::lock_guard<std::mutex> lk(jobsMu_);
        jobs_.push_back(job);
        pendingQueue_.push_back(job);
    }
    queueCv_.notify_one();
    if (onNotifyUi_) onNotifyUi_();
    return job->id;
}

uint64_t TransferEngine::enqueue_move(const std::vector<std::wstring>& sources, const std::wstring& destDir) {
    if (sources.empty() || destDir.empty()) return 0;
    auto job = std::make_shared<Job>();
    job->id = nextId_.fetch_add(1);
    job->kind = TransferKind::Move;
    job->sources = sources;
    job->destDir = normalize_path(destDir);
    job->label = L"Move " + std::to_wstring(sources.size()) + (sources.size() == 1 ? L" item" : L" items") + L" -> " + filename_of(job->destDir);
    {
        std::lock_guard<std::mutex> lk(jobsMu_);
        jobs_.push_back(job);
        pendingQueue_.push_back(job);
    }
    queueCv_.notify_one();
    if (onNotifyUi_) onNotifyUi_();
    return job->id;
}

uint64_t TransferEngine::enqueue_trash(const std::vector<std::wstring>& targets) {
    if (targets.empty()) return 0;
    auto job = std::make_shared<Job>();
    job->id = nextId_.fetch_add(1);
    job->kind = TransferKind::Trash;
    job->sources = targets;
    job->label = L"Recycle " + std::to_wstring(targets.size()) + (targets.size() == 1 ? L" item" : L" items");
    {
        std::lock_guard<std::mutex> lk(jobsMu_);
        jobs_.push_back(job);
        pendingQueue_.push_back(job);
    }
    queueCv_.notify_one();
    if (onNotifyUi_) onNotifyUi_();
    return job->id;
}

uint64_t TransferEngine::enqueue_delete_permanent(const std::vector<std::wstring>& targets) {
    if (targets.empty()) return 0;
    auto job = std::make_shared<Job>();
    job->id = nextId_.fetch_add(1);
    job->kind = TransferKind::DeletePermanent;
    job->sources = targets;
    job->label = L"Delete permanently " + std::to_wstring(targets.size()) + (targets.size() == 1 ? L" item" : L" items");
    {
        std::lock_guard<std::mutex> lk(jobsMu_);
        jobs_.push_back(job);
        pendingQueue_.push_back(job);
    }
    queueCv_.notify_one();
    if (onNotifyUi_) onNotifyUi_();
    return job->id;
}

void TransferEngine::toggle_pause(uint64_t jobId) {
    std::lock_guard<std::mutex> lk(jobsMu_);
    for (auto& j : jobs_) {
        if (j->id == jobId) {
            bool np = !j->paused.load();
            j->paused.store(np);
            int cur = j->state.load();
            if (cur == (int)TransferState::Running && np) j->state.store((int)TransferState::Paused);
            else if (cur == (int)TransferState::Paused && !np) j->state.store((int)TransferState::Running);
            break;
        }
    }
    if (onNotifyUi_) onNotifyUi_();
}

void TransferEngine::cancel_job(uint64_t jobId) {
    std::lock_guard<std::mutex> lk(jobsMu_);
    for (auto& j : jobs_) {
        if (j->id == jobId) {
            j->cancelled.store(true);
            j->paused.store(false);
            if (j->state.load() == (int)TransferState::Queued) {
                j->state.store((int)TransferState::Cancelled);
            }
            std::lock_guard<std::mutex> clk(j->conflictMu);
            j->pendingResolution = ConflictAction::Skip;
            j->conflictCv.notify_all();
            break;
        }
    }
    if (onNotifyUi_) onNotifyUi_();
}

void TransferEngine::clear_finished() {
    std::lock_guard<std::mutex> lk(jobsMu_);
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const std::shared_ptr<Job>& j) {
        auto st = (TransferState)j->state.load();
        return st == TransferState::Done || st == TransferState::Cancelled || st == TransferState::Failed;
    }), jobs_.end());
    if (onNotifyUi_) onNotifyUi_();
}

void TransferEngine::resolve_conflict(uint64_t jobId, ConflictAction action, bool applyAll) {
    std::lock_guard<std::mutex> lk(jobsMu_);
    for (auto& j : jobs_) {
        if (j->id == jobId) {
            std::lock_guard<std::mutex> clk(j->conflictMu);
            if (applyAll) j->defaultConflict = action;
            j->pendingResolution = action;
            j->waitingConflict = false;
            j->state.store((int)TransferState::Running);
            j->conflictCv.notify_all();
            break;
        }
    }
    if (onNotifyUi_) onNotifyUi_();
}

std::vector<TransferJobSnapshot> TransferEngine::get_snapshots() const {
    std::vector<TransferJobSnapshot> out;
    std::lock_guard<std::mutex> lk(jobsMu_);
    out.reserve(jobs_.size());
    for (const auto& j : jobs_) {
        TransferJobSnapshot s;
        s.id = j->id;
        s.kind = j->kind;
        s.state = (TransferState)j->state.load();
        s.label = j->label;
        s.destDir = j->destDir;
        s.totalBytes = j->totalBytes.load();
        s.doneBytes = j->doneBytes.load();
        s.totalItems = j->totalItems.load();
        s.doneItems = j->doneItems.load();
        {
            std::lock_guard<std::mutex> dlk(j->dataMu);
            s.currentFile = j->currentFile;
            s.errorMsg = j->errorMsg;
            s.speedBps = j->speedBps;
            s.etaSeconds = j->etaSeconds;
            s.usingParallelSsd = j->usingParallelSsd;
            s.speedHistory = j->speedHistory;
            s.historyCount = j->historyCount;
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::optional<ConflictPrompt> TransferEngine::get_active_conflict() const {
    std::lock_guard<std::mutex> lk(jobsMu_);
    for (const auto& j : jobs_) {
        std::lock_guard<std::mutex> clk(j->conflictMu);
        if (j->waitingConflict) return j->conflictInfo;
    }
    return std::nullopt;
}

bool TransferEngine::has_active_jobs() const {
    std::lock_guard<std::mutex> lk(jobsMu_);
    for (const auto& j : jobs_) {
        auto st = (TransferState)j->state.load();
        if (st == TransferState::Queued || st == TransferState::Scanning ||
            st == TransferState::Running || st == TransferState::Paused || st == TransferState::WaitingConflict) {
            return true;
        }
    }
    return false;
}

void TransferEngine::dispatcher_loop() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    while (!shutdown_.load()) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> lk(jobsMu_);
            queueCv_.wait(lk, [this] { return shutdown_.load() || !pendingQueue_.empty(); });
            if (shutdown_.load()) break;
            job = pendingQueue_.front();
            pendingQueue_.pop_front();
        }
        if (job && !job->cancelled.load()) {
            run_job(job);
        }
    }
    if (SUCCEEDED(hr)) CoUninitialize();
}

void TransferEngine::run_job(std::shared_ptr<Job> job) {
    if (job->kind == TransferKind::Copy || job->kind == TransferKind::Move) {
        run_copy_or_move(job);
    } else if (job->kind == TransferKind::Trash) {
        run_trash(job);
    } else {
        run_delete_permanent(job);
    }
    if (onNotifyUi_) onNotifyUi_();
}

bool TransferEngine::wait_if_paused(const std::shared_ptr<Job>& job) {
    while (job->paused.load() && !job->cancelled.load() && !shutdown_.load()) {
        Sleep(50);
    }
    return !job->cancelled.load() && !shutdown_.load();
}

std::wstring TransferEngine::make_unique_path(const std::wstring& dst) {
    if (GetFileAttributesW(to_long_path(dst).c_str()) == INVALID_FILE_ATTRIBUTES) return dst;
    std::wstring parent = parent_path(dst);
    std::wstring name = filename_of(dst);
    std::wstring stem = name, dotExt;
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) {
        stem = name.substr(0, dot);
        dotExt = name.substr(dot);
    }
    for (int i = 2; i < 10000; ++i) {
        std::wstring cand = join_path(parent, stem + L" (" + std::to_wstring(i) + L")" + dotExt);
        if (GetFileAttributesW(to_long_path(cand).c_str()) == INVALID_FILE_ATTRIBUTES) return cand;
    }
    return dst;
}

ConflictAction TransferEngine::ask_conflict(const std::shared_ptr<Job>& job, const std::wstring& src, const std::wstring& dst) {
    std::unique_lock<std::mutex> lk(job->conflictMu);
    if (job->defaultConflict != ConflictAction::None) {
        return job->defaultConflict;
    }
    WIN32_FILE_ATTRIBUTE_DATA sd{}, dd{};
    ConflictPrompt cp;
    cp.jobId = job->id;
    cp.srcPath = src;
    cp.dstPath = dst;
    if (GetFileAttributesExW(to_long_path(src).c_str(), GetFileExInfoStandard, &sd)) {
        cp.srcSize = ((uint64_t)sd.nFileSizeHigh << 32) | sd.nFileSizeLow;
        cp.srcMod = sd.ftLastWriteTime;
    }
    if (GetFileAttributesExW(to_long_path(dst).c_str(), GetFileExInfoStandard, &dd)) {
        cp.dstSize = ((uint64_t)dd.nFileSizeHigh << 32) | dd.nFileSizeLow;
        cp.dstMod = dd.ftLastWriteTime;
    }
    job->conflictInfo = std::move(cp);
    job->pendingResolution = ConflictAction::None;
    job->waitingConflict = true;
    job->state.store((int)TransferState::WaitingConflict);
    if (onNotifyUi_) onNotifyUi_();

    job->conflictCv.wait(lk, [&] {
        return job->pendingResolution != ConflictAction::None || job->cancelled.load() || shutdown_.load();
    });
    job->waitingConflict = false;
    return job->pendingResolution;
}

// High-speed chunked streaming copy with NTFS pre-allocation + instant pause/cancel + timestamps preservation
bool TransferEngine::copy_single_file_fast(
    const std::shared_ptr<Job>& job,
    const std::wstring& src,
    const std::wstring& dst,
    uint64_t fileSize,
    bool deleteSourceAfter
) {
    if (!wait_if_paused(job)) return false;

    std::wstring finalDst = dst;
    std::wstring longSrc = to_long_path(src);
    std::wstring longDst = to_long_path(finalDst);

    // Check same-path copy (auto-rename like Explorer: "file (2).ext")
    if (_wcsicmp(src.c_str(), dst.c_str()) == 0) {
        if (deleteSourceAfter) {
            job->doneItems.fetch_add(1);
            job->doneBytes.fetch_add(fileSize);
            return true;
        }
        finalDst = make_unique_path(dst);
        longDst = to_long_path(finalDst);
    } else if (GetFileAttributesW(longDst.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ConflictAction act = ask_conflict(job, src, finalDst);
        if (job->cancelled.load()) return false;
        if (act == ConflictAction::Skip) {
            job->doneItems.fetch_add(1);
            job->doneBytes.fetch_add(fileSize);
            return true;
        }
        if (act == ConflictAction::OverwriteIfNewer) {
            WIN32_FILE_ATTRIBUTE_DATA sd{}, dd{};
            if (GetFileAttributesExW(longSrc.c_str(), GetFileExInfoStandard, &sd) &&
                GetFileAttributesExW(longDst.c_str(), GetFileExInfoStandard, &dd)) {
                if (CompareFileTime(&sd.ftLastWriteTime, &dd.ftLastWriteTime) <= 0) {
                    job->doneItems.fetch_add(1);
                    job->doneBytes.fetch_add(fileSize);
                    return true;
                }
            }
        }
        if (act == ConflictAction::AutoRename) {
            finalDst = make_unique_path(finalDst);
            longDst = to_long_path(finalDst);
        }
    }

    // Open source with sequential scan hint
    UniqueHandle hSrc(CreateFileW(
        longSrc.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr
    ));
    if (!hSrc.valid()) {
        std::lock_guard<std::mutex> dlk(job->dataMu);
        job->errorMsg = L"Cannot read: " + filename_of(src);
        return false;
    }

    BY_HANDLE_FILE_INFORMATION info{};
    GetFileInformationByHandle(hSrc.get(), &info);
    uint64_t actualSize = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;

    // Open destination (clear read-only if overwriting)
    DWORD dstAttr = GetFileAttributesW(longDst.c_str());
    if (dstAttr != INVALID_FILE_ATTRIBUTES && (dstAttr & FILE_ATTRIBUTE_READONLY)) {
        SetFileAttributesW(longDst.c_str(), dstAttr & ~FILE_ATTRIBUTE_READONLY);
    }

    // Use write-through/unbuffered? Sequential buffered with 8 MB chunks + pre-allocation gives top
    // real-world NVMe/SSD speed without 4KB tail-truncation headaches while allowing instant mid-file pause/cancel!
    DWORD createFlags = FILE_FLAG_SEQUENTIAL_SCAN;
    UniqueHandle hDst(CreateFileW(
        longDst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, createFlags, nullptr
    ));
    if (!hDst.valid()) {
        std::lock_guard<std::mutex> dlk(job->dataMu);
        job->errorMsg = L"Cannot write: " + filename_of(finalDst);
        return false;
    }

    // Pre-allocate destination extent on NTFS to avoid fragmentation and boost throughput
    if (actualSize > 0) {
        FILE_END_OF_FILE_INFO eofInfo{};
        eofInfo.EndOfFile.QuadPart = (LONGLONG)actualSize;
        SetFileInformationByHandle(hDst.get(), FileEndOfFileInfo, &eofInfo, sizeof(eofInfo));
    }

    // Adaptive chunk size: 8 MB for large files, 256 KB for small files
    const size_t bufSize = (actualSize >= 4ULL * 1024 * 1024) ? (8ULL * 1024 * 1024) : (256ULL * 1024);
    std::vector<uint8_t> buf(bufSize);

    uint64_t copied = 0;
    while (copied < actualSize) {
        if (!wait_if_paused(job)) {
            hDst.reset();
            DeleteFileW(longDst.c_str()); // clean up partial file on cancel!
            return false;
        }
        DWORD toRead = (DWORD)std::min<uint64_t>(bufSize, actualSize - copied);
        DWORD got = 0;
        if (!ReadFile(hSrc.get(), buf.data(), toRead, &got, nullptr) || got == 0) {
            if (copied < actualSize) {
                hDst.reset();
                DeleteFileW(longDst.c_str());
                return false;
            }
            break;
        }
        DWORD written = 0;
        if (!WriteFile(hDst.get(), buf.data(), got, &written, nullptr) || written != got) {
            hDst.reset();
            DeleteFileW(longDst.c_str());
            std::lock_guard<std::mutex> dlk(job->dataMu);
            job->errorMsg = L"Write failed (disk full?): " + filename_of(finalDst);
            return false;
        }
        copied += written;
        job->doneBytes.fetch_add(written, std::memory_order_relaxed);
    }

    // Preserve original timestamps & attributes
    SetFileTime(hDst.get(), &info.ftCreationTime, &info.ftLastAccessTime, &info.ftLastWriteTime);
    hDst.reset();
    hSrc.reset();
    if (info.dwFileAttributes != INVALID_FILE_ATTRIBUTES) {
        SetFileAttributesW(longDst.c_str(), info.dwFileAttributes & ~(FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_SPARSE_FILE));
    }

    if (deleteSourceAfter) {
        DeleteFileW(longSrc.c_str());
    }
    job->doneItems.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void TransferEngine::run_copy_or_move(const std::shared_ptr<Job>& job) {
    job->state.store((int)TransferState::Scanning);
    if (onNotifyUi_) onNotifyUi_();

    const bool isMove = (job->kind == TransferKind::Move);
    std::vector<WorkItem> dirsToCreate;
    std::vector<WorkItem> smallFiles;
    std::vector<WorkItem> largeFiles;
    std::vector<std::wstring> srcDirsToRemove; // for cross-volume move cleanup

    bool allSsd = is_drive_ssd(drive_letter_of(job->destDir));

    // Phase 1: Scan all sources (fast-path instant MoveFileExW for same-volume moves!)
    for (const auto& src : job->sources) {
        if (job->cancelled.load()) { job->state.store((int)TransferState::Cancelled); return; }
        std::wstring normSrc = normalize_path(src);
        std::wstring name = filename_of(normSrc);
        std::wstring dst = join_path(job->destDir, name);

        if (!is_drive_ssd(drive_letter_of(normSrc))) allSsd = false;

        DWORD attr = GetFileAttributesW(to_long_path(normSrc).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) continue;
        bool isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;

        // Instant same-volume move! (0 bytes copied!)
        if (isMove && is_same_volume(normSrc, job->destDir)) {
            if (_wcsicmp(normSrc.c_str(), dst.c_str()) == 0) continue;
            if (GetFileAttributesW(to_long_path(dst).c_str()) == INVALID_FILE_ATTRIBUTES) {
                job->totalItems.fetch_add(1);
                if (MoveFileExW(to_long_path(normSrc).c_str(), to_long_path(dst).c_str(), 0)) {
                    job->doneItems.fetch_add(1);
                    continue;
                }
            }
        }

        if (!isDir) {
            WIN32_FILE_ATTRIBUTE_DATA fd{};
            uint64_t sz = 0;
            if (GetFileAttributesExW(to_long_path(normSrc).c_str(), GetFileExInfoStandard, &fd)) {
                sz = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            }
            WorkItem wi{ normSrc, dst, sz, false, false };
            job->totalBytes.fetch_add(sz);
            job->totalItems.fetch_add(1);
            if (sz >= 4ULL * 1024 * 1024) largeFiles.push_back(std::move(wi));
            else smallFiles.push_back(std::move(wi));
        } else {
            // Recursive folder walk
            std::wstring rootDst = dst;
            if (_wcsicmp(normSrc.c_str(), rootDst.c_str()) == 0) {
                rootDst = make_unique_path(rootDst);
            }
            std::vector<std::pair<std::wstring, std::wstring>> stack;
            stack.emplace_back(normSrc, rootDst);
            dirsToCreate.push_back({ normSrc, rootDst, 0, true, false });
            if (isMove) srcDirsToRemove.push_back(normSrc);

            while (!stack.empty()) {
                if (job->cancelled.load()) { job->state.store((int)TransferState::Cancelled); return; }
                auto [curSrc, curDst] = std::move(stack.back());
                stack.pop_back();
                WIN32_FIND_DATAW fd{};
                UniqueFindHandle fh(FindFirstFileExW(
                    to_long_path(join_path(curSrc, L"*")).c_str(),
                    FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH
                ));
                if (!fh.valid()) continue;
                do {
                    if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) continue;
                    std::wstring cs = join_path(curSrc, fd.cFileName);
                    std::wstring cd = join_path(curDst, fd.cFileName);
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                        dirsToCreate.push_back({ cs, cd, 0, true, false });
                        if (isMove) srcDirsToRemove.push_back(cs);
                        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
                            stack.emplace_back(std::move(cs), std::move(cd));
                        }
                    } else {
                        uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                        WorkItem wi{ std::move(cs), std::move(cd), sz, false, false };
                        job->totalBytes.fetch_add(sz);
                        job->totalItems.fetch_add(1);
                        if (sz >= 4ULL * 1024 * 1024) largeFiles.push_back(std::move(wi));
                        else smallFiles.push_back(std::move(wi));
                    }
                } while (FindNextFileW(fh.get(), &fd));
            }
        }
    }

    job->state.store((int)TransferState::Running);
    {
        std::lock_guard<std::mutex> dlk(job->dataMu);
        job->usingParallelSsd = allSsd && smallFiles.size() > 4;
    }

    // Create directory tree first
    for (const auto& d : dirsToCreate) {
        CreateDirectoryW(to_long_path(d.dst).c_str(), nullptr);
    }

    // Background telemetry sampler thread (updates MB/s & sparkline every 200ms)
    std::atomic<bool> stopSampler{ false };
    std::thread sampler([&]() {
        uint64_t prevBytes = 0;
        auto prevTime = std::chrono::steady_clock::now();
        double smoothedBps = 0.0;
        while (!stopSampler.load()) {
            Sleep(200);
            auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - prevTime).count();
            uint64_t curBytes = job->doneBytes.load(std::memory_order_relaxed);
            uint64_t totBytes = job->totalBytes.load(std::memory_order_relaxed);
            if (dt > 0.05) {
                double instBps = (double)(curBytes >= prevBytes ? curBytes - prevBytes : 0) / dt;
                smoothedBps = (smoothedBps < 1.0) ? instBps : (smoothedBps * 0.65 + instBps * 0.35);
                double rem = (totBytes > curBytes) ? (double)(totBytes - curBytes) : 0.0;
                double eta = (smoothedBps > 1024.0) ? (rem / smoothedBps) : 0.0;
                {
                    std::lock_guard<std::mutex> dlk(job->dataMu);
                    job->speedBps = smoothedBps;
                    job->etaSeconds = eta;
                    float mbps = (float)(instBps / (1024.0 * 1024.0));
                    if (job->historyCount < 60) {
                        job->speedHistory[job->historyCount++] = mbps;
                    } else {
                        for (int i = 0; i < 59; ++i) job->speedHistory[i] = job->speedHistory[i + 1];
                        job->speedHistory[59] = mbps;
                    }
                }
                prevBytes = curBytes;
                prevTime = now;
                if (onNotifyUi_) onNotifyUi_();
            }
        }
    });

    std::atomic<bool> anyError{ false };

    // Phase 2: Copy small files in parallel on SSD/NVMe (6 threads!), sequential on HDD (1 thread!)
    if (!smallFiles.empty() && !job->cancelled.load()) {
        size_t numThreads = allSsd ? std::min<size_t>(6, smallFiles.size()) : 1;
        std::atomic<size_t> nextIdx{ 0 };
        std::vector<std::thread> pool;
        pool.reserve(numThreads);
        for (size_t t = 0; t < numThreads; ++t) {
            pool.emplace_back([&]() {
                while (!job->cancelled.load()) {
                    size_t idx = nextIdx.fetch_add(1);
                    if (idx >= smallFiles.size()) break;
                    const auto& wi = smallFiles[idx];
                    {
                        std::lock_guard<std::mutex> dlk(job->dataMu);
                        job->currentFile = filename_of(wi.src);
                    }
                    if (!copy_single_file_fast(job, wi.src, wi.dst, wi.size, isMove)) {
                        if (!job->cancelled.load()) anyError.store(true);
                    }
                }
            });
        }
        for (auto& th : pool) th.join();
    }

    // Phase 3: Copy large files sequentially with 8 MB pre-allocated buffers (maximizes NVMe & HDD sustained bandwidth!)
    for (const auto& wi : largeFiles) {
        if (job->cancelled.load()) break;
        {
            std::lock_guard<std::mutex> dlk(job->dataMu);
            job->currentFile = filename_of(wi.src);
        }
        if (!copy_single_file_fast(job, wi.src, wi.dst, wi.size, isMove)) {
            if (!job->cancelled.load()) anyError.store(true);
        }
    }

    // Clean up empty source directories on cross-volume move (deepest first)
    if (isMove && !job->cancelled.load() && !anyError.load()) {
        for (auto it = srcDirsToRemove.rbegin(); it != srcDirsToRemove.rend(); ++it) {
            RemoveDirectoryW(to_long_path(*it).c_str());
        }
    }

    stopSampler.store(true);
    if (sampler.joinable()) sampler.join();

    if (job->cancelled.load()) job->state.store((int)TransferState::Cancelled);
    else if (anyError.load()) job->state.store((int)TransferState::Failed);
    else job->state.store((int)TransferState::Done);
}

void TransferEngine::run_trash(const std::shared_ptr<Job>& job) {
    job->state.store((int)TransferState::Running);
    job->totalItems.store(job->sources.size());
    if (onNotifyUi_) onNotifyUi_();

    ComPtr<IFileOperation> pfo;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo));
    if (SUCCEEDED(hr) && pfo) {
        pfo->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOFX_EARLYFAILURE);
        for (const auto& p : job->sources) {
            ComPtr<IShellItem> item;
            if (SUCCEEDED(SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
                pfo->DeleteItem(item.Get(), nullptr);
            }
        }
        hr = pfo->PerformOperations();
        if (SUCCEEDED(hr)) {
            job->doneItems.store(job->sources.size());
            job->state.store((int)TransferState::Done);
            return;
        }
    }
    {
        std::lock_guard<std::mutex> dlk(job->dataMu);
        job->errorMsg = L"Recycle Bin operation failed.";
    }
    job->state.store((int)TransferState::Failed);
}

static bool delete_tree_recursive(const std::wstring& path, const std::atomic<bool>& cancelled) {
    if (cancelled.load()) return false;
    std::wstring lp = to_long_path(path);
    DWORD attr = GetFileAttributesW(lp.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return true;
    if (attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(lp.c_str(), attr & ~FILE_ATTRIBUTE_READONLY);

    if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        if (attr & FILE_ATTRIBUTE_DIRECTORY) return RemoveDirectoryW(lp.c_str()) != 0;
        return DeleteFileW(lp.c_str()) != 0;
    }

    WIN32_FIND_DATAW fd{};
    UniqueFindHandle fh(FindFirstFileExW(
        to_long_path(join_path(path, L"*")).c_str(),
        FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH
    ));
    if (fh.valid()) {
        do {
            if (cancelled.load()) return false;
            if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0))) continue;
            delete_tree_recursive(join_path(path, fd.cFileName), cancelled);
        } while (FindNextFileW(fh.get(), &fd));
    }
    return RemoveDirectoryW(lp.c_str()) != 0;
}

void TransferEngine::run_delete_permanent(const std::shared_ptr<Job>& job) {
    job->state.store((int)TransferState::Running);
    job->totalItems.store(job->sources.size());
    bool ok = true;
    for (const auto& p : job->sources) {
        if (job->cancelled.load()) { job->state.store((int)TransferState::Cancelled); return; }
        {
            std::lock_guard<std::mutex> dlk(job->dataMu);
            job->currentFile = filename_of(p);
        }
        if (!delete_tree_recursive(p, job->cancelled)) ok = false;
        job->doneItems.fetch_add(1);
        if (onNotifyUi_) onNotifyUi_();
    }
    job->state.store((int)(ok ? TransferState::Done : TransferState::Failed));
}

} // namespace hp
