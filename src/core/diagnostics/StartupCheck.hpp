#pragma once

#include "diagnostics/PapyrusLog.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fo4mx {
class AssetIndex;
}

namespace fo4mx::diagnostics {

// Startup popups and MCM menus: did the quests a build compiled start, and did the menus it relinked come up?
//
// A Papyrus log only records a quest when something goes wrong, or when the game writes out the scripts it is
// running (on a save, or a stack dump). So a quest that started cleanly leaves no trace; the check reports what
// the log does prove: quests seen running, quests whose script could not attach (they never run, so any
// message they would show never appears), and message calls that found no message. MCM keeps no per-menu log;
// for the menus whose required plugin a build relinked it lists what to look for in game, with the scripts
// that registered for their settings.

struct StartupMessage {
    uint32_t formId = 0; // runtime FormID
    std::string editorId;
    std::string text;    // title, or the start of the body
};

struct StartupQuest {
    enum class State : uint8_t {
        NoTrace,          // nothing in the log: normal for a quest that started without problems
        SeenRunning,      // its scripts appear in a call stack: it started
        ScriptMissing,    // "Cannot open store": the mod does not ship the script, so it never runs
        ScriptWrongType,  // the script exists but extends another type
    };
    uint32_t formId = 0;  // runtime FormID
    std::string outputPlugin;
    std::string editorId;
    std::string source;   // the plugin it was compiled from; "" for an override of a plugin that stays
    bool startGameEnabled = false;
    std::vector<std::string> scripts;
    std::vector<StartupMessage> messageBoxes; // messages its scripts hold that show as a box
    State state = State::NoTrace;
    std::string failedScript;

    // From the console quest check (questCheckBatch, run in game with scof): what the game says of it now.
    enum class Console : uint8_t {
        NotChecked, // no result for it (no result file, or the file is from another build)
        Running,    // GetQuestRunning 1
        Ran,        // not running, but a stage was set: it started and was stopped (often by itself)
        NotRunning, // not running and no stage set: it never started, or ran and stopped itself without one
        NotFound,   // the console did not know its ID: the output is not loaded, or the ID is not this build's
    };
    Console console = Console::NotChecked;
    int stage = -1;
};

// A Show() (or ShowAsHelpMessage / ShowOnPipboy) call on a message property that is None.
struct FailedPopup {
    std::string call;     // "Show"
    std::string caller;   // the object running the script, as the log names it
    uint32_t formId = 0;
    std::string plugin;   // from the load order
    bool inOutput = false;
    std::string source;   // the original plugin when an output defines it
    size_t count = 0;
};

// An MCM menu whose config requires a plugin a build compiled; MCM hides a menu whose required plugin is not
// active, so the build pointed the requirement at the output.
struct McmMenu {
    std::string config;   // its folder under MCM\Config
    std::string required; // the plugins the config named (", " between several)
    std::string now;      // the outputs it names now
    bool scriptRegistered = false; // a script registered for "OnMCMSettingChange|<config>" in the log
};

struct McmLogSummary {
    bool found = false;
    size_t settingFiles = 0;
    size_t settings = 0;
    std::vector<std::string> warnings;
};

struct StartupCheckInputs {
    std::filesystem::path exportRoot; // the build to check (its Data folder holds the outputs and their records)
    std::string papyrusLog;           // Papyrus.0.log text; empty when there is none
    std::string mcmLog;               // MCM.log text; empty when there is none
    RuntimeLoadOrder loadOrder;       // the game's load order: numbers the outputs and their masters
    std::string consoleResult;        // the console quest check's output (kQuestCheckResult); empty when none
    // For the missing-script lookup: the scanned install's assets (loose files and every archive the load
    // order loads), and MultiplexerArchiveLoader.log of the same session (which archives the game opened).
    const AssetIndex* assets = nullptr;
    std::string archiveLoaderLog;
};

// A script the Papyrus log says the game could not find ("Cannot open store for class X, missing file?"),
// looked up in the scanned install.
struct MissingScript {
    enum class Found : uint8_t {
        NotChecked, // no scanned install to look in
        NotShipped, // no loose file and no archive in the scanned load order has it
        Loose,      // a loose file has it
        InArchive,  // an archive the load order loads has it
    };
    std::string name;   // as the log names it
    std::string path;   // scripts\a\b.pex
    Found found = Found::NotChecked;
    std::string archive; // InArchive: the archive with the winning copy
    std::string mod;     // the mod providing the file or archive
    // From MultiplexerArchiveLoader.log, when read: whether the game opened that archive, as which archive
    // (1-based, of all it opened) and as which general (non-texture) archive.
    bool archiveOpened = false;
    size_t openedAs = 0, generalNumber = 0;
    std::vector<std::string> plugins; // the plugins of the objects it was to attach to (from the log's bind errors)
    size_t objects = 0;
};

// The Papyrus path of a script name: "A:B" -> "scripts\a\b.pex".
std::string scriptAssetPath(std::string_view scriptName);

// The archives a MultiplexerArchiveLoader.log lists as opened, lower case, in the order the game opened them.
std::vector<std::string> archivesOpened(std::string_view archiveLoaderLog);

// The console quest check. A quest that starts cleanly leaves nothing in a Papyrus log; the console says
// whether it is running. questCheckBatch() writes, for every start-game quest of the build, the console's
// GetQuestRunning and GetStage; the player runs it in game with the console's output going to a file:
//     scof "Multiplexer_QuestCheck_Result.txt"
//     bat Multiplexer_QuestCheck
// and checkStartup() reads that file (StartupCheckInputs::consoleResult). Both files are in the game folder
// (beside Fallout4.exe), where the console's bat and scof read and write.
constexpr const char* kQuestCheckBatch = "Multiplexer_QuestCheck.txt";
constexpr const char* kQuestCheckResult = "Multiplexer_QuestCheck_Result.txt";

struct StartupCheck {
    bool buildFound = false;
    bool outputsActive = false;  // the outputs are in the load order (else the log cannot name their records)
    bool logRead = false;
    size_t startupQuests = 0;    // start-game-enabled quests in the outputs
    size_t seenRunning = 0;
    size_t notStarted = 0;       // scripts that could not attach
    size_t withMessageBoxes = 0;
    std::vector<StartupQuest> quests; // the notable ones: could not start, seen running, or holding message boxes
    std::vector<FailedPopup> failedPopups;
    std::vector<McmMenu> mcmMenus;
    size_t mcmReferences = 0;    // Plugin|FormID pairs relinked in MCM configs
    McmLogSummary mcm;

