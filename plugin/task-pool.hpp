#pragma once

#include "tiklite-ffi.h"

#include <QApplication>
#include <QMetaObject>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace tiklite {

/// Lightweight bounded 2-worker background executor so UI interactions (category search,
/// status refresh, broadcast control) never spawn raw OS threads on every event and shut down
/// deterministically when OBS exits.
class TaskPool {
public:
    static TaskPool &shared()
    {
        static TaskPool pool;
        return pool;
    }

    bool shuttingDown() const
    {
        return core_->stopping.load(std::memory_order_acquire);
    }

    void start()
    {
        std::lock_guard<std::mutex> lock(core_->mu);
        core_->stopping.store(false, std::memory_order_release);
        tiklite_set_shutdown(false);
        if (!workers_.empty())
            return;

        constexpr int kWorkerCount = 2;
        workers_.reserve(kWorkerCount);
        for (int i = 0; i < kWorkerCount; ++i) {
            auto core = core_;
            workers_.emplace_back([core]() { workerLoop(core); });
        }
    }

    void beginShutdown()
    {
        {
            std::lock_guard<std::mutex> lock(core_->mu);
            core_->stopping.store(true, std::memory_order_release);
            core_->queue.clear();
        }
        tiklite_set_shutdown(true);
        tiklite_cancel_browser_auth();
        core_->cv.notify_all();
    }

    void shutdownAndDrain(int maxWaitMs = 2000)
    {
        beginShutdown();
        {
            std::unique_lock<std::mutex> lock(core_->mu);
            core_->doneCv.wait_for(lock, std::chrono::milliseconds(maxWaitMs),
                                   [this]() { return core_->running == 0; });
        }

        const bool idle = [this]() {
            std::lock_guard<std::mutex> lock(core_->mu);
            return core_->running == 0;
        }();

        for (auto &t : workers_) {
            if (!t.joinable())
                continue;
            if (idle) {
                t.join();
            } else {
                // If an OS socket call outlasts shutdown wait, detach safely; worker holds shared_ptr<Core>.
                t.detach();
            }
        }
        workers_.clear();
    }

    bool submit(std::function<void()> task)
    {
        std::lock_guard<std::mutex> lock(core_->mu);
        if (core_->stopping.load(std::memory_order_acquire))
            return false;
        if (workers_.empty()) {
            // Lazy worker startup if called before start()
            auto core = core_;
            workers_.emplace_back([core]() { workerLoop(core); });
            workers_.emplace_back([core]() { workerLoop(core); });
        }
        core_->queue.push_back(std::move(task));
        core_->cv.notify_one();
        return true;
    }

    template <typename Fn> void dispatchUi(Fn &&fn)
    {
        auto core = core_;
        if (core->stopping.load(std::memory_order_acquire) || !qApp)
            return;
        QMetaObject::invokeMethod(
            qApp,
            [core, cb = std::forward<Fn>(fn)]() mutable {
                if (core->stopping.load(std::memory_order_acquire))
                    return;
                cb();
            },
            Qt::QueuedConnection);
    }

private:
    struct Core {
        std::atomic<bool> stopping{false};
        std::mutex mu;
        std::condition_variable cv;
        std::condition_variable doneCv;
        std::deque<std::function<void()>> queue;
        int running = 0;
    };

    static void workerLoop(const std::shared_ptr<Core> &core)
    {
        while (true) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(core->mu);
                core->cv.wait(lock, [&core]() {
                    return core->stopping.load(std::memory_order_acquire) || !core->queue.empty();
                });
                if (core->stopping.load(std::memory_order_acquire))
                    return;
                job = std::move(core->queue.front());
                core->queue.pop_front();
                ++core->running;
            }

            if (job) {
                job();
            }

            {
                std::lock_guard<std::mutex> lock(core->mu);
                if (core->running > 0)
                    --core->running;
                if (core->running == 0)
                    core->doneCv.notify_all();
            }
        }
    }

    TaskPool() : core_(std::make_shared<Core>()) {}

    std::shared_ptr<Core> core_;
    std::vector<std::thread> workers_;
};

} // namespace tiklite
