#pragma once

#include <ctime>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace fo4mx {

// A support bundle: one zip with what it takes to look into a problem with a build, ready to send. It holds
// the latest export's notes, reports and build records (FormID map, redirected copies, previs and relinked
// copies), the app's logs, the load order files, the newest crash log with its reading against the build,
// the newest Diagnostic Recorder session, and the settings. Never plugins, archives or other mod files.
// Personal details are taken out of every text file: the home folder and the user name become "<user>".
struct SupportBundleInputs {
    std::filesystem::path packageRoot;   // the latest export ("Multiplexer Output DDMMYY HHMMSS"), if any
    std::filesystem::path reportDirectory;
    // Reports of a compilation that stopped on blocking errors (Pipeline::stoppedReportsDirectory), if any:
    // newer than the export's, they go under "reports/stopped build/".
    std::filesystem::path stoppedReportDirectory;
    std::vector<std::filesystem::path> logs;        // app logs
    std::vector<std::filesystem::path> loadOrder;   // plugins.txt, loadorder.txt, modlist.txt
    std::filesystem::path crashLog;                 // newest Buffout 4 log, if any
    std::string crashReading;                       // its reading against the build
    std::filesystem::path recorderSession;          // newest Diagnostic Recorder log, if any
    std::vector<std::pair<std::string, std::string>> settings; // shown as "key = value"
    std::vector<std::string> redact;                // more text to take out (besides home folder and user)
    // More files to include (source, path in the zip), such as Papyrus.0.log; text files are redacted.
    std::vector<std::pair<std::filesystem::path, std::string>> extraFiles;
    // Readings written as text files (path in the zip, text): Papyrus reading, save check, build comparison...
    std::vector<std::pair<std::string, std::string>> readings;
    // Logs and reports keep their last this many bytes; the build's own records (FormID map, build record)
    // are always included whole.
    uint64_t maxLogBytes = 20ull << 20;
    // The latest compilation in the app (0: none this session), and whether it stopped on blocking errors (and
    // so was not exported). Reports written before it describe an earlier build: the README says so.
    std::time_t latestCompile = 0;
    bool latestCompileBlocked = false;
};

struct SupportBundleResult {
    std::filesystem::path zip;
    std::vector<std::string> included; // paths inside the zip
    std::vector<std::string> missing;  // what was asked for but not found (for the summary)
    std::vector<std::string> clipped;  // included with only their end (long logs) or start (long reports)
    std::vector<std::string> stale;    // reports written before the latest compilation
};

SupportBundleResult writeSupportBundle(const SupportBundleInputs& inputs, const std::filesystem::path& zip);

// Takes personal details out of text: each of `secrets` (and its forward-slash spelling) becomes "<user>".
std::string redactText(std::string text, const std::vector<std::string>& secrets);
// The home folder and user name of this account (for redactText).
std::vector<std::string> personalDetails();

} // namespace fo4mx
