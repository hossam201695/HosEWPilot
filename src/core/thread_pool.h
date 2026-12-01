#pragma once
#include <thread>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <atomic>
#include <objbase.h>

namespace hp {

// Priority background thread pool with COM STA/MTA initialization per worker.
// Tasks with higher priority execute first (e.g., active directory load > thumbnails > folder sizes).
class ThreadPool {
public:
    enum class Priority : int { Low = 0, Normal = 1, High = 2, Urgent = 3 };

    explicit ThreadPool(size_t workerCount = 0, bool initComMta = true, bool lowPriority = false)
        : initComMta_(initComMta), lowPriority_(lowPriority) {
        if (workerCount == 0) {
            unsigned hw = std::thread::hardware_concurrency();
            workerCount = std::clamp<size_t>(hw ? hw : 4, 4, 12);
        }
        workers_.reserve(workerCount);
        for (size_t i = 0; i < workerCount; ++i) {
            workers_.emplace_back([this] { worker_loop(); });
        }
    }

    ~ThreadPool() { shutdown(); }

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    void submit(Priority prio, std::function<void()> fn) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (stop_) return;
            queue_.push({ (int)prio, ++seq_, std::move(fn) });
        }
        cv_.notify_one();
    }

    void submit(std::function<void()> fn) {
        submit(Priority::Normal, std::move(fn));
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (stop_) return;
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) t.join();
        }
        workers_.clear();
    }

private:
    struct Item {
        int prio;
        uint64_t seq;
        std::function<void()> fn;
        bool operator<(const Item& o) const {
            if (prio != o.prio) return prio < o.prio;
            return seq > o.seq; // FIFO within same priority
        }
    };

    void worker_loop() {
        if (lowPriority_) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        HRESULT hr = CoInitializeEx(nullptr, initComMta_ ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED);
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [this] { return stop_ || !queue_.empty(); });
                if (stop_ && queue_.empty()) break;
                task = std::move(const_cast<Item&>(queue_.top()).fn);
                queue_.pop();
            }
            if (task) {
                try { task(); } catch (...) {}
            }
        }
        if (SUCCEEDED(hr)) CoUninitialize();
    }

    bool initComMta_ = true;
    bool lowPriority_ = false;
    std::mutex mu_;
    std::condition_variable cv_;
    std::priority_queue<Item> queue_;
    std::vector<std::thread> workers_;
    uint64_t seq_ = 0;
    bool stop_ = false;
};

} // namespace hp
