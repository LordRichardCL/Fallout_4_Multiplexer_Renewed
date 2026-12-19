#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace fo4mx::update {

// Is there a newer release? The app asks GitHub for the project's releases (no account, nothing about the
// user is sent: only the app's name and version as the user agent) and compares their tags with its own.

inline constexpr const char* kRepository = "LordRichardCL/Fallout_4_Multiplexer_Renewed";
std::string releasesPage(); // https://github.com/<repository>/releases

struct Version {
    int major = 0, minor = 0, patch = 0, hotfix = 0;
    auto operator<=>(const Version&) const = default;
    std::string text() const; // "0.5.3", "0.5.3 hotfix 2"
};
// "v0.5.3-alpha", "v0.5.3-alpha-hotfix2", "0.5.3": nullopt when the tag is not a version.
std::optional<Version> parseTag(std::string_view tag);
Version currentVersion(); // this program's version and hotfix number

struct Release {
    std::string tag, name, url, published; // url: the release's page
    Version version;
    bool prerelease = false;
};

// The newest published (not draft) release in GitHub's releases list (JSON). Throws on text that is not JSON.
std::optional<Release> newestRelease(std::string_view releasesJson);

struct Result {
    bool checked = false;  // GitHub answered with a list
    std::string error;     // why not
    std::optional<Release> newer; // a release newer than `current`
    std::optional<Release> latest;
    Version current;
};
Result compare(std::string_view releasesJson, const Version& current);

// Downloads the releases list (Windows: WinHTTP). Empty with `error` set when it cannot (no connection, or
// another system: the check is made only on Windows).
std::string fetchReleases(std::string& error);

// Fetch and compare in one call: runs for a few seconds at most; call it off the GUI thread.
Result check();

} // namespace fo4mx::update
