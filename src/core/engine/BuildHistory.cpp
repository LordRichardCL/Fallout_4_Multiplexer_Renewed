#include "engine/BuildHistory.hpp"

#include "util/FileTransaction.hpp"
#include "util/Json.hpp"
#include "util/Text.hpp"

#include <fstream>
#include <sstream>

#include <spdlog/spdlog.h>

namespace fo4mx::build_history {

namespace {

json::Value toJson(const BuildHistoryEntry& e)
{
    json::Value v{json::Object{}};
    v.set("time", static_cast<int64_t>(e.time));
    v.set("kind", e.kind);
    v.set("outcome", e.outcome);
    if (!e.exportName.empty())
        v.set("export", e.exportName);
    v.set("app", e.appVersion);
    v.set("sources", e.pluginSources);
    v.set("pluginsRead", static_cast<uint64_t>(e.pluginsRead));
    v.set("pluginsCompiled", static_cast<uint64_t>(e.pluginsCompiled));
    v.set("outputs", static_cast<uint64_t>(e.outputs));
    v.set("records", static_cast<uint64_t>(e.records));
    v.set("blockingErrors", static_cast<uint64_t>(e.blockingErrors));
    v.set("seconds", e.seconds);
    if (e.compared) {
        json::Value c{json::Object{}};
        c.set("kept", static_cast<uint64_t>(e.kept));
        c.set("added", static_cast<uint64_t>(e.added));
        c.set("moved", static_cast<uint64_t>(e.moved));
        c.set("renumbered", static_cast<uint64_t>(e.renumbered));
        c.set("removed", static_cast<uint64_t>(e.removed));
        c.set("newlyCompiled", static_cast<uint64_t>(e.newlyCompiled));
        c.set("returned", static_cast<uint64_t>(e.returned));
        v.set("comparison", std::move(c));
    }
    return v;
}

BuildHistoryEntry fromJson(const json::Value& v)
{
    auto n = [](const json::Value& x, const char* k) { return static_cast<size_t>(x[k].asNumber()); };
    BuildHistoryEntry e;
    e.time = static_cast<std::time_t>(v["time"].asNumber());
    e.kind = v["kind"].asString();
    e.outcome = v["outcome"].asString();
    e.exportName = v["export"].asString();
    e.appVersion = v["app"].asString();
    e.pluginSources = v["sources"].asString();
    e.pluginsRead = n(v, "pluginsRead");
    e.pluginsCompiled = n(v, "pluginsCompiled");
    e.outputs = n(v, "outputs");
    e.records = n(v, "records");
    e.blockingErrors = n(v, "blockingErrors");
    e.seconds = v["seconds"].asNumber();
    const auto& c = v["comparison"];
    if (c.isObject()) {
        e.compared = true;
        e.kept = n(c, "kept");
        e.added = n(c, "added");
        e.moved = n(c, "moved");
        e.renumbered = n(c, "renumbered");
        e.removed = n(c, "removed");
        e.newlyCompiled = n(c, "newlyCompiled");
        e.returned = n(c, "returned");
    }
    return e;
}

void writeAll(const std::filesystem::path& file, const std::vector<BuildHistoryEntry>& entries)
{
    std::string text;
    const size_t from = entries.size() > kKept ? entries.size() - kKept : 0;
    for (size_t i = from; i < entries.size(); ++i)
        text += toJson(entries[i]).dump(0) + "\n";
    std::error_code ec;
    if (file.has_parent_path())
        std::filesystem::create_directories(file.parent_path(), ec);
    atomicWriteText(file, text);
}

std::string count(size_t n)
{
    return formatCount(static_cast<uint64_t>(n));
}

} // namespace

std::vector<BuildHistoryEntry> read(const std::filesystem::path& file)
{
    std::vector<BuildHistoryEntry> out;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        try {
            out.push_back(fromJson(json::Value::parse(line)));
        } catch (const std::exception&) {
            // A line cut short (the app closed while writing): the others still count.
        }
    }
    return out;
}

void append(const std::filesystem::path& file, const BuildHistoryEntry& entry)
{
    try {
        auto all = read(file);
        all.push_back(entry);
        writeAll(file, all);
    } catch (const std::exception& e) {
        spdlog::warn("Could not add to the build history ({}): {}", pathToUtf8(file), e.what());
    }
}

void markExported(const std::filesystem::path& file, const std::string& exportName)
{
    try {
        auto all = read(file);
        if (all.empty())
            return;
        all.back().outcome = "exported";
        all.back().exportName = exportName;
        writeAll(file, all);
    } catch (const std::exception& e) {
        spdlog::warn("Could not update the build history ({}): {}", pathToUtf8(file), e.what());
    }
}

std::string formatTime(std::time_t t)
{
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[64];
    std::strftime(buf, sizeof(buf), "%d %b %Y %H:%M", &tm);
    return buf;
}

std::string format(const std::vector<BuildHistoryEntry>& entries, size_t limit)
{
    if (entries.empty())
        return "No builds recorded yet.\n";
    std::ostringstream o;
    size_t shown = 0;
    for (auto it = entries.rbegin(); it != entries.rend() && shown < limit; ++it, ++shown) {
        const auto& e = *it;
        o << formatTime(e.time) << "  " << e.kind << ", "
          << (e.outcome == "stopped" ? "stopped on " + count(e.blockingErrors) + " blocking error" +
                                           (e.blockingErrors == 1 ? "" : "s")
                                     : e.outcome)
          << (e.exportName.empty() ? "" : " (" + e.exportName + ")") << "\n    " << count(e.pluginsRead)
          << " plugins read, " << count(e.pluginsCompiled) << " compiled into " << count(e.outputs) << " outputs, "
          << count(e.records) << " records";
        if (!e.pluginSources.empty())
            o << "; " << e.pluginSources;
        if (!e.appVersion.empty())
            o << "; app " << e.appVersion;
        o << "\n";
        if (e.compared)
            o << "    Against the build before: " << count(e.kept) << " kept, " << count(e.added) << " new, "
              << count(e.moved) << " moved, " << count(e.renumbered) << " renumbered, " << count(e.removed)
              << " removed; " << count(e.newlyCompiled) << " plugins compiled for the first time, " << count(e.returned)
              << " back in the load order\n";
    }
    if (entries.size() > shown)
        o << "(" << entries.size() - shown << " older builds not shown)\n";
    return o.str();
}

} // namespace fo4mx::build_history
