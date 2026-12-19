#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace fo4mx {
struct FormMapping;
struct ResolvedInstall;
}

namespace fo4mx::diagnostics {

// xEdit (FO4Edit) as a second opinion on a build: found on the PC, started the way the mod manager needs, and
// its "Check for Errors" messages read back with the mod behind every output record they name.

struct XEditProgram {
    std::filesystem::path exe;
    std::string mo2Title; // its title in Mod Organizer 2's executables list, when it is there
    std::string from;     // where it was found: "Settings", "Mod Organizer 2", "game folder", ...
};

// Every copy found, the configured one first: `configured` (Settings), Mod Organizer 2's executables list,
// then the game folder, its Tools folder and the folders beside the game folder or the MO2 instance.
std::vector<XEditProgram> findXEdit(const ResolvedInstall* install, const std::filesystem::path& configured);
// Mod Organizer 2's executables list in ModOrganizer.ini ([customExecutables]): (title, program) pairs.
std::vector<std::pair<std::string, std::filesystem::path>> mo2Executables(std::string_view iniText);
bool isXEditName(const std::filesystem::path& exe); // FO4Edit.exe, FO4Edit64.exe, xEdit.exe, xEdit64.exe

struct XEditLaunch {
    std::filesystem::path program; // empty: it cannot be started from here (`note` says what to do)
    std::vector<std::string> args;
    std::filesystem::path workingDir;
    std::string note;
};
// Mod Organizer 2: through MO2 (its portable instance, with the executable's title), so xEdit sees the mods;
// otherwise xEdit itself.
XEditLaunch xEditLaunch(const XEditProgram& program, const ResolvedInstall* install);

// The log xEdit writes beside itself when it closes (FO4Edit_log.txt): the newest of the programs' logs.
std::filesystem::path newestXEditLog(const std::vector<XEditProgram>& programs);

struct XEditError {
    std::string plugin;  // the plugin the check was in ("Checking for Errors in [0A] Dummy_Plugin_01.esp")
    std::string record;  // the record line as xEdit wrote it
    std::string signature;
    uint32_t formId = 0; // as xEdit numbered it
    std::string field;   // the element path, "KWDA - Keywords \ #0"
    std::string message; // after "->"
    std::string kind;    // the message with FormIDs, names and numbers taken out, for counting
    bool inOutput = false;   // the plugin is an output of the build
    bool ownRecord = false;  // a record the output defines (else an override of another plugin's record)
    std::string source;      // the original mod, when the FormID map knows the record
    uint32_t sourceObjectId = 0;
    std::string editorId;
};

struct XEditCheck {
    bool recognised = false; // the text has "Checking for Errors" sections
    std::vector<std::string> plugins; // checked, in order
    size_t reportedErrors = 0;        // the "Errors found: N" totals xEdit printed
    std::vector<XEditError> errors;
    std::map<std::string, size_t> byKind, byPlugin, bySource;
    size_t inOutputs = 0, translated = 0;
};

XEditCheck readXEditCheck(std::string_view text, const std::vector<FormMapping>& formMap);
std::string formatXEditCheck(const XEditCheck& check, size_t examples = 40);

} // namespace fo4mx::diagnostics
