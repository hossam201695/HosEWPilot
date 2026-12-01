#pragma once
#include "../core/types.h"
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <deque>
#include <array>
#include <functional>

namespace hp {

enum class TransferKind : int { Copy = 0, Move = 1, Trash = 2, DeletePermanent = 3 };
enum class TransferState : int { Queued = 0, Scanning = 1, Running = 2, Paused = 3, WaitingConflict = 4, Done = 5, Cancelled = 6, Failed = 7 };
enum class ConflictAction : int { None = 0, Overwrite = 1, OverwriteIfNewer = 2, Skip = 3, AutoRename = 4 };

struct ConflictPrompt {
    uint64_t jobId = 0;
    std::wstring srcPath;
    std::wstring dstPath;
    uint64_t srcSize = 0;
    uint64_t dstSize = 0;
    FILETIME srcMod{};
    FILETIME dstMod{};
};

struct TransferJobSnapshot {
    uint64_t id = 0;
    TransferKind kind = TransferKind::Copy;
    TransferState state = TransferState::Queued;
    std::wstring label;       // e.g. "Copy 14 items -> D:\Backup"
    std::wstring currentFile;
    std::wstring destDir;
    std::wstring errorMsg;
    uint64_t totalBytes = 0;
    uint64_t doneBytes = 0;
    uint64_t totalItems = 0;
    uint64_t doneItems = 0;
    double speedBps = 0.0;
    double etaSeconds = 0.0;
    bool usingParallelSsd = false;
    std::array<float, 60> speedHistory{}; // MB/s samples for sparkline graph
    uint32_t historyCount = 0;
};

class TransferEngine {
public:
    explicit TransferEngine(std::function<void()> onNotifyUi);
    ~TransferEngine();

    TransferEngine(const TransferEngine&) = delete;
    TransferEngine& operator=(const TransferEngine&) = delete;

    uint64_t enqueue_copy(const std::vector<std::wstring>& sources, const std::wstring& destDir);
    uint64_t enqueue_move(const std::vector<std::wstring>& sources, const std::wstring& destDir);
    uint64_t enqueue_trash(const std::vector<std::wstring>& targets);
    uint64_t enqueue_delete_permanent(const std::vector<std::wstring>& targets);

    void toggle_pause(uint64_t jobId);
    void cancel_job(uint64_t jobId);
    void clear_finished();
    void resolve_conflict(uint64_t jobId, ConflictAction action, bool applyAll);

    std::vector<TransferJobSnapshot> get_snapshots() const;
    std::optional<ConflictPrompt> get_active_conflict() const;
    bool has_active_jobs() const;

private:
    struct WorkItem {
        std::wstring src;
        std::wstring dst;
        uint64_t size = 0;
        bool isDir = false;
        bool sameVolMove = false;
    };

    struct Job {
        uint64_t id = 0;
        TransferKind kind = TransferKind::Copy;
        std::atomic<int> state{ (int)TransferState::Queued };
        std::atomic<bool> paused{ false };
        std::atomic<bool> cancelled{ false };
        std::vector<std::wstring> sources;
        std::wstring destDir;
        std::wstring label;

        mutable std::mutex dataMu;
        std::wstring currentFile;
        std::wstring errorMsg;
        std::array<float, 60> speedHistory{};
        uint32_t historyCount = 0;
        double speedBps = 0.0;
        double etaSeconds = 0.0;
        bool usingParallelSsd = false;

        std::atomic<uint64_t> totalBytes{ 0 };
        std::atomic<uint64_t> doneBytes{ 0 };
        std::atomic<uint64_t> totalItems{ 0 };
        std::atomic<uint64_t> doneItems{ 0 };

        // Conflict synchronization
        std::mutex conflictMu;
        std::condition_variable conflictCv;
        ConflictAction defaultConflict = ConflictAction::None;
        ConflictAction pendingResolution = ConflictAction::None;
        bool waitingConflict = false;
        ConflictPrompt conflictInfo;
    };

    void dispatcher_loop();
    void run_job(std::shared_ptr<Job> job);
    void run_copy_or_move(const std::shared_ptr<Job>& job);
    void run_trash(const std::shared_ptr<Job>& job);
    void run_delete_permanent(const std::shared_ptr<Job>& job);

    bool copy_single_file_fast(const std::shared_ptr<Job>& job, const std::wstring& src, const std::wstring& dst, uint64_t fileSize, bool deleteSourceAfter);
    ConflictAction ask_conflict(const std::shared_ptr<Job>& job, const std::wstring& src, const std::wstring& dst);
    std::wstring make_unique_path(const std::wstring& dst);
    bool wait_if_paused(const std::shared_ptr<Job>& job);

    std::function<void()> onNotifyUi_;
    mutable std::mutex jobsMu_;
    std::condition_variable queueCv_;
    std::vector<std::shared_ptr<Job>> jobs_;
    std::deque<std::shared_ptr<Job>> pendingQueue_;
    std::atomic<uint64_t> nextId_{ 1 };
    std::atomic<bool> shutdown_{ false };
    std::thread dispatcher_;
};

} // namespace hp
