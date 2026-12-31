#pragma once

#include "engine/ConflictEngine.hpp"
#include "engine/FieldModel.hpp"
#include "engine/Session.hpp"
#include "esp/FieldDecoder.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The build cache's entries and keys (BuildCache stores them): what each component holds, how it is encoded,
// and the content signatures entries are found by.

namespace fo4mx {

// Record index entry of one plugin, independent of the session's plugin numbering.
struct CachedRecord {
    Signature sig;
    uint32_t flags = 0;
    uint32_t dataSize = 0;
    uint32_t rawFormId = 0;
    uint64_t offset = 0;
    uint64_t hash = 0;
    std::string editorId;
    uint8_t placement = 0; // Placement::Kind
    bool persistent = false;
    uint32_t parentRaw = 0;
    uint32_t versionControl1 = 0;
    uint16_t versionControl2 = 0;
};

struct CachedPluginIndex {
    uint64_t fileHash = 0;
    std::vector<CachedRecord> records;
};

// Result of merging one override chain.
struct CachedMerge {
    FieldSet fields;
    bool merged = false;
    std::vector<uint32_t> contributors;            // chain indices
    std::vector<uint8_t> equalsInstance;           // result identical to chain[i]
    std::vector<std::vector<DecodeIssue>> issues;  // per chain entry
    uint32_t leveledEntries = 0;                   // FieldAnalysis::leveledEntries, 0 = the list fits
    std::vector<uint32_t> leveledLeftOut;          // chain indices
};

// A plugin's record index, encoded for the cache (nullopt when the bytes cannot be read).
std::vector<uint8_t> encodePluginIndex(const CachedPluginIndex& index);
std::optional<CachedPluginIndex> decodePluginIndex(std::span<const uint8_t> blob);

// Hash of the first and last 64 KiB plus the size: cheap content check for large files.
uint64_t sampleFileHash(const std::filesystem::path& path, uint64_t size);
uint64_t fullFileHash(const std::filesystem::path& path);

// Content signature of an override chain: every instance's plugin, master list, string tables
// (localised plugins) and record bytes.
uint64_t chainSignature(const Session& session, const FormGroup& group);

// Serialisation. FormKeys are stored by plugin name; deserialising fails
// (returns nullopt) when a referenced plugin no longer exists.
std::vector<uint8_t> serializeConflict(const Session& session, const ConflictEntry& entry);
std::optional<ConflictEntry> deserializeConflict(const Session& session, std::span<const uint8_t> blob);
std::vector<uint8_t> serializeMerge(const Session& session, const CachedMerge& merge);
std::optional<CachedMerge> deserializeMerge(const Session& session, std::span<const uint8_t> blob);
std::vector<uint8_t> serializeEdges(const Session& session, const std::vector<std::pair<FormKey, Signature>>& refs);
std::optional<std::vector<std::pair<FormKey, Signature>>> deserializeEdges(const Session& session,
                                                                            std::span<const uint8_t> blob);

// Conflict cell values reference forms through tokens so labels (which contain
// load-order FormIDs) are rendered against the current load order.
std::string formToken(FormKey key);
std::string renderFormTokens(const Session& session, const std::string& text);
// The same text with forms as "Plugin.esp:objectID", independent of the load order (stable identifiers).
std::string stableFormTokens(const Session& session, const std::string& text);

} // namespace fo4mx
