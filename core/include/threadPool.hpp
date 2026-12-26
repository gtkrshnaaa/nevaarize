/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * ThreadPool.hpp - Nevaarize Concurrency Runtime
 *
 * Lazily started, CPU-budget-aware worker pool used by async/await tasks.
 */

#ifndef NEVAARIZE_THREAD_POOL_HPP
#define NEVAARIZE_THREAD_POOL_HPP

#include "runtime_policy.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace nevaarize {

using ThreadPoolTask = std::move_only_function<void()>;

void releaseThreadGC();

class ThreadPool {
public:
    static ThreadPool& instance() {
        static ThreadPool pool;
        return pool;
    }

    bool submit(ThreadPoolTask task) {
        ensureStarted();
        if (!task) return false;
        size_t maxQueueSize = nevaarize::maxAsyncQueueLimitCached();
        {
            std::unique_lock<std::mutex> lock(queueMutex);
            if (threadPoolWorkerContext) {
                while (!stopping && maxQueueSize != 0 && tasks.size() >= maxQueueSize) {
                    lock.unlock();
                    ensureDeadlockRelief();
                    lock.lock();
                    maxQueueSize = nevaarize::maxAsyncQueueLimitCached();
                }
            } else {
                notFull.wait(lock, [this, maxQueueSize]() {
                    return maxQueueSize == 0 || tasks.size() < maxQueueSize || stopping;
                });
            }
            bool wasEmpty = tasks.empty();
            tasks.push_back(std::move(task));
            if (wasEmpty) condition.notify_one();
        }
        return true;
    }

    // Called by a worker before blocking on another task. If every pool worker is
    // occupied and work remains queued, start a bounded overflow worker so nested
    // awaits cannot deadlock the fixed AST worker set.
    void ensureDeadlockRelief() {
        ensureStarted();
        bool spawn = false;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if (tasks.empty()) return;
            if (activeWorkers.load(std::memory_order_acquire) < workers.size()) return;
            if (overflowWorkers.load(std::memory_order_acquire) >= MAX_OVERFLOW_WORKERS) return;
            overflowWorkers.fetch_add(1, std::memory_order_acq_rel);
            spawn = true;
        }
        if (!spawn) return;
        try {
            std::lock_guard<std::mutex> helpersLock(helpersMutex);
            helpers.emplace_back([this]() { overflowWorkerLoop(); });
        } catch (...) {
            overflowWorkers.fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    size_t workerCount() const {
        std::lock_guard<std::mutex> lock(queueMutex);
        return workers.size();
    }

    size_t pendingTasks() const {
        std::lock_guard<std::mutex> lock(queueMutex);
        return tasks.size();
    }

    void stopAndDrain() {
        if (!startedFlag.load(std::memory_order_acquire)) return;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            stopping = true;
        }
        condition.notify_all();
        notFull.notify_all();
        for (auto& worker : workers) {
            if (worker.joinable()) worker.join();
        }
        workers.clear();
        {
            std::lock_guard<std::mutex> helpersLock(helpersMutex);
            for (auto& helper : helpers) {
                if (helper.joinable()) helper.join();
            }
            helpers.clear();
        }
        std::lock_guard<std::mutex> lock(queueMutex);
        overflowWorkers.store(0, std::memory_order_release);
        started = false;
        stopping = false;
        startedFlag.store(false, std::memory_order_release);
    }

    ~ThreadPool() {
        stopAndDrain();
    }

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

private:
    static constexpr size_t MAX_OVERFLOW_WORKERS = 1024;
    inline static thread_local bool threadPoolWorkerContext = false;

    ThreadPool() = default;

    void ensureStarted() {
        std::lock_guard<std::mutex> lock(queueMutex);
        if (started || stopping) return;
        started = true;
        size_t count = nevaarize::availableCpuCount();
        if (count == 0) count = 1;
        workers.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            workers.emplace_back([this]() { workerLoop(); });
        }
        startedFlag.store(true, std::memory_order_release);
    }

    void executeTask(ThreadPoolTask& task) {
        bool previousWorkerContext = threadPoolWorkerContext;
        threadPoolWorkerContext = true;
        activeWorkers.fetch_add(1, std::memory_order_acq_rel);
        try {
            task();
        } catch (...) {
        }
        activeWorkers.fetch_sub(1, std::memory_order_acq_rel);
        threadPoolWorkerContext = previousWorkerContext;
    }

    void workerLoop() {
        while (true) {
            ThreadPoolTask task;
            {
                std::unique_lock<std::mutex> lock(queueMutex);
                condition.wait(lock, [this]() {
                    return stopping || !tasks.empty();
                });
                if (stopping && tasks.empty()) {
                    lock.unlock();
                    releaseThreadGC();
                    return;
                }
                task = std::move(tasks.front());
                tasks.pop_front();
            }
            notFull.notify_one();
            executeTask(task);
        }
    }

    void overflowWorkerLoop() {
        while (true) {
            ThreadPoolTask task;
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                if (tasks.empty()) {
                    overflowWorkers.fetch_sub(1, std::memory_order_acq_rel);
                    notFull.notify_one();
                    releaseThreadGC();
                    return;
                }
                task = std::move(tasks.front());
                tasks.pop_front();
            }
            notFull.notify_one();
            executeTask(task);
        }
    }

    std::vector<std::thread> workers;
    std::vector<std::thread> helpers;
    std::deque<ThreadPoolTask> tasks;
    mutable std::mutex queueMutex;
    mutable std::mutex helpersMutex;
    std::condition_variable condition;
    std::condition_variable notFull;
    std::atomic<size_t> activeWorkers{0};
    std::atomic<bool> startedFlag{false};
    std::atomic<size_t> overflowWorkers{0};
    bool started = false;
    bool stopping = false;
};


inline void runParallelJobs(size_t jobCount, const std::function<void(size_t)>& fn) {
    if (jobCount == 0 || !fn) return;
    size_t budget = nevaarize::availableCpuCount();
    if (budget == 0) budget = 1;
    if (jobCount > budget) jobCount = budget;
    if (jobCount <= 1) {
        for (size_t i = 0; i < jobCount; ++i) fn(i);
        return;
    }
    struct Completion {
        std::mutex mutex;
        std::condition_variable cv;
        std::atomic<size_t> remaining{0};
    };
    auto completion = std::make_shared<Completion>();
    completion->remaining.store(jobCount, std::memory_order_release);
    ThreadPool& pool = ThreadPool::instance();
    for (size_t i = 0; i < jobCount; ++i) {
        bool submitted = pool.submit([completion, i, fn]() {
            try {
                fn(i);
            } catch (...) {
            }
            if (completion->remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard<std::mutex> lock(completion->mutex);
                completion->cv.notify_all();
            }
        });
        if (!submitted) {
            fn(i);
            if (completion->remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard<std::mutex> lock(completion->mutex);
                completion->cv.notify_all();
            }
        }
    }
    while (completion->remaining.load(std::memory_order_acquire) != 0) {
        pool.ensureDeadlockRelief();
        std::unique_lock<std::mutex> lock(completion->mutex);
        completion->cv.wait_for(lock, std::chrono::milliseconds(1), [&completion]() {
            return completion->remaining.load(std::memory_order_acquire) == 0;
        });
    }
}

} // namespace nevaarize

#endif // NEVAARIZE_THREAD_POOL_HPP
