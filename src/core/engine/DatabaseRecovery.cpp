#include "engine/DatabaseRecovery.hpp"

#include "db/Database.hpp"
#include "db/DatabaseWriter.hpp"
#include "engine/Decisions.hpp"
#include "util/Text.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>
#include <tuple>
#include <vector>

#include <spdlog/spdlog.h>

namespace fo4mx {

namespace fs = std::filesystem;

namespace {

using Choice = std::tuple<std::string, uint32_t, std::string>;

// Reads the winner choices; throws what SQLite says when the file cannot be read.
std::vector<Choice> readChoices(db::Database& d)
{
    std::vector<Choice> out;
    (void)d.scalar("PRAGMA schema_version");
    const auto tables = d.scalar("SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = 'UserResolutions'");
    if (!tables || *tables == 0)
        return out;
    auto st = d.prepare("SELECT origin_plugin, object_id, winner_plugin FROM UserResolutions");
    while (st.step())
        out.emplace_back(st.columnText(0), static_cast<uint32_t>(st.columnInt(1)), st.columnText(2));
    return out;
}

// What can still be read of the choices in a damaged file (rows before the damage).
std::vector<Choice> salvage(const fs::path& file)
{
    std::vector<Choice> out;
    try {
        db::Database d(file);
        auto st = d.prepare("SELECT origin_plugin, object_id, winner_plugin FROM UserResolutions");
        while (st.step())
            out.emplace_back(st.columnText(0), static_cast<uint32_t>(st.columnInt(1)), st.columnText(2));
    } catch (const std::exception&) {
    }
    return out;
}

} // namespace

bool isDatabaseDamage(const std::string& message)
{
    const std::string m = toLower(message);
    return m.find("file is not a database") != std::string::npos || m.find("malformed") != std::string::npos ||
           m.find("file is encrypted or is not a database") != std::string::npos;
}

fs::path decisionsBackupPath(const fs::path& database)
{
    return database.parent_path() / utf8ToPath(pathToUtf8(database.stem()) + "_decisions.backup.json");
}

std::string DatabaseCheck::notice() const
{
    if (!recovered)
        return {};
    std::string s = "The results database was damaged (" + problem + "), so it was set aside as " +
                    pathToUtf8(setAside.filename()) + " and a new one was created. Scan and Analyse again to fill it.";
    if (choicesRestored)
        s += " Your " + std::to_string(choicesRestored) + " conflict winner choice(s) were put back from " +
             restoredFrom + ".";
    else
        s += " No conflict winner choices had to be put back.";
    return s;
}

DatabaseCheck checkResultsDatabase(const fs::path& database)
{
    DatabaseCheck r;
    std::error_code ec;
    if (database.empty() || !fs::exists(database, ec))
        return r;
    try {
        db::Database d(database);
        (void)readChoices(d);
        return r;
    } catch (const std::exception& e) {
        if (!isDatabaseDamage(e.what()))
            return r; // locked, no permission...: not ours to change
        return recoverResultsDatabase(database, e.what());
    }
}

DatabaseCheck recoverResultsDatabase(const fs::path& database, const std::string& problem)
{
    DatabaseCheck r;
    std::error_code ec;
    if (database.empty() || !fs::exists(database, ec) || !isDatabaseDamage(problem))
        return r;
    r.problem = problem;
    spdlog::warn("The results database {} is damaged: {}", pathToUtf8(database), r.problem);
    std::vector<Choice> choices = salvage(database);
    if (!choices.empty())
        r.restoredFrom = "the damaged database";

    // Set aside (with SQLite's side files), never deleted.
    r.setAside = database;
    r.setAside += ".unreadable";
    fs::remove(r.setAside, ec);
    fs::rename(database, r.setAside, ec);
    if (ec)
        throw std::runtime_error("The results database " + pathToUtf8(database) + " is damaged (" + r.problem +
                                 ") and could not be moved aside: " + ec.message() + ". Close other programs using it, "
                                 "or delete it; it is made again by Scan.");
    for (const char* suffix : {"-wal", "-shm", "-journal"}) {
        auto side = database;
        side += suffix;
        auto sideAside = r.setAside;
        sideAside += suffix;
        fs::remove(sideAside, ec);
        fs::rename(side, sideAside, ec);
    }

    if (choices.empty()) {
        const auto backup = decisionsBackupPath(database);
        if (fs::exists(backup, ec)) {
            try {
                std::ifstream in(backup, std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                for (const auto& c : DecisionsFile::fromJson(text).resolutions)
                    choices.emplace_back(c.origin, c.objectId, c.winner);
                if (!choices.empty())
                    r.restoredFrom = "the decisions backup (" + pathToUtf8(backup.filename()) + ")";
            } catch (const std::exception& e) {
                spdlog::warn("The decisions backup {} could not be read: {}", pathToUtf8(backup), e.what());
            }
        }
    }
    db::Database fresh(database);
    db::DatabaseWriter w(fresh);
    w.initSchema();
    {
        db::Transaction tx(fresh);
        for (const auto& [origin, id, winner] : choices)
            w.saveResolution(origin, id, winner);
        tx.commit();
    }
    r.choicesRestored = choices.size();
    r.recovered = true;
    spdlog::warn("{}", r.notice());
    return r;
}

} // namespace fo4mx
