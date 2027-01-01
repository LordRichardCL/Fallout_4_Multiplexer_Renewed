#pragma once

#include "esp/Record.hpp"

#include <string>
#include <vector>

namespace fo4mx {

struct MasterEntry {
    std::string name;
    uint64_t size = 0;
};

// Decoded TES4 record.
struct PluginHeader {
    RecordHeader record;
    float version = 1.0f;
    int32_t numRecords = 0;
    uint32_t nextObjectId = kDefaultNextObjectId;
    std::string author;
    std::string description;
    std::vector<MasterEntry> masters;
    std::vector<Subrecord> extra; // ONAM, INTV, INCC and anything unknown, preserved
    // ONAM: the records of its masters an ESM-flagged plugin overrides (as stored: file FormIDs),
    // which the game loads up front. Read from `extra`, which keeps the bytes for writing.
    std::vector<uint32_t> overriddenForms;

    static constexpr uint32_t kDefaultNextObjectId = 0x800;

    bool isMasterFlagged() const { return (record.flags & RecordFlags::Master) != 0; }
    bool isLightFlagged() const { return (record.flags & RecordFlags::Light) != 0; }
    // The flag alone: whether the game loads the plugin as medium is PluginInfo::medium.
    bool isMediumFlagged() const { return (record.flags & (RecordFlags::Light | RecordFlags::Medium)) == RecordFlags::Medium; }
    bool isLocalized() const { return (record.flags & RecordFlags::Localized) != 0; }

    static PluginHeader fromRecord(const Record& rec);
    Record toRecord() const;
};

} // namespace fo4mx
