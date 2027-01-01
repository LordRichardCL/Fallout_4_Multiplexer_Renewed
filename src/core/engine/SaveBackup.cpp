#include "engine/SaveBackup.hpp"

#include "util/IniFile.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"
#include "vfs/GameInstall.hpp"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

#include <spdlog/spdlog.h>

namespace fo4mx::save_backup {

namespace fs = std::filesystem;

namespace {

fs::path myGames(const ResolvedInstall& in)
{
    return in.config.iniDirectory.empty() ? platform::fallout4DocumentsDir() : in.config.iniDirectory;
}

std::string stamp(std::time_t t)
{
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H%M%S", &tm);
    return buf;
}

// The "YYYY-MM-DD HHMMSS" in a backup folder's name (after "Before Apply " or "Before Switch Back "), with what
// follows it (" (2)"), so backups of either kind sort by date.
std::string dateKey(const std::string& name)
{
    for (size_t i = 0; i + 17 <= name.size(); ++i) {
        const auto d = [&](size_t k) { return name[i + k] >= '0' && name[i + k] <= '9'; };
        if (d(0) && d(1) && d(2) && d(3) && name[i + 4] == '-' && d(5) && d(6) && name[i + 7] == '-' && d(8) && d(9) &&
            name[i + 10] == ' ' && d(11) && d(12) && d(13) && d(14) && d(15) && d(16))
            return name.substr(i);
    }
    return name;
}

// Backup folders, oldest first.
std::vector<fs::path> backups(const fs::path& root)
{
    std::vector<std::pair<std::string, fs::path>> found;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(root, ec)) {
        const auto name = pathToUtf8(e.path().filename());
        if (e.is_directory(ec) && name.rfind(kPrefix, 0) == 0 && !iendsWith(name, ".tmp"))
            found.emplace_back(dateKey(name), e.path());
    }
    std::sort(found.begin(), found.end());
    std::vector<fs::path> out;
    for (auto& [key, path] : found)
        out.push_back(std::move(path));
    return out;
}

bool sameFile(const fs::path& a, const fs::path& b)
{
    std::error_code ec1, ec2, ec3, ec4;
    return fs::is_regular_file(b, ec1) && fs::file_size(a, ec2) == fs::file_size(b, ec3) && !ec2 && !ec3 &&
           fs::last_write_time(a, ec4) == fs::last_write_time(b, ec1) && !ec4 && !ec1;
}

std::string megabytes(uintmax_t bytes)
{
    char b[32];
    std::snprintf(b, sizeof(b), "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    return b;
}

} // namespace

fs::path savesFolder(const ResolvedInstall& in)
{
    if (in.config.kind == InstallKind::ModOrganizer2 && !in.profilePath.empty()) {
        IniFile profile;
        if (profile.load(in.profilePath / "settings.ini") &&
            iequals(profile.get("General", "LocalSaves", "false"), "true"))
            return in.profilePath / "saves";
    }
    std::string rel = in.ini.get("General", "SLocalSavePath", "Saves\\");
    std::replace(rel.begin(), rel.end(), '\\', '/');
    while (!rel.empty() && (rel.back() == '/' || rel.back() == ' '))
        rel.pop_back();
    if (rel.empty())
        rel = "Saves";
    const fs::path p = utf8ToPath(rel);
    return p.is_absolute() ? p : myGames(in) / p;
}

fs::path backupRoot(const ResolvedInstall& in)
{
    return myGames(in) / kRootName;
}

std::string Plan::summary() const
{
    if (!alreadyIn.empty())
        return "Your newest saves are already backed up, unchanged, in " + pathToUtf8(alreadyIn) + ".";
    if (!saves)
        return "No saves found in " + pathToUtf8(savesFolder) + ", so none are backed up.";
    return "Before switching, your " + std::to_string(saves) + " newest save(s) (" + megabytes(bytes) +
           ", with their F4SE co-saves) are copied to " + pathToUtf8(root) + ".";
}

Plan plan(const fs::path& folder, const fs::path& root, size_t count)
{
    Plan p;
    p.savesFolder = folder;
    p.root = root;
    std::vector<std::pair<fs::file_time_type, fs::path>> saves;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(folder, ec)) {
        if (!e.is_regular_file(ec) || !iendsWith(pathToUtf8(e.path().filename()), ".fos"))
            continue;
        saves.emplace_back(e.last_write_time(ec), e.path());
    }
    std::sort(saves.begin(), saves.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (saves.size() > count)
        saves.resize(count);
    for (const auto& [time, save] : saves) {
        p.files.push_back(save);
        p.bytes += fs::file_size(save, ec);
        // What belongs to it: F4SE's co-save, and the list of its medium plugins (MediumMasters.dll).
        auto cosave = save, medium = save;
        cosave.replace_extension(".f4se");
        medium += ".mm";
        for (const auto& beside : {cosave, medium})
            if (fs::is_regular_file(beside, ec)) {
                p.files.push_back(beside);
                p.bytes += fs::file_size(beside, ec);
            }
    }
    p.saves = saves.size();
    if (const auto existing = backups(root); !existing.empty() && !p.files.empty() &&
                                             std::all_of(p.files.begin(), p.files.end(), [&](const fs::path& f) {
                                                 return sameFile(f, existing.back() / f.filename());
                                             }))
        p.alreadyIn = existing.back();
    return p;
}

Result run(const Plan& plan, const fs::path& root, size_t keep, std::time_t now, const std::string& what)
{
    Result r;
    if (plan.files.empty() || !plan.alreadyIn.empty())
        return r;
    std::string name = kPrefix + what + " " + stamp(now);
    fs::path folder = root / utf8ToPath(name);
    for (int n = 2; fs::exists(folder); ++n)
        folder = root / utf8ToPath(name + " (" + std::to_string(n) + ")");
    auto tmp = folder;
    tmp += ".tmp";
    std::error_code ec;
    try {
        fs::remove_all(tmp, ec);
        fs::create_directories(tmp);
        for (const auto& f : plan.files) {
            const auto to = tmp / f.filename();
            fs::copy_file(f, to, fs::copy_options::overwrite_existing);
            fs::last_write_time(to, fs::last_write_time(f)); // the save's own date, also for the unchanged check
            r.bytes += fs::file_size(to);
        }
        fs::rename(tmp, folder);
    } catch (const std::exception& e) {
        fs::remove_all(tmp, ec);
        throw std::runtime_error("Your saves could not be backed up to " + pathToUtf8(root) + ": " + e.what());
    }
    r.folder = folder;
    r.saves = plan.saves;
    auto all = backups(root);
    while (all.size() > keep) {
        fs::remove_all(all.front(), ec);
        if (ec)
            spdlog::warn("Could not remove the old save backup {}: {}", pathToUtf8(all.front()), ec.message());
        else
            r.removed.push_back(all.front());
        all.erase(all.begin());
    }
    spdlog::info("Backed up {} save(s) to {}", r.saves, pathToUtf8(folder));
    return r;
}

} // namespace fo4mx::save_backup
