#include "diagnostics/DiagHelpers.hpp"

#include "diagnostics/LoadMonitorLog.hpp"
#include "diagnostics/RecorderPackage.hpp"
#include "util/Text.hpp"
#include "util/Zip.hpp"

#include <fstream>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

std::string diagHelpersInstructions(bool recorder, bool monitor)
{
    std::string s = "Multiplexer DiagHelpers (optional)\n"
                    "==================================\n"
                    "\n"
                    "Optional F4SE plugins that help find out what went wrong in the game. They change no plugin, save\n"
                    "or game data. This package holds:\n";
    if (recorder)
        s += "  - the Diagnostic Recorder (MultiplexerDiagnosticRecorder.dll): records what happened in a session\n"
             "    (versions, start-up, loads and saves, the active plugins, which F4SE plugins loaded), read on the\n"
             "    app's Diagnostics page. Its logs: Documents\\My Games\\Fallout4\\F4SE\\MultiplexerDiagnosticRecorder\\.\n";
    if (monitor)
        s += "  - the Load Monitor (MultiplexerLoadMonitor.dll and its .ini): shows what the game is loading and logs\n"
             "    where loading goes quiet, with how long each load took. Its log:\n"
             "    Documents\\My Games\\Fallout4\\F4SE\\MultiplexerLoadMonitor.log (Diagnostics > Read Load Monitor Log).\n"
             "    Remove any older edition first (MultiplexerLoadMonitorExclusiveFS.dll, MultiplexerLoadMonitorMemory.dll,\n"
             "    MultiplexerLoadMonitorMemoryExclusiveFS.dll): one of them would run instead.\n";
    s += "\n"
         "The F4SE archive loader is not here: it is part of the build (Multiplexer Output).\n"
         "\n"
         "Requirements\n"
         "------------\n"
         "F4SE: 0.6.23 for Fallout 4 1.10.163 (Old Gen) or 0.7.x for Next Gen. Start the game through F4SE\n"
         "(f4se_loader.exe, or your mod manager's F4SE entry).\n"
         "\n"
         "Install (one mod)\n"
         "-----------------\n"
         "Vortex:   drag \"Multiplexer DiagHelpers.zip\" onto the Mods page (or let Apply to Game copy it to the\n"
         "          downloads folder), then enable and deploy it.\n"
         "MO2:      Install a new mod from archive and pick \"Multiplexer DiagHelpers.zip\"; enable it.\n"
         "Manually: copy the files in Data\\F4SE\\Plugins into <Fallout 4 folder>\\Data\\F4SE\\Plugins\\. F4SE reads\n"
         "          plugins from that folder only.\n"
         "\n"
         "If you installed \"Multiplexer Diagnostic Recorder\" or \"Multiplexer Load Monitor\" as their own mods\n"
         "before, remove those mods: this one replaces them.\n"
         "\n"
         "Uninstall\n"
         "---------\n"
         "Disable or remove the mod, or delete its DLLs from Data\\F4SE\\Plugins.\n";
    return s;
}

void removeOldHelperPackages(const fs::path& root)
{
    removeRecorderPackage(root);
    removeLoadMonitorPackage(root);
}

void removeDiagHelpersPackage(const fs::path& root)
{
    removeOldHelperPackages(root);
    const fs::path folder = root / kDiagHelpersFolderName;
    const fs::path plugins = folder / "Data" / "F4SE" / "Plugins";
    std::error_code ec;
    for (const char* f : {kRecorderDllName, kLoadMonitorDll, kLoadMonitorIni})
        fs::remove(plugins / f, ec);
    fs::remove(folder / kDiagHelpersZipName, ec);
    fs::remove(folder / kDiagHelpersInstructionsName, ec);
    for (const fs::path& f : {plugins, folder / "Data" / "F4SE", folder / "Data", folder})
        if (fs::is_directory(f, ec) && fs::is_empty(f, ec))
            fs::remove(f, ec);
}

DiagHelpersPackage writeDiagHelpersPackage(const fs::path& recorderDll, const fs::path& monitorDll,
                                           const fs::path& monitorIni, const fs::path& root)
{
    DiagHelpersPackage p;
    removeDiagHelpersPackage(root); // afresh: a helper no longer asked for goes, and the earlier separate packages
    std::error_code ec;
    const bool wantRecorder = !recorderDll.empty();
    const bool wantMonitor = !monitorDll.empty();
    if (wantRecorder && !fs::is_regular_file(recorderDll, ec))
        p.recorderProblem = std::string(kRecorderDllName) + " was not found next to the application (" +
                            pathToUtf8(recorderDll) + "); it is part of the Windows release";
    if (wantMonitor && !fs::is_regular_file(monitorDll, ec))
        p.monitorProblem = std::string(kLoadMonitorDll) + " was not found next to the application (" +
                           pathToUtf8(monitorDll) + "); it is part of the Windows release";
    const bool recorder = wantRecorder && p.recorderProblem.empty();
    const bool monitor = wantMonitor && p.monitorProblem.empty();
    if (!recorder && !monitor)
        return p;
    p.folder = root / kDiagHelpersFolderName;
    const fs::path plugins = p.folder / "Data" / "F4SE" / "Plugins";
    auto fail = [&](const std::string& why) {
        if (recorder)
            p.recorderProblem = why;
        if (monitor)
            p.monitorProblem = why;
        return p;
    };
    fs::create_directories(plugins, ec);
    if (ec)
        return fail("could not create " + pathToUtf8(plugins) + ": " + ec.message());
    if (recorder) {
        fs::copy_file(recorderDll, plugins / kRecorderDllName, fs::copy_options::overwrite_existing, ec);
        if (ec)
            return fail(std::string("could not copy ") + kRecorderDllName + ": " + ec.message());
    }
    if (monitor) {
        fs::copy_file(monitorDll, plugins / kLoadMonitorDll, fs::copy_options::overwrite_existing, ec);
        if (ec)
            return fail(std::string("could not copy ") + kLoadMonitorDll + ": " + ec.message());
        if (!monitorIni.empty() && fs::is_regular_file(monitorIni, ec))
            fs::copy_file(monitorIni, plugins / kLoadMonitorIni, fs::copy_options::overwrite_existing, ec);
    }
    p.instructions = p.folder / kDiagHelpersInstructionsName;
    {
        std::ofstream out(p.instructions, std::ios::binary | std::ios::trunc);
        out << diagHelpersInstructions(recorder, monitor);
    }
    p.zip = p.folder / kDiagHelpersZipName;
    try {
        writeZip(p.zip, p.folder / "Data", "Data/");
    } catch (const std::exception& e) {
        return fail(std::string("could not write the zip: ") + e.what());
    }
    p.written = true;
    p.recorder = recorder;
    p.monitor = monitor;
    return p;
}

} // namespace fo4mx::diagnostics
