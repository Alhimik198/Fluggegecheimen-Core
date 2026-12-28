#pragma once

#include "Geometry/FracturePlanner.h"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace Fluggegecheimen
{
    // Cuts objects into pieces on one thread of its own: a big tree takes a tenth of a second, far too long for a frame.
    // One object after another, so an explosion does not start a thread for each.
    class PlanWorker
    {
    public:
        using Task = std::function<void()>;

        void Push(Task task)
        {
            {
                std::scoped_lock lock(mutex_);
                tasks_.push_back(std::move(task));
                if (!started_) {
                    started_ = true;
                    std::thread([this] { Run(); }).detach();
                }
            }
            wake_.notify_one();
        }

        // Never destroyed: the thread may still wait on it while the game closes
        static PlanWorker& GetSingleton()
        {
            static auto* worker = new PlanWorker();
            return *worker;
        }

    private:
        void Run()
        {
            for (;;) {
                Task task;
                {
                    std::unique_lock lock(mutex_);
                    wake_.wait(lock, [this] { return !tasks_.empty(); });
                    task = std::move(tasks_.front());
                    tasks_.pop_front();
                }
                task();
            }
        }

        std::mutex              mutex_;
        std::condition_variable wake_;
        std::deque<Task>        tasks_;
        bool                    started_{ false };
    };
}