    std::vector<StartupQuest> allQuests; // every start-game quest in the outputs, by source plugin and Editor ID
    // The console quest check, when a result was read.
    bool consoleRead = false;
    size_t consoleRunning = 0, consoleRan = 0, consoleNotRunning = 0, consoleNotFound = 0;
    size_t consoleResults = 0;  // result lines matched to a quest
    size_t consoleExpected = 0; // result lines the batch asks for (two per quest)

    // Every script the log says is missing, looked up in the scanned install.
    std::vector<MissingScript> missingScripts;
    bool assetsChecked = false;     // a scanned install was looked in
    bool loaderLogRead = false;     // MultiplexerArchiveLoader.log was read
    size_t generalArchivesOpened = 0;
};

StartupCheck checkStartup(const StartupCheckInputs& in);

// The console's name for a quest: its Editor ID, or its runtime FormID (8 hex digits) without one.
std::string questConsoleId(const StartupQuest& q);
// The console batch for these quests: GetQuestRunning and GetStage for each, one command a line.
std::string questCheckBatch(const std::vector<StartupQuest>& quests);

// One quest's answers in a console output file.
struct ConsoleQuestAnswer {
    int running = -1;      // GetQuestRunning: 1, 0, or -1 when not read
    int stage = -1;        // GetStage, -1 when not read
    bool notFound = false; // the console reported the ID as unknown
};
// Reads the console's output for a batch of these IDs (in batch order). Results ("GetStage >> 10.00") are
// taken in the batch's order; a command echoed with its ID, or an error naming an ID, puts the reading back
// in step. `matched` counts the result lines given to a quest.
std::vector<ConsoleQuestAnswer> readQuestCheckOutput(const std::vector<std::string>& ids, std::string_view text,
                                                     size_t& matched);

// The console's result file, when there is one written after the build was exported (one from before was made
// for another build's quests, and is left out). `note` says what was read or why not.
std::string loadQuestCheckResult(const std::filesystem::path& file, const std::filesystem::path& exportRoot,
                                 std::string& note);
// Where the console's scof may have written the result: the game folder (the console's folder when the game
// is started from it), its Data folder, Documents\My Games\Fallout4 (and its F4SE folder) and, for Mod
// Organizer 2, its overwrite folder (mo2Path empty: none). A file picked by hand (picked, may be empty) first.
std::vector<std::filesystem::path> questCheckResultPlaces(const std::filesystem::path& gameDir,
                                                          const std::filesystem::path& mo2Path,
                                                          const std::filesystem::path& picked = {});
// The newest result among those places; empty when there is none. `searched` lists the folders looked in.
std::filesystem::path findQuestCheckResult(const std::vector<std::filesystem::path>& places, std::string& searched);
// Writes the batch for the check's quests (unchanged files are left alone). `note` says where, or why not.
bool writeQuestCheckBatch(const std::filesystem::path& file, const StartupCheck& check, std::string& note);
std::string formatStartupCheck(const StartupCheck& check);

// The load order the game had, from f4se.log: the plugin list F4SE writes with each save ("[0A] Mod.esp",
// "[FE:012] Light.esl"). Empty lists when the log holds none.
RuntimeLoadOrder loadOrderFromF4seLog(std::string_view text);
// F4SE's list has no medium plugins (MediumMasters.dll): added from the MediumMasters.log beside f4se.log, or else
// `fallback` (the scanned load order's).
void addMediumPlugins(RuntimeLoadOrder& loadOrder, const std::filesystem::path& f4seLog,
                      std::vector<std::string> fallback = {});
// The load order to read a log's FormIDs with. F4SE writes the game's load order to f4se.log at each save and
// load, so for the latest session's log (Papyrus.0.log, or any log not numbered Papyrus.N.log) that list is the
// one the log was written with; otherwise, or when f4se.log lists none, `fallback` (the scanned load order,
// which differs once you switch back to your original load order). `source` says which was used.
RuntimeLoadOrder loadOrderForLog(const std::filesystem::path& log, const std::filesystem::path& f4seLog,
                                 RuntimeLoadOrder fallback, std::string& source);
std::filesystem::path defaultF4seLog(); // Documents\My Games\Fallout4\F4SE\f4se.log

// Documents\My Games\Fallout4\F4SE\MCM.log
std::filesystem::path defaultMcmLog();
std::filesystem::path defaultArchiveLoaderLog(); // Documents\My Games\Fallout4\F4SE\MultiplexerArchiveLoader.log

} // namespace fo4mx::diagnostics
