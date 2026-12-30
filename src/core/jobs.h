// Tiny fork-join thread pool. parallelFor splits an index range across the workers and the
// calling thread; it returns when every index is done and no worker still holds the job.
// Workers spin briefly before sleeping so back-to-back sim passes don't pay a wake-up each time.
#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

class JobPool {
public:
    // cores: optional CPU numbers to pin the workers to, one each (Android / Linux only).
    void start(int workers, const std::vector<int>& cores = {});
    void stop();
    int workerCount() const { return int(threads_.size()); }
    // OS thread ids of the workers that have started (empty where there is no such thing).
    std::vector<int> threadIds();
    // fn(begin, end) is called on chunks of [0, count).
    void parallelFor(int count, int chunk, const std::function<void(int, int)>& fn);
    ~JobPool() { stop(); }
    // How the work was shared: indices run by the calling thread and by the workers.
    std::atomic<long long> statCaller{0}, statWorkers{0};

private:
    struct Job {
        const std::function<void(int, int)>* fn;
        int count, chunk;
        std::atomic<int> next{0};
        std::atomic<int> remaining{0};
        std::atomic<int> refs{0};
    };
    void workerLoop();
    static long long runChunks(Job& job);

    std::vector<std::thread> threads_;
    std::vector<int> tids_;   // guarded by mutex_
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic<uint32_t> generation_{0};
    std::atomic<bool> quit_{false};
    Job* job_ = nullptr;  // guarded by mutex_
};

// Pin the calling thread to one CPU core (no-op where unsupported). Returns false on failure.
bool pinThisThread(int core);
// The calling thread's OS id (Linux / Android tid), or 0.
int currentThreadId();

// A dedicated thread that runs one task at a time: kick() starts it, wait() blocks until done.
class AsyncTask {
public:
    void start(std::function<void()> fn);
    void kick();
    void wait();
    void stop();
    int threadId() const { return tid_.load(); }
    ~AsyncTask() { stop(); }

private:
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::function<void()> fn_;
    bool pending_ = false, busy_ = false, quit_ = false;
    std::atomic<int> tid_{0};
};
