#include "core/jobs.h"
#include <chrono>

#if defined(__linux__)
#include <sched.h>
#include <unistd.h>
bool pinThisThread(int core) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    return sched_setaffinity(0, sizeof(set), &set) == 0;
}
int currentThreadId() { return int(gettid()); }
#else
bool pinThisThread(int) { return false; }
int currentThreadId() { return 0; }
#endif

std::vector<int> JobPool::threadIds() {
    std::lock_guard<std::mutex> lk(mutex_);
    return tids_;
}

void JobPool::start(int workers, const std::vector<int>& cores) {
    stop();
    quit_ = false;
    tids_.clear();
    for (int i = 0; i < workers; ++i) {
        int core = i < int(cores.size()) ? cores[i] : -1;
        threads_.emplace_back([this, core] {
            if (core >= 0) pinThisThread(core);
            if (int tid = currentThreadId()) {
                std::lock_guard<std::mutex> lk(mutex_);
                tids_.push_back(tid);
            }
            workerLoop();
        });
    }
}

void JobPool::stop() {
    if (threads_.empty()) return;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        quit_ = true;
        generation_.fetch_add(1);
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
    threads_.clear();
}

long long JobPool::runChunks(Job& job) {
    long long done = 0;
    for (;;) {
        int b = job.next.fetch_add(job.chunk);
        if (b >= job.count) break;
        int e = b + job.chunk < job.count ? b + job.chunk : job.count;
        (*job.fn)(b, e);
        done += e - b;
        job.remaining.fetch_sub(e - b, std::memory_order_acq_rel);
    }
    return done;
}

void JobPool::workerLoop() {
    uint32_t seen = generation_.load();
    for (;;) {
        auto spinUntil = std::chrono::steady_clock::now() + std::chrono::microseconds(250);
        while (generation_.load(std::memory_order_acquire) == seen && !quit_.load()) {
            if (std::chrono::steady_clock::now() > spinUntil) {
                std::unique_lock<std::mutex> lk(mutex_);
                cv_.wait(lk, [&] { return generation_.load() != seen || quit_.load(); });
                break;
            }
            std::this_thread::yield();
        }
        if (quit_.load()) return;
        Job* job = nullptr;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            seen = generation_.load();
            job = job_;
            if (job) job->refs.fetch_add(1);
        }
        if (job) {
            statWorkers.fetch_add(runChunks(*job), std::memory_order_relaxed);
            job->refs.fetch_sub(1, std::memory_order_acq_rel);
        }
    }
}

void JobPool::parallelFor(int count, int chunk, const std::function<void(int, int)>& fn) {
    if (count <= 0) return;
    if (chunk < 1) chunk = 1;
    if (threads_.empty() || count <= chunk) { fn(0, count); return; }
    Job job;
    job.fn = &fn;
    job.count = count;
    job.chunk = chunk;
    job.remaining.store(count);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        job_ = &job;
        generation_.fetch_add(1, std::memory_order_release);
    }
    cv_.notify_all();
    statCaller.fetch_add(runChunks(job), std::memory_order_relaxed);
    while (job.remaining.load(std::memory_order_acquire) > 0) std::this_thread::yield();
    {
        std::lock_guard<std::mutex> lk(mutex_);
        job_ = nullptr;
    }
    while (job.refs.load(std::memory_order_acquire) > 0) std::this_thread::yield();
}

void AsyncTask::start(std::function<void()> fn) {
    fn_ = std::move(fn);
    quit_ = false;
    thread_ = std::thread([this] {
        tid_.store(currentThreadId());
        for (;;) {
            std::unique_lock<std::mutex> lk(m_);
            cv_.wait(lk, [&] { return pending_ || quit_; });
            if (quit_) return;
            pending_ = false;
            busy_ = true;
            lk.unlock();
            fn_();
            lk.lock();
            busy_ = false;
            cv_.notify_all();
        }
    });
}

void AsyncTask::kick() {
    std::lock_guard<std::mutex> lk(m_);
    pending_ = true;
    cv_.notify_all();
}

void AsyncTask::wait() {
    std::unique_lock<std::mutex> lk(m_);
    cv_.wait(lk, [&] { return !pending_ && !busy_; });
}

void AsyncTask::stop() {
    if (!thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(m_);
        quit_ = true;
    }
    cv_.notify_all();
    thread_.join();
}
