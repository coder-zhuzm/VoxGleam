// SPDX-License-Identifier: MIT
#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace voxgleam::desktop::timeline_project_executor {
class Serial final {
public:
    using Job=std::function<void()>;
    using Queue=std::function<bool(Job)>;
    Serial():shared_(std::make_shared<Shared>()),
             worker_([shared=shared_](std::stop_token stop){consume(shared,stop);}) {}
    Serial(const Serial&)=delete;
    Serial& operator=(const Serial&)=delete;
    ~Serial(){stop();}
    [[nodiscard]] Queue queue() const {
        return [weak=std::weak_ptr<Shared>(shared_)](Job j) noexcept {
            try {
                auto s=weak.lock();
                if(!s || !j)return false;
                {
                    std::scoped_lock lock(s->lock);
                    if(!s->accepting || s->jobs.size()>=8)return false;
                    s->jobs.push_back(std::move(j));
                }
                s->wake.notify_one();
                return true;
            } catch(...) {return false;}
        };
    }
    // Cancels queued jobs and prevents further work. The active job belongs
    // to the app and may finish its exact authorized commit. Revoke page
    // and bootstrap intents first; destroy this app-owned executor only
    // after page teardown, on a non-worker thread.
    void stop() noexcept {
        std::deque<Job> retired;
        {
            std::scoped_lock lock(shared_->lock);
            shared_->accepting=false;
            shared_->jobs.swap(retired);
        }
        worker_.request_stop();shared_->wake.notify_all();
    }
private:
    struct Shared {
        std::mutex lock;
        std::condition_variable wake;
        std::deque<Job> jobs;
        bool accepting{true};
    };
    static void consume(const std::shared_ptr<Shared>& s,std::stop_token stop) noexcept {
        for(;;) {
            Job next;
            {
                std::unique_lock lock(s->lock);
                s->wake.wait(lock,[&]{return stop.stop_requested() || !s->accepting || !s->jobs.empty();});
                if(stop.stop_requested() || !s->accepting)return;
                next=std::move(s->jobs.front());s->jobs.pop_front();
            }
            try {next();}catch(...) {} // don't strand other Workbench actions
        }
    }
    std::shared_ptr<Shared> shared_;
    std::jthread worker_;
};
}
