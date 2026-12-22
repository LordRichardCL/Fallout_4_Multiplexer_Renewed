#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <memory>

#include "util/Platform.hpp"

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

namespace fo4mx::log {

// Configure the default logger: console plus an optional rotating log file.
void init(const std::filesystem::path& logFile = {}, bool verbose = false);

// The log file's sink: older files kept as "name.1.log" to "name.<kept>.log" once it passes maxBytes. Null when
// the file cannot be opened. Any folder name works, also with letters outside the system language.
std::shared_ptr<spdlog::sinks::sink> fileSink(const std::filesystem::path& logFile, uint64_t maxBytes, int kept);

// Attach an extra sink (the GUI uses this to stream log lines into the UI).
void addSink(std::shared_ptr<spdlog::sinks::sink> sink);
void removeSink(const std::shared_ptr<spdlog::sinks::sink>& sink);

// Logs how long a step took when it ends: at info level from a second up (so a slow step shows in the
// log users send), at debug level below that.
class StepTimer {
public:
    explicit StepTimer(std::string what)
        : what_(std::move(what)), start_(std::chrono::steady_clock::now()), peakAtStart_(platform::processMemory().peak)
    {
    }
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
        spdlog::log(s >= 1.0 ? spdlog::level::info : spdlog::level::debug, "Took {:.1f} s: {} ({})", s, what_,
                    memoryNote(peakAtStart_));
        what_.clear();
    }

    // "memory 6.1 GB, peak 8.4 GB, 2.3 GB higher in this step": the process's
    // memory now and its highest so far, and how much this step raised that
    // highest point (left out when it didn't).
    static std::string memoryNote(uint64_t peakBefore)
    {
        const auto m = platform::processMemory();
        if (m.peak == 0)
            return "memory not available";
        std::string note = "memory " + size(m.current) + ", peak " + size(m.peak);
        if (peakBefore > 0 && m.peak > peakBefore && m.peak - peakBefore >= (uint64_t(64) << 20))
            note += ", " + size(m.peak - peakBefore) + " higher in this step";
        return note;
    }

    // "850 MB" below a gigabyte, "6.1 GB" from there.
    static std::string size(uint64_t bytes)
    {
        const double mb = double(bytes) / (1024.0 * 1024.0);
        return mb < 1024.0 ? fmt::format("{:.0f} MB", mb) : fmt::format("{:.1f} GB", mb / 1024.0);
    }

private:
    std::string what_;
    std::chrono::steady_clock::time_point start_;
    uint64_t peakAtStart_ = 0;
};

} // namespace fo4mx::log
