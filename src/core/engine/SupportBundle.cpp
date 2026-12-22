#include "engine/SupportBundle.hpp"

#include "util/Platform.hpp"
#include "util/Text.hpp"
#include "util/Version.hpp"
#include "util/Zip.hpp"

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <ctime>
#include <fstream>
#include <set>

namespace fo4mx {

namespace fs = std::filesystem;

namespace {

// The build's own records (the FormID map above all) are kept whole: a part of a map translates nothing.
constexpr uint64_t kMaxRecordBytes = 1ull << 30;

bool isText(const fs::path& p)
{
    static const std::set<std::string> ext = {".txt", ".json", ".jsonl", ".tsv", ".html", ".htm", ".log",
                                              ".ini", ".csv", ".md"};
    return ext.count(toLower(pathToUtf8(p.extension()))) != 0;
}

std::string readTail(const fs::path& p, uint64_t max)
{
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return {};
    in.seekg(0, std::ios::end);
    const auto size = static_cast<uint64_t>(in.tellg());
    const uint64_t start = size > max ? size - max : 0;
    in.seekg(static_cast<std::streamoff>(start));
    std::string out(static_cast<size_t>(size - start), '\0');
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    if (start)
        out = "[... the first " + std::to_string(start) + " bytes are left out ...]\n" + out;
    return out;
}

// The start of a report: its summary comes first, and the end of a clipped JSON or HTML file says little.
std::string readHead(const fs::path& p, uint64_t max)
{
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return {};
    in.seekg(0, std::ios::end);
    const auto size = static_cast<uint64_t>(in.tellg());
    in.seekg(0);
    std::string out(static_cast<size_t>(std::min(size, max)), '\0');
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    if (size > max)
        out += "\n[... the last " + std::to_string(size - max) + " bytes are left out ...]\n";
    return out;
}

std::time_t modifiedTime(const fs::path& p)
{
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec)
        return 0;
    return std::chrono::system_clock::to_time_t(
        std::chrono::time_point_cast<std::chrono::system_clock::duration>(t - fs::file_time_type::clock::now() +
                                                                           std::chrono::system_clock::now()));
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

} // namespace

std::string redactText(std::string text, const std::vector<std::string>& secrets)
{
    std::vector<std::string> all;
    for (const auto& s : secrets) {
        if (s.size() < 3)
            continue; // too short to replace safely
        all.push_back(s);
        std::string fwd = s;
        std::replace(fwd.begin(), fwd.end(), '\\', '/');
        all.push_back(fwd);
        std::string back = s;
        std::replace(back.begin(), back.end(), '/', '\\');
        all.push_back(back);
    }
    // Longest first, so a home folder goes before the user name inside it.
    std::sort(all.begin(), all.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    for (const auto& s : all) {
        // Case-insensitive (Windows paths come in any case).
        const std::string lowerS = toLower(s);
        std::string lower = toLower(text);
        size_t at = 0;
        const bool component = s.size() > 2 && (s.front() == '\\' || s.front() == '/') && s.back() == s.front();
        const std::string with = component ? std::string(1, s.front()) + "<user>" + std::string(1, s.back()) : "<user>";
        while ((at = lower.find(lowerS, at)) != std::string::npos) {
            text.replace(at, s.size(), with);
            lower.replace(at, s.size(), with);
            at += with.size();
        }
    }
    return text;
}

std::vector<std::string> personalDetails()
{
    // As UTF-8 (this app's files) and as std::getenv gives it (on Windows the ANSI code page, which other tools' logs
    // use): the two differ when a name has an accent.
    auto values = [](const char* var) {
        std::vector<std::string> v = {platform::environmentText(var)};
        if (const char* raw = std::getenv(var); raw && v.front() != raw)
            v.push_back(raw);
        std::erase(v, std::string());
        return v;
    };
    std::vector<std::string> out;
    for (const char* var : {"USERPROFILE", "HOME"})
        for (auto& v : values(var))
            out.push_back(std::move(v));
    // The user name only as a folder in a path (it could also be part of a mod's name).
    for (const char* var : {"USERNAME", "USER"})
        for (const auto& v : values(var))
            if (v != "root")
                out.push_back("\\" + v + "\\");
    return out;
}

SupportBundleResult writeSupportBundle(const SupportBundleInputs& in, const fs::path& zip)
{
    SupportBundleResult r;
    r.zip = zip;
    std::vector<std::string> secrets = personalDetails();
    secrets.insert(secrets.end(), in.redact.begin(), in.redact.end());

    std::error_code ec;
    const fs::path stage = zip.parent_path() / utf8ToPath(pathToUtf8(zip.stem()) + ".staging");
    fs::remove_all(stage, ec);
    fs::create_directories(stage, ec);
    // The staging folder goes whatever happens (it sits beside the zip, on the Desktop by default).
    struct Cleanup {
        fs::path dir;
        ~Cleanup()
        {
            std::error_code e;
            fs::remove_all(dir, e);
        }
    } cleanup{stage};

    struct Report {
        std::string path;
        std::time_t written = 0;
    };
    std::vector<Report> reports;
    // Reports keep their start; logs their end.
    auto add = [&](const fs::path& from, const std::string& to, bool whole = false) {
        const bool report = to.rfind("reports/", 0) == 0;
        std::error_code e;
        if (from.empty() || !fs::is_regular_file(from, e)) {
            if (!from.empty())
                r.missing.push_back(to);
            return;
        }
        if (std::find(r.included.begin(), r.included.end(), to) != r.included.end())
            return; // the same report found in two places
        const fs::path dest = stage / utf8ToPath(to);
        fs::create_directories(dest.parent_path(), e);
        if (isText(from)) {
            std::ofstream out(dest, std::ios::binary);
            const uint64_t limit = whole ? kMaxRecordBytes : in.maxLogBytes;
            if (fs::file_size(from, e) > limit)
                r.clipped.push_back(to);
            std::string text = redactText(report ? readHead(from, limit) : readTail(from, limit), secrets);
            if (report && in.latestCompile && iendsWith(to, ".txt") &&
                modifiedTime(from) + 60 < in.latestCompile)
                text = "[Support bundle note: this report was written on " + formatTime(modifiedTime(from)) +
                       ", before the latest compilation (" + formatTime(in.latestCompile) +
                       "). It describes an earlier build.]\n\n" + text;
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        } else {
            fs::copy_file(from, dest, fs::copy_options::overwrite_existing, e);
        }
        r.included.push_back(to);
        if (report) {
            reports.push_back({to, modifiedTime(from)});
            if (in.latestCompile && reports.back().written && reports.back().written + 60 < in.latestCompile)
                r.stale.push_back(to);
        }
    };
    auto addText = [&](const std::string& text, const std::string& to) {
        const fs::path dest = stage / utf8ToPath(to);
        std::error_code e;
        fs::create_directories(dest.parent_path(), e);
        std::ofstream out(dest, std::ios::binary);
        const std::string clean = redactText(text, secrets);
        out.write(clean.data(), static_cast<std::streamsize>(clean.size()));
        r.included.push_back(to);
    };

    // The export: its notes and the build's own records (never plugins, archives or other mod files).
    if (!in.packageRoot.empty()) {
        for (const char* name : {"Multiplexer_Instructions.txt", "Multiplexer_Run.txt", "Multiplexer_Build.json",
                                 "Multiplexer_DisablePlugins.txt", "Multiplexer_plugins.txt", "Multiplexer_Archives.ini"})
            if (auto p = findPathCaseInsensitive(in.packageRoot, name); !p.empty())
                add(p, std::string("export/") + name, true);
        for (const auto& dir : {in.packageRoot / "Data", in.packageRoot})
            for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
                const std::string name = pathToUtf8(it->path().filename());
                if (it->is_regular_file(ec) && istartsWith(name, "Multiplexer_") &&
                    (iendsWith(name, ".tsv") || iendsWith(name, ".txt") || iendsWith(name, ".json")) &&
                    std::find(r.included.begin(), r.included.end(), "export/" + name) == r.included.end())
                    add(it->path(), "export/" + name, true);
            }
        const auto reports = in.packageRoot / "Multiplexer Reports";
        for (auto it = fs::directory_iterator(reports, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec))
                add(it->path(), "reports/" + pathToUtf8(it->path().filename()));
    }
    if (!in.reportDirectory.empty() && in.reportDirectory != in.packageRoot / "Multiplexer Reports")
        for (auto it = fs::directory_iterator(in.reportDirectory, ec); !ec && it != fs::directory_iterator();
             it.increment(ec))
            if (it->is_regular_file(ec))
                add(it->path(), "reports/" + pathToUtf8(it->path().filename()));
    if (!in.stoppedReportDirectory.empty())
        for (auto it = fs::directory_iterator(in.stoppedReportDirectory, ec); !ec && it != fs::directory_iterator();
             it.increment(ec))
            if (it->is_regular_file(ec))
                add(it->path(), "reports/stopped build/" + pathToUtf8(it->path().filename()));
    for (const auto& l : in.logs)
        add(l, "logs/" + pathToUtf8(l.filename()));
    for (const auto& f : in.loadOrder)
        add(f, "load order/" + pathToUtf8(f.filename()));
    if (!in.crashLog.empty()) {
        add(in.crashLog, "crash/" + pathToUtf8(in.crashLog.filename()));
        if (!in.crashReading.empty())
            addText(in.crashReading, "crash/" + pathToUtf8(in.crashLog.filename()) + ".reading.txt");
    }
    if (!in.recorderSession.empty())
        add(in.recorderSession, "recorder/" + pathToUtf8(in.recorderSession.filename()));
    for (const auto& [from, to] : in.extraFiles)
        add(from, to);
    for (const auto& [to, text] : in.readings)
        if (!text.empty())
            addText(text, to);
    {
        std::string s = "# Fallout 4 Multiplexer Renewed settings\n";
        for (const auto& [k, v] : in.settings)
            s += k + " = " + v + "\n";
        addText(s, "settings.txt");
    }
    {
        std::string readme = "Fallout 4 Multiplexer Renewed support bundle\nMade by version " + versionString() +
                             "\n\nContents:\n";
        for (const auto& f : r.included)
            readme += "  " + f + "\n";
        std::string ends, starts;
        for (const auto& f : r.clipped)
            (f.rfind("reports/", 0) == 0 ? starts : ends) += "  " + f + "\n";
        if (!ends.empty())
            readme += "\nOnly the end of each of these is included (they are long):\n" + ends;
        if (!starts.empty())
            readme += "\nOnly the start of each of these is included (they are long; the summary comes first):\n" +
                      starts;
        if (!reports.empty()) {
            readme += "\nReports:\n";
            for (const auto& rep : reports)
                readme += "  " + rep.path + ": written " + (rep.written ? formatTime(rep.written) : "(date unknown)") +
                          "\n";
            if (in.latestCompile)
                readme += "Latest compilation in the app: " + formatTime(in.latestCompile) +
                          (in.latestCompileBlocked ? ", stopped on blocking errors (not exported)" : "") + ".\n";
            if (std::any_of(reports.begin(), reports.end(),
                            [](const Report& rep) { return rep.path.rfind("reports/stopped build/", 0) == 0; }))
                readme += "reports/stopped build/ holds the reports of the latest compilation, which stopped on "
                          "blocking errors and was not exported.\n";
            if (!r.stale.empty())
                readme += "These reports are OLDER than the latest compilation and describe an earlier build; for "
                          "the latest one, see reports/stopped build/ (when there), validation highlights.tsv, build "
                          "comparison.txt and logs/:\n" +
                          [&] {
                              std::string list;
                              for (const auto& f : r.stale)
                                  list += "  " + f + "\n";
                              return list;
                          }();
        }
        if (!r.missing.empty()) {
            readme += "\nNot found:\n";
            for (const auto& f : r.missing)
                readme += "  " + f + "\n";
        }
        readme += "\nPersonal details (home folder, user name) are replaced with <user> in every text file. No "
                  "plugins, archives or other mod files are included.\n";
        addText(readme, "README.txt");
    }
    writeZip(zip, stage, "");
    return r;
}

} // namespace fo4mx
