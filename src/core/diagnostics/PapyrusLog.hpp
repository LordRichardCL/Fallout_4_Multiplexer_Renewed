#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace fo4mx {
struct FormMapping;
class Session;
}

namespace fo4mx::diagnostics {

// A load order as the game numbers it: full plugins 00..FD by position, light plugins FE xxx, and medium ones FD xx
// with MediumMasters.dll (engine/MediumPlugins.hpp).
struct RuntimeLoadOrder {
    std::vector<std::string> full;
    std::vector<std::string> light;
    std::vector<std::string> medium;
    // The plugin and object ID of a runtime FormID; plugin "" when its index is not in the lists,
    // "(created in game)" for FF.
    std::pair<std::string, uint32_t> resolve(uint32_t formId) const;
};

// Papyrus logs (Documents\My Games\Fallout4\Logs\Script\Papyrus.0.log) name objects by runtime FormID,
// "[Quest <MyQuest (0A001234)>]". Unlike a crash log they carry no plugin list, so they are read with the
// load order the game had, which is the current one when nothing changed since. Each FormID is translated
// through the build's FormID map when an output defines it, and the errors and warnings are counted.
struct PapyrusFormRef {
    std::string formId;   // 8 hex digits, as written
    std::string name;     // the object's name or type in the log ("MyQuest", "ObjectReference")
    std::string plugin;   // from the load order
    uint32_t objectId = 0;
    size_t mentions = 0;
    size_t inErrors = 0;  // mentions on error lines
    std::string firstLine;
    bool inOutput = false;
    std::string source;   // the original plugin, when translated
    uint32_t sourceObjectId = 0;
    std::string editorId;
    std::string signature;
    bool redirected = false;
};

struct PapyrusMessage {
    std::string text; // the message with numbers and FormIDs as written the first time
    size_t count = 0;
};

// A script the log names (in a call stack, a "Cannot open store" error, a .psc file), with the mod that
// provides its compiled file scripts\<name>.pex.
struct PapyrusScript {
    std::string name;     // "Namespace:Script" as the game names it
    std::string mod;      // the mod providing scripts\namespace\script.pex; "" when none does
    size_t mentions = 0;
    size_t inErrors = 0;
    bool missing = false; // "Cannot open store for class": the game did not find it
};

// A script calling native functions that no loaded F4SE plugin provides ("Unbound native function"): its
// mod's DLL is missing, did not load, or is for another game version. Each call fails, and when the script
// polls on a timer it fills the log and keeps the script engine busy.
struct PapyrusUnboundNatives {
    std::string script;                 // the caller: the first script in the error's stack; "" when none
    std::string mod;                    // the mod providing its .pex, when known
    std::vector<std::string> functions; // the functions, most called first
    size_t calls = 0;
    double perSecond = 0;               // calls over the time between its first and last call (0: one moment)
};

// A script whose errors (with their call stacks) fill much of the log.
struct PapyrusNoisyScript {
    std::string script, mod;
    size_t lines = 0; // error and stack lines it accounts for
};

struct PapyrusReport {
    bool recognised = false; // has Papyrus log lines
    size_t lines = 0, errors = 0, warnings = 0;
    std::vector<PapyrusMessage> topErrors;   // most frequent first
    std::vector<PapyrusFormRef> refs;        // translated first, then most mentioned
    size_t translated = 0, untranslated = 0; // in an output: found in the map or not
    std::vector<PapyrusScript> scripts;      // most in errors first
    std::vector<PapyrusUnboundNatives> unbound; // most calls first
    std::vector<PapyrusNoisyScript> noisy;      // scripts behind at least 10% of the lines, most first
};

// Seconds of a Papyrus line's time stamp "[12/20/2026 - 10:24:25PM]" (on a running day count); -1 when the
// line has none.
long long papyrusLineTime(std::string_view line);

// `scriptOwner`: the mod providing a script file ("scripts\\ns\\name.pex"), "" when none does; optional.
using ScriptOwner = std::function<std::string(const std::string& pexPath)>;
PapyrusReport translatePapyrusLog(std::string_view text, const RuntimeLoadOrder& loadOrder,
                                  const std::vector<FormMapping>& formMap, const std::set<std::string>& redirected,
                                  const ScriptOwner& scriptOwner = {});
// The owner lookup for a scanned session: loose files and archives, the winning mod.
ScriptOwner scriptOwnerOf(const Session& session);
std::string formatPapyrusReport(const PapyrusReport& report, size_t limit = 100);

// The session's active load order, numbered as the game numbers it.
RuntimeLoadOrder runtimeLoadOrder(const Session& session);

// The medium plugins the game had in its last session, in order: MediumMasters.dll lists them in MediumMasters.log
// ("medium 00: Name.esp (form IDs FD000001-FD00FFFF)") in the F4SE folder, where f4se.log and the crash logs are.
std::vector<std::string> mediumPluginsIn(std::string_view mediumMastersLog);
// The same from the MediumMasters.log beside a log in that folder; empty when there is none.
std::vector<std::string> mediumPluginsBeside(const std::filesystem::path& log);

// A build's FormID map and redirected copies from its export (its Data folder or root). False when the
// export holds no Multiplexer_FormMap.tsv.
bool readBuildMap(const std::filesystem::path& exportRoot, std::vector<FormMapping>& map,
                  std::set<std::string>& redirected);

// A warning when `log` (a crash or Papyrus log) was written before the build in `exportRoot` was exported: its
// output plugins' FormIDs may then belong to an earlier build, and translating them through this build's map
// can name the wrong mods. Empty when the log is newer, or either file is missing.
std::string logBuildWarning(const std::filesystem::path& log, const std::filesystem::path& exportRoot);

// Documents\My Games\Fallout4\Logs\Script\Papyrus.0.log
std::filesystem::path defaultPapyrusLog();

// A log read in part when it is large (Papyrus logs can grow to many gigabytes): at most `maxBytes`, from the
// end (the latest lines) or from the start (the start of the session). Starts and ends on whole lines; a note
// says what was left out. The whole file when it is smaller.
inline constexpr uint64_t kLogReadLimit = 64ull << 20;
std::string readLogPart(const std::filesystem::path& file, bool fromEnd, uint64_t maxBytes = kLogReadLimit,
                        bool* clipped = nullptr);

} // namespace fo4mx::diagnostics
