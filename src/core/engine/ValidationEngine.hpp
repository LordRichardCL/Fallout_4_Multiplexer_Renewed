#pragma once

#include "engine/CompilationEngine.hpp"
#include "engine/Session.hpp"
#include "esp/FieldDecoder.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fo4mx {

struct ValidationIssue {
    Severity severity = Severity::Warning;
    std::string category; // Missing References, Broken FormIDs, Duplicate IDs, ...
    std::string message;
    std::string plugin;
    std::string formId;
    FormKey record; // the generated record the finding is about, when there is one
    std::string cause; // likely cause, in plain language (filled from the category when empty)
};

struct ValidationReport {
    uint64_t checks = 0;
    uint64_t passed = 0;
    uint64_t warnings = 0;
    uint64_t errors = 0;
    std::vector<ValidationIssue> issues;
    FormKey context; // record being checked; copied into findings made meanwhile

    bool critical() const { return errors > 0; }
    void pass(uint64_t n = 1)
    {
        checks += n;
        passed += n;
    }
    void fail(Severity s, std::string category, std::string message, std::string plugin = {}, std::string formId = {});
    void merge(const ValidationReport& other);
    void fillCauses(); // general explanations for findings without a specific likely cause
    // Why a build stopped, for a message and the log: the count, then the first `max` errors (category, plugin,
    // FormID and message, each cut to a few hundred characters) and how many more there are.
    std::string blockingSummary(size_t max = 5) const;
};

// How one subrecord of one record type decodes across the whole load order.
struct DefinitionStat {
    Signature record;
    Signature sub;
    bool described = false;
    uint64_t occurrences = 0;
    uint64_t sizeIssues = 0;
    uint64_t formIds = 0;   // FormIDs read at described offsets (non-null)
    uint64_t resolved = 0;  // ... that name an existing record
    uint64_t softRefs = 0;  // values in undescribed bytes that look like FormIDs
    std::string example;    // a record showing the problem
    uint64_t decodeFailures = 0; // records whose subrecord could not be decoded (scanned instead)
    std::map<std::string, uint64_t> failureReasons; // why, numbers replaced (the version kept)
    std::string failureExample;
    std::map<uint32_t, uint64_t> softOffsets;       // byte offset -> values there that look like FormIDs
    std::map<uint32_t, uint64_t> unresolvedOffsets; // byte offset -> described FormIDs there that name nothing
    uint64_t valueSizeOther = 0;             // occurrences whose size differs from the named-value layout
    std::map<uint32_t, uint64_t> valueSizes; // their sizes
};

struct DefinitionCheck {
    std::vector<DefinitionStat> stats;
    std::map<Signature, uint64_t> recordsByType;
    std::vector<Signature> readyCandidates; // Candidate types the load order confirms (no problems found)
    ValidationReport report; // findings, never errors: the check does not block export
    // Nested group writer checked against the load order's own cells, worldspaces and topics.
    size_t layoutPlugins = 0, layoutRebuilt = 0, layoutSameOrder = 0, layoutProblems = 0, layoutDefects = 0;
    size_t layoutEmptyGroups = 0, layoutRepeatedTop = 0;
};

// A file whose winning archive changes once compiled plugins' archives load from the INI list.
struct ArchivePriorityChange {
    std::string path;
    std::string before, beforeMod; // archive that wins today
    std::string after, afterMod;   // archive that wins after switching to the compiled output
};

// Stage Validate: proves the compiled output is internally consistent before
// anything is written, and re-reads the written files afterwards.
class ValidationEngine {
public:
    static ValidationReport validate(const Session& session, const CompiledOutput& compiled,
                                     ProgressSink& progress = nullProgress());
    static ValidationReport validateWrittenFiles(const CompiledOutput& compiled,
                                                 const std::vector<std::filesystem::path>& files);

    // Archives listed in SResourceArchiveList2 load before every plugin's own archives. Once compiled
    // plugins are disabled, their archives move into that list, so an archive of a plugin that stays
    // can start winning files it used to lose. Loose files are unaffected (they beat all archives).
    // Compiled plugins whose archives (loaded from the INI list after switching over) would no longer
    // serve files they serve today, with the number of such files.
    static std::map<PluginIndex, size_t> archiveLosers(const Session& session, const CompiledOutput& compiled);
    // Each file that would change winner: its asset entry and the source (index into sources) that
    // wins today, which a loose copy keeps winning.
    static std::vector<std::pair<uint32_t, uint32_t>> archiveWinners(const Session& session,
                                                                     const CompiledOutput& compiled);
    static std::vector<ArchivePriorityChange> checkArchivePriority(const Session& session,
                                                                   const CompiledOutput& compiled);

    // Decodes every record of the compilable types (or `types`) in the load order, base game
    // included, and reports layouts that look wrong: FormIDs at described offsets that do not
    // resolve, unexpected sizes, and undescribed data that looks like FormIDs.
    // `groupLayouts`: also rebuild the load order's plugins with cells, worldspaces, quests or topics.
    static DefinitionCheck checkDefinitions(Session& session, const std::vector<Signature>& types = {},
                                            ProgressSink& progress = nullProgress(), unsigned threads = 0,
                                            bool groupLayouts = true);
    // Part of the definition check: the nested group writer against every active plugin with cells,
    // worldspaces or dialogue topics (LayoutCheck); findings in `out.report`, category "Group Layout".
    static void checkGroupLayouts(const Session& session, DefinitionCheck& out, ProgressSink& progress = nullProgress(),
                                  unsigned threads = 0);
};

} // namespace fo4mx
