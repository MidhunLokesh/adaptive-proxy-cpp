// thread_pool.cpp
//
// Author: Midhun Lokesh
#include "thread_pool.h"

ThreadPool::ThreadPool(int thread_count, size_t max_background_jobs)
    : max_background_jobs_(max_background_jobs) {
    for (int i = 0; i < thread_count; i++)
        workers_.emplace_back([this] { worker_loop(); });
}

ThreadPool::~ThreadPool() { stop(); }

void ThreadPool::submit(Job job) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        main_jobs_.push_back(std::move(job));
    }
    has_work_.notify_one();
}

bool ThreadPool::try_submit_background(Job job) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || background_jobs_.size() >= max_background_jobs_) return false;
        background_jobs_.push_back(std::move(job));
    }
    has_work_.notify_one();
    return true;
}

void ThreadPool::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        stopping_ = true;
        background_jobs_.clear();
    }
    has_work_.notify_all();
    for (std::thread& t : workers_) t.join();
}

void ThreadPool::worker_loop() {
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            has_work_.wait(lock, [this] {
                return stopping_ || !main_jobs_.empty() || !background_jobs_.empty();
            });

            if (!main_jobs_.empty()) {  // clients come first
                job = std::move(main_jobs_.front());
                main_jobs_.pop_front();
            } else if (!background_jobs_.empty()) {
                job = std::move(background_jobs_.front());
                background_jobs_.pop_front();
            } else {
                return;  // stopping and nothing left to do
            }
        }
        job();  // run outside the lock so other workers can take jobs
    }
}
