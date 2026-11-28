#pragma once

// Placed references per plugin, counted from record headers only (no record is decoded). For finding
// out whether the game stops creating references at a fixed total: the counts of every plugin in load
// order, and optionally the counts inside one plugin up to one record (where the game was seen to stop).
// Read only.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fo4mx::diagnostics {

struct RefCounts {
    uint64_t records = 0;           // every record (groups not counted)
    uint64_t newRecords = 0;        // records with this plugin's own FormID index
    uint64_t newRefs = 0;           // placed references (REFR, ACHR and the other placed types) of its own
    uint64_t newPersistent = 0;     // of those, flagged persistent
    uint64_t newDeleted = 0;        // of those, flagged deleted
    uint64_t overrideRefs = 0;      // placed references overriding another plugin's
    uint64_t overridePersistent = 0;
};

struct PluginRefCounts {
    std::string name;
    bool found = false;
    bool masterFlag = false;  // TES4 ESM flag (0x1)
    bool lightFlag = false;   // TES4 ESL flag (0x200)
    uint64_t bytes = 0;
    uint32_t masters = 0;
    RefCounts all;
    // With a stop record: the counts up to (not including) that record, in file order.
    bool stopFound = false;
    RefCounts beforeStop;
    std::string error;
};

// One plugin. stopObjectId: a FormID's low 24 bits (the plugin's own record) to count up to.
PluginRefCounts countPluginRefs(const std::filesystem::path& file, std::optional<uint32_t> stopObjectId = {});

// The tab-separated table the support request asks for (one line per plugin, in the order given).
std::string formatRefCounts(const std::vector<PluginRefCounts>& rows);

} // namespace fo4mx::diagnostics
