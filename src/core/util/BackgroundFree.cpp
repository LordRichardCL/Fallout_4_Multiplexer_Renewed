#include "util/BackgroundFree.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace fo4mx {

namespace {

class Reaper {
public:
    ~Reaper()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        if (worker_.joinable())
            worker_.join();
    }

    void add(std::shared_ptr<void> holder)
    {
        {
            std::lock_guard lock(mutex_);
            if (!worker_.joinable()) {
                try {
                    worker_ = std::thread([this] { run(); });
                } catch (...) {
                    return; // no thread: freed here, when holder goes out of scope
                }
            }
            queue_.push_back(std::move(holder));
            ++pending_;
        }
        wake_.notify_all();
    }

    void wait()
    {
        std::unique_lock lock(mutex_);
        idle_.wait(lock, [this] { return pending_ == 0; });
    }

private:
    void run()
    {
        std::unique_lock lock(mutex_);
        while (true) {
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty())
                return; // stopping, nothing left
            auto next = std::move(queue_.front());
            queue_.pop_front();
            lock.unlock();
            next.reset(); // the freeing, outside the lock
            lock.lock();
            --pending_;
            idle_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<std::shared_ptr<void>> queue_;
    size_t pending_ = 0;
    bool stopping_ = false;
    std::thread worker_;
};

Reaper& reaper()
{
    static Reaper r;
    return r;
}

} // namespace

void freeInBackground(std::shared_ptr<void> holder)
{
    if (holder)
        reaper().add(std::move(holder));
}

void waitForBackgroundFree()
{
    reaper().wait();
}

} // namespace fo4mx
