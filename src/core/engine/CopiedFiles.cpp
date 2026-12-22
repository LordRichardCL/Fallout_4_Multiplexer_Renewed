#include "engine/CopiedFiles.hpp"

#include "util/Text.hpp"

#include <algorithm>
#include <fstream>
#include <map>

namespace fo4mx {

namespace fs = std::filesystem;

std::vector<CopiedFile> readCopiedFiles(const fs::path& outputDirectory)
{
    // Which column names what in each list (from 0); a list without the archive's column is an older build's.
    struct List {
        const char* file;
        int source;
        int archive;
        bool exact;
    };
    static constexpr List kLists[] = {
        {"Multiplexer_Voices.tsv", 1, 2, true},         {"Multiplexer_FaceGen.tsv", 1, 2, true},
        {"Multiplexer_LODBillboards.tsv", 1, 2, true},  {"Multiplexer_ArchiveWinners.tsv", 0, 2, true},
        {"Multiplexer_Previs.tsv", 0, 8, false},        {"Multiplexer_Precombined.tsv", 3, 7, false},
    };
    std::vector<CopiedFile> out;
    for (const auto& list : kLists) {
        std::ifstream in(outputDirectory / list.file, std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            const auto f = split(line, '\t');
            if (static_cast<int>(f.size()) <= list.archive)
                continue;
            out.push_back({f[0], f[size_t(list.source)], f[size_t(list.archive)], list.exact});
        }
    }
    return out;
}

std::vector<CopiedChange> changedLooseSources(const fs::path& outputDirectory, const VirtualFileSystem& vfs)
{
    std::map<std::string, CopiedChange> byMod;
    for (const auto& c : readCopiedFiles(outputDirectory)) {
        const auto* f = vfs.find(c.source);
        const bool archived = !c.archive.empty();
        // From an archive: its update is seen by the archive itself (addCopiedChanges); here, a loose file added over
        // it since. (An archive winner's copy keeps its path, so what is found there can be the copy.)
        if (archived ? !f || f->sources.empty() || c.source == c.copy : f && !c.exact)
            continue;
        std::string mod;
        if (archived) {
            mod = vfs.winnerName(*f);
        } else if (f) {
            std::string rel = c.copy;
            std::replace(rel.begin(), rel.end(), '\\', '/');
            std::error_code ec;
            const auto size = fs::file_size(outputDirectory / utf8ToPath(rel), ec);
            if (ec || f->sizes.empty() || size == f->sizes.back())
                continue;
            mod = vfs.winnerName(*f);
        }
        auto& change = byMod[mod];
        change.mod = mod;
        if (!change.files++)
            change.example = c.source;
    }
    std::vector<CopiedChange> out;
    for (auto& [mod, change] : byMod)
        out.push_back(std::move(change));
    return out;
}

void addCopiedChanges(ChangeReport& report, const fs::path& outputDirectory, const std::vector<CopiedChange>& loose)
{
    if (report.status == BuildStatus::NotBuilt)
        return;
    auto files = [](size_t n) { return formatCount(n) + (n == 1 ? " file" : " files"); };
    auto needsBuild = [&](ChangeItem& item, size_t n) {
        const std::string why = "the build holds " + files(n) + " copied from the version before";
        item.affectsBuild = true;
        item.detail += (item.detail.empty() ? "" : "; ") + why;
        report.reasons.push_back(item.category + " " + item.kind + ": " + item.name + " (" + why +
                                 ", which the game uses instead of the new ones)");
        report.status = BuildStatus::RequiresRebuild;
    };
    if (std::any_of(report.items.begin(), report.items.end(),
                    [](const ChangeItem& i) { return i.category == "Archive" && i.kind == "Updated"; })) {
        std::map<std::string, size_t> fromArchive;
        for (const auto& c : readCopiedFiles(outputDirectory))
            if (!c.archive.empty())
                ++fromArchive[toLower(c.archive)];
        for (auto& i : report.items)
            if (i.category == "Archive" && i.kind == "Updated")
                if (const auto it = fromArchive.find(toLower(i.name)); it != fromArchive.end())
                    needsBuild(i, it->second);
    }
    for (const auto& change : loose) {
        auto it = std::find_if(report.items.begin(), report.items.end(), [&](const ChangeItem& i) {
            return i.category == "Mod" && i.kind == "Updated" && i.name == change.mod && !change.mod.empty();
        });
        if (it == report.items.end())
            it = report.items.insert(report.items.end(),
                                     change.mod.empty()
                                         ? ChangeItem{"Files", "Removed", change.example, "no mod provides it now", false}
                                         : ChangeItem{"Mod", "Updated", change.mod, "e.g. " + change.example, false});
        needsBuild(*it, change.files);
    }
}

} // namespace fo4mx
