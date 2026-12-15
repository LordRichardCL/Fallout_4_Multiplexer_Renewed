#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <memory>

#include <spdlog/spdlog.h>

namespace fo4mx::log {

// Configure the default logger: console plus an optional rotating log file.
void init(const std::filesystem::path& logFile = {}, bool verbose = false);

// Attach an extra sink (the GUI uses this to stream log lines into the UI).
void addSink(std::shared_ptr<spdlog::sinks::sink> sink);
void removeSink(const std::shared_ptr<spdlog::sinks::sink>& sink);

// Logs how long a step took when it ends: at info level from a second up (so a slow step shows in the
// log users send), at debug level below that.
class StepTimer {
public:
    explicit StepTimer(std::string what) : what_(std::move(what)), start_(std::chrono::steady_clock::now()) {}
    StepTimer(const StepTimer&) = delete;
    StepTimer& operator=(const StepTimer&) = delete;
    ~StepTimer() { stop(); }
    double seconds() const
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
    }
    void stop()
    {
        if (what_.empty())
            return;
        const double s = seconds();
        spdlog::log(s >= 1.0 ? spdlog::level::info : spdlog::level::debug, "Took {:.1f} s: {}", s, what_);
        what_.clear();
    }

private:
    std::string what_;
    std::chrono::steady_clock::time_point start_;
};

} // namespace fo4mx::log
