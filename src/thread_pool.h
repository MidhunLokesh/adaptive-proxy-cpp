// thread_pool.h - A fixed set of worker threads that run queued jobs
//
// There are two queues:
//   - main jobs (client requests): always run first
//   - background jobs (prefetches): run only when no client is waiting.
//     This queue has a size limit and never blocks, so prefetching can
//     never fill the pool and freeze the workers.
//
// Author: Midhun Lokesh
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

class ThreadPool {
public:
    using Job = std::function<void()>;

    ThreadPool(int thread_count, size_t max_background_jobs);
    ~ThreadPool();

    void submit(Job job);
    bool try_submit_background(Job job);  // false if the background queue is full

    // Finishes queued client jobs, drops background jobs, and joins all threads.
    void stop();

private:
    void worker_loop();

    std::vector<std::thread> workers_;
    std::deque<Job> main_jobs_;
    std::deque<Job> background_jobs_;
    size_t max_background_jobs_;

    std::mutex mutex_;
    std::condition_variable has_work_;
    bool stopping_ = false;
};
