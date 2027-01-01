#pragma once

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace fo4mx {
struct FormMapping;
}

namespace fo4mx::diagnostics {

// Buffout 4 crash logs (Documents\My Games\Fallout4\F4SE\Crash-*.log) read against a Multiplexer build: a
// crash log names the output plugins and their FormIDs (Dummy_Plugin_03.esp, 0x0A0012AB), which say nothing
// about the mod behind them. Every FormID the log names is read with the log's own PLUGINS list (the load
// order the game had) and, where it is a record an output defines, translated through the build's FormID map
// to the original mod, object ID, Editor ID and type. Records of other plugins that an output or a
// redirected copy changes are marked as such.
struct CrashFormRef {
    std::string formId;     // as the log writes it (8 hex digits)
    std::string plugin;     // the plugin the FormID belongs to, from the log's PLUGINS list
    uint32_t objectId = 0;  // within that plugin
    std::string where;      // the line the log gives it under (register or stack slot)
    std::string type;       // FormType (kREFR, ...)
    std::string name;       // Name: "..."
    std::string modifiedBy; // Modified by: ... (as written)
    bool inOutput = false;  // defined by an output plugin of the build
    std::string source;     // the original plugin, when translated
    uint32_t sourceObjectId = 0;
    std::string editorId;
    std::string signature;
    bool changedByOutput = false; // a record of another plugin that an output changes
    bool redirected = false;      // the plugin is a redirected copy (Master Redirection)
};

// A precombined mesh the crash log names (a node "0000E4CD_135B94FB_OC", or its file
// Meshes\Precombined\[Plugin.esp\]0000E4CD_135B94FB_OC.nif): the cell's object ID and the mesh's hash, as
// the cell record's XCRI lists them.
struct CrashPrecombine {
    std::string name;      // as the log writes it
    uint32_t cellObjectId = 0;
    uint32_t meshHash = 0;
    std::string plugin;    // the folder under Precombined (the cell's plugin), when the log gives a path
};

struct CrashReport {
    bool recognised = false; // a Buffout 4 or Addictol Crash Logger log
    std::string logger;      // "Buffout 4 ...", "Addictol Crash Logger v1.9.0", ... (the log's header line)
    std::string crashModule; // where the exception happened: "MSVCR110.dll+003C3B9"
    std::vector<std::string> stack; // the call stack's frames with a module (and the function, when named)
    std::string crashFunction; // 1.10.163: the game's function the crash happened in (GameFunctions.hpp)
    bool gameNamesAdded = false; // `crashFunction` or a stack frame has a name the log did not give
    std::vector<CrashPrecombine> precombines; // precombined meshes the log names
    bool inPrecombineLoad = false; // the game's precombined-geometry loader is on the stack or among the objects
    std::string exception;   // Unhandled exception ... line
    std::string game;        // Fallout 4 v...
    size_t pluginsListed = 0;
    std::vector<std::string> outputsLoaded; // output plugins in the log's PLUGINS list
    std::vector<CrashFormRef> refs;          // every FormID named, first mention first
    size_t translated = 0;
    size_t untranslated = 0; // in an output, but not in this build's FormID map (another build?)
    // Context the log gives beside FormIDs.
    double memoryUsedGb = 0, memoryTotalGb = 0; // PHYSICAL MEMORY: used/total
    bool loadingSave = false;                   // a save-loading buffer (BGSLoadFormBuffer) on the stack
    std::string saveName;                       // the save named on the stack, when one is
};

// `outputs`: the build's output plugin names (lowercase or not); `redirected`: its redirected copies; `medium`: the
// medium plugins in order (mediumPluginsBeside the log), which the log's own list does not number.
CrashReport translateCrashLog(std::string_view text, const std::vector<FormMapping>& formMap,
                              const std::set<std::string>& outputs, const std::set<std::string>& redirected,
                              const std::vector<std::string>& medium = {});
std::string formatCrashReport(const CrashReport& report);

// The newest Crash-*.log in `folder` (default: Documents\My Games\Fallout4\F4SE).
std::filesystem::path newestCrashLog(const std::filesystem::path& folder = {});

} // namespace fo4mx::diagnostics
