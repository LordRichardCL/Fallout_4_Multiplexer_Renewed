#include "util/UpdateCheck.hpp"

#include "util/Json.hpp"

#include <cctype>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

namespace fo4mx::update {

std::string releasesPage()
{
    return std::string("https://github.com/") + kRepository + "/releases";
}

std::string Version::text() const
{
    std::string s = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
    if (hotfix)
        s += " hotfix " + std::to_string(hotfix);
    return s;
}

std::optional<Version> parseTag(std::string_view tag)
{
    size_t i = 0;
    if (i < tag.size() && (tag[i] == 'v' || tag[i] == 'V'))
        ++i;
    int parts[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k) {
        if (i >= tag.size() || !std::isdigit(static_cast<unsigned char>(tag[i])))
            return std::nullopt;
        int n = 0;
        while (i < tag.size() && std::isdigit(static_cast<unsigned char>(tag[i])) && n < 100000)
            n = n * 10 + (tag[i++] - '0');
        parts[k] = n;
        if (k < 2) {
            if (i >= tag.size() || tag[i] != '.')
                return std::nullopt;
            ++i;
        }
    }
    Version v{parts[0], parts[1], parts[2], 0};
    // "-alpha", "-hotfix2", "-alpha-hotfix2": only the hotfix number counts.
    const auto rest = tag.substr(i);
    if (const auto h = rest.find("hotfix"); h != std::string_view::npos) {
        size_t j = h + 6;
        int n = 0;
        while (j < rest.size() && std::isdigit(static_cast<unsigned char>(rest[j])) && n < 100000)
            n = n * 10 + (rest[j++] - '0');
        v.hotfix = n;
    }
    return v;
}

Version currentVersion()
{
    auto v = parseTag(FO4MX_VERSION).value_or(Version{});
    v.hotfix = FO4MX_HOTFIX;
    return v;
}

std::optional<Release> newestRelease(std::string_view releasesJson)
{
    const auto doc = json::Value::parse(releasesJson);
    if (!doc.isArray())
        throw std::runtime_error("GitHub's answer is not a list of releases");
    std::optional<Release> best;
    for (const auto& r : doc.asArray()) {
        if (!r.isObject() || r["draft"].asBool())
            continue;
        const auto tag = r["tag_name"].asString();
        const auto v = parseTag(tag);
        if (!v)
            continue;
        if (best && !(best->version < *v))
            continue;
        Release rel;
        rel.tag = tag;
        rel.name = r["name"].asString();
        rel.url = r["html_url"].asString();
        rel.published = r["published_at"].asString();
        rel.prerelease = r["prerelease"].asBool();
        rel.version = *v;
        best = std::move(rel);
    }
    return best;
}

Result compare(std::string_view releasesJson, const Version& current)
{
    Result res;
    res.current = current;
    try {
        res.latest = newestRelease(releasesJson);
        res.checked = true;
        if (res.latest && current < res.latest->version)
            res.newer = res.latest;
    } catch (const std::exception& e) {
        res.error = e.what();
    }
    return res;
}

#ifdef _WIN32
namespace {

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET v) : h(v) {}
    ~Handle()
    {
        if (h)
            WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

std::string lastError(const char* what)
{
    return std::string(what) + " failed (Windows error " + std::to_string(GetLastError()) + ")";
}

} // namespace
#endif

std::string fetchReleases(std::string& error)
{
#ifdef _WIN32
    const std::string agent = std::string("Fallout4MultiplexerRenewed/") + FO4MX_VERSION;
    const std::wstring wagent(agent.begin(), agent.end());
    Handle session(WinHttpOpen(wagent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) // before Windows 8.1: the system's proxy settings
        session.h = WinHttpOpen(wagent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        error = lastError("Opening a connection");
        return {};
    }
    WinHttpSetTimeouts(session.h, 5000, 5000, 8000, 8000);
    Handle connect(WinHttpConnect(session.h, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect.h) {
        error = lastError("Connecting to GitHub");
        return {};
    }
    const std::string path = std::string("/repos/") + kRepository + "/releases?per_page=20";
    const std::wstring wpath(path.begin(), path.end());
    Handle request(WinHttpOpenRequest(connect.h, L"GET", wpath.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.h) {
        error = lastError("Asking GitHub");
        return {};
    }
    const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
    if (!WinHttpSendRequest(request.h, headers, DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        error = lastError("Reaching GitHub");
        return {};
    }
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    std::string body;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.h, &avail)) {
            error = lastError("Reading GitHub's answer");
            return {};
        }
        if (avail == 0)
            break;
        std::string chunk(avail, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request.h, chunk.data(), avail, &read)) {
            error = lastError("Reading GitHub's answer");
            return {};
        }
        body.append(chunk.data(), read);
        if (body.size() > (8u << 20))
            break;
    }
    if (status != 200) {
        error = "GitHub answered with status " + std::to_string(status) +
                (status == 403 || status == 429 ? " (too many checks from this network: try again later)" : "");
        return {};
    }
    return body;
#else
    error = "The update check runs on Windows; see " + releasesPage();
    return {};
#endif
}

Result check()
{
    std::string error;
    const auto body = fetchReleases(error);
    if (body.empty()) {
        Result r;
        r.current = currentVersion();
        r.error = error.empty() ? "GitHub sent nothing back" : error;
        return r;
    }
    return compare(body, currentVersion());
}

} // namespace fo4mx::update
