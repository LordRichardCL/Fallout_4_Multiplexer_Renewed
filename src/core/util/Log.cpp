#include "util/Log.hpp"
#include "util/Text.hpp"
#include "util/Version.hpp"

#include <algorithm>
#include <fstream>
#include <mutex>

#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

namespace fo4mx::log {

namespace {

// The log file, with older ones kept beside it ("name.1.log", "name.2.log", ...). spdlog's own rotating sink
// takes the path as text in the system code page: converting a user folder with other letters throws there, and
// a program must never fail to start because of its log.
class RotatingFileSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    RotatingFileSink(std::filesystem::path file, uint64_t maxBytes, int kept)
        : file_(std::move(file)), maxBytes_(maxBytes), kept_(kept)
    {
        std::error_code ec;
        const auto size = std::filesystem::file_size(file_, ec);
        size_ = ec ? 0 : size;
        out_.open(file_, std::ios::binary | std::ios::app);
    }
    bool isOpen() const { return out_.is_open(); }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override
    {
        spdlog::memory_buf_t text;
        formatter_->format(msg, text);
        if (size_ > 0 && size_ + text.size() > maxBytes_)
            rotate();
        out_.write(text.data(), static_cast<std::streamsize>(text.size()));
        size_ += text.size();
    }
    void flush_() override
    {
        out_.flush();
        if (!out_) // a full disk now: later lines are tried again
            out_.clear();
    }

private:
    std::filesystem::path numbered(int n) const
    {
        auto p = file_;
        p.replace_filename(file_.stem());
        p += "." + std::to_string(n);
        p += file_.extension();
        return p;
    }
    void rotate()
    {
        std::error_code ec;
        out_.close();
        std::filesystem::remove(numbered(kept_), ec);
        for (int n = kept_ - 1; n >= 0; --n)
            std::filesystem::rename(n == 0 ? file_ : numbered(n), numbered(n + 1), ec);
        out_.clear();
        out_.open(file_, std::ios::binary | std::ios::app); // at the end, also after Reset empties the open file
        size_ = 0;
    }

    std::filesystem::path file_;
    uint64_t maxBytes_, size_ = 0;
    int kept_;
    std::ofstream out_;
};

} // namespace

std::shared_ptr<spdlog::sinks::sink> fileSink(const std::filesystem::path& logFile, uint64_t maxBytes, int kept)
{
    std::error_code ec;
    std::filesystem::create_directories(logFile.parent_path(), ec);
    auto sink = std::make_shared<RotatingFileSink>(logFile, maxBytes, kept);
    return sink->isOpen() ? sink : nullptr;
}

void init(const std::filesystem::path& logFile, bool verbose)
{
    std::vector<spdlog::sink_ptr> sinks;
    auto console = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
    console->set_level(verbose ? spdlog::level::debug : spdlog::level::info);
    sinks.push_back(console);

    const bool wanted = !logFile.empty();
    if (wanted) {
        if (auto file = fileSink(logFile, 10 * 1024 * 1024, 3)) {
            file->set_level(spdlog::level::debug);
            sinks.push_back(file);
        }
    }

    auto logger = std::make_shared<spdlog::logger>("fo4mx", sinks.begin(), sinks.end());
    logger->set_level(spdlog::level::debug);
    logger->set_pattern("[%H:%M:%S.%e] [%^%l%$] %v");
    logger->flush_on(spdlog::level::warn);
    spdlog::set_default_logger(logger);
    if (wanted && sinks.size() < 2)
        spdlog::warn("The log file could not be opened; continuing without it: {}", pathToUtf8(logFile));
    // In the log file only (debug): which build of the app wrote it.
    spdlog::debug("Fallout 4 Multiplexer Renewed {}", versionString());
}

void addSink(std::shared_ptr<spdlog::sinks::sink> sink)
{
    spdlog::default_logger()->sinks().push_back(std::move(sink));
}

void removeSink(const std::shared_ptr<spdlog::sinks::sink>& sink)
{
    auto& sinks = spdlog::default_logger()->sinks();
    sinks.erase(std::remove(sinks.begin(), sinks.end(), sink), sinks.end());
}

} // namespace fo4mx::log
