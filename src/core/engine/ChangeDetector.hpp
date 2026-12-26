#pragma once

#include "engine/CompilationEngine.hpp"
#include "engine/Exporter.hpp"
#include "engine/Session.hpp"
#include "util/Json.hpp"
#include "util/Progress.hpp"
#include "vfs/GameInstall.hpp"

#include <string>
#include <vector>

namespace fo4mx {

struct ModFingerprint {
    std::string name;
    bool enabled = true;
    int32_t priority = 0;
    uint64_t files = 0;
    uint64_t bytes = 0;
    uint64_t hash = 0; // order-independent hash of (path, size, modified) of every file
};

struct FileFingerprint {
    std::string name;
    std::string mod;
    uint64_t size = 0;
    int64_t modified = 0;
    uint64_t hash = 0; // plugins: whole file; archives and outputs: sampled content
    bool active = false;
    int32_t loadOrder = -1;
    std::string recordTypes; // plugins: "WEAP OMOD COBJ"
};

// Loose files of a mod that changed since an export copied them (CopiedFiles.hpp).
struct CopiedChange {
    std::string mod; // empty: no mod provides them now
    size_t files = 0;
    std::string example;
};

// State of the mod space at one point in time. The "build" snapshot is taken
// after a successful export and is the reference for change detection.
struct InstallSnapshot {
    int64_t created = 0;
    std::string installKind;
    std::string profile;
    std::vector<ModFingerprint> mods;
    std::vector<FileFingerprint> plugins;
    std::vector<FileFingerprint> archives;
    std::vector<std::string> loadOrder; // active plugins
    uint64_t looseFiles = 0;
    std::string language; // the game's (ResolvedInstall::gameLanguage); empty in snapshots made before it
    // Not stored: whether a build is being played with now (the plugins it compiled are disabled in the load
    // order because its outputs replace them, or an earlier build's outputs are enabled).
    bool buildInUse = false;

    // Build information (only in build snapshots).
    bool isBuild = false;
    std::vector<std::string> compiledPlugins;
    std::vector<std::string> participants; // plugins whose records shaped the output
    std::string outputDirectory;
    std::vector<FileFingerprint> outputs;
    uint64_t settingsHash = 0;
    // The most memory the app had held when the build was exported (commit on Windows): about what the next
    // rebuild of a similar load order needs. 0 in builds recorded before it.
    uint64_t peakMemory = 0;
    int outputCount = 0; // builds: output plugins it was compiled into (empty ones too); 0: not recorded
    // Not stored: the reference build's copies whose loose originals changed since (captureQuick looks).
    bool copiesChecked = false;
    std::vector<CopiedChange> copiesChanged;
    // Not stored: where the game writes this install's saves (to read the newest one).
    std::filesystem::path savesFolder;

    json::Value toJson() const;
    static InstallSnapshot fromJson(const json::Value& v);
};

// Runtime profile and definitions fingerprint, as recorded in the build settings.
std::string definitionsId(const RecordDefinitions& defs);

enum class BuildStatus : uint8_t { NotBuilt, UpToDate, ChangesDetected, RequiresRebuild };
const char* buildStatusName(BuildStatus s); // the stored name ("Requires Rebuild"), compared by the app
const char* buildStatusLabel(BuildStatus s); // what is shown ("Update Build Needed")

struct ChangeItem {
    std::string category; // Mod, Plugin, Archive, Load Order, Output, Settings
    std::string kind;     // Added, Removed, Updated, Enabled, Disabled, Moved, Missing, Modified, Changed
    std::string name;
    std::string detail;
    bool affectsBuild = false;
};

struct ChangeReport {
    BuildStatus status = BuildStatus::NotBuilt;
    int64_t referenceTime = 0;
    int64_t checkedTime = 0;
    std::vector<ChangeItem> items;
    size_t newMods = 0, removedMods = 0, updatedMods = 0;
    size_t addedPlugins = 0, removedPlugins = 0, updatedPlugins = 0;
    size_t archiveChanges = 0, loadOrderChanges = 0;
    // Changes that are this build's own switch-over (its outputs installed and enabled, its compiled plugins
    // disabled, this app's packages added to the mod manager): expected, so they are not changes.
    size_t switchedOver = 0;
    std::vector<std::string> affectedRecordTypes;   // record types in changed plugins
    std::vector<std::string> unaffectedRecordTypes; // compiled types no changed plugin touches
    std::vector<std::string> reasons;               // why a rebuild is required
    // Plugins compiled into the build in use (its outputs are enabled) that were removed or updated since: saves
    // made with that build lose the records it gave them (removed), or may (updated).
    std::vector<std::string> saveWarnings;
};

// Installation fingerprinting and change detection (the "build system" view).
class ChangeDetector {
public:
    // Full snapshot from a scanned session.
    static InstallSnapshot capture(const Session& session);
    // Adds build information after an export.
    static void addBuild(InstallSnapshot& snapshot, const Session& session, const CompiledOutput& compiled,
                         const ExportResult& exported, uint64_t settingsHash);
    // Fast snapshot without indexing records: resolves the install, walks the
    // virtual Data folder and reads plugin headers. Hashes are only computed
    // for files whose size or date differ from `reference`.
    static InstallSnapshot captureQuick(const InstallConfig& config, const InstallSnapshot* reference,
                                        ProgressSink& progress = nullProgress());
    static ChangeReport compare(const InstallSnapshot* reference, const InstallSnapshot& current);
    // Fingerprints the reference build's generated plugins as they are on disk now.
    static void fingerprintOutputs(const InstallSnapshot& reference, InstallSnapshot& current);

    // Hash of everything besides the mod space that changes the output. User
    // resolutions are hashed by plugin name so the value is stable across sessions.
    static uint64_t settingsHash(const Session& session, const CompileOptions& compile,
                                 const std::vector<std::string>& excluded);
    // Same, with resolutions given as "origin.esp:objectId=winner.esp" strings.
    static uint64_t settingsHash(const CompileOptions& compile, const std::vector<std::string>& excluded,
                                 const std::string& runtimeName, std::vector<std::string> resolutions);
};

} // namespace fo4mx
