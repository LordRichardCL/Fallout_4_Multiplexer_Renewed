#include "engine/DiskSpace.hpp"

#include "util/Text.hpp"

#include <cstdio>
#include <map>

namespace fo4mx {

namespace {

std::filesystem::path existingParent(std::filesystem::path p)
{
    std::error_code ec;
    p = std::filesystem::absolute(p, ec);
    while (!p.empty() && !std::filesystem::exists(p, ec)) {
        if (p == p.parent_path())
            break;
        p = p.parent_path();
    }
    return p;
}

} // namespace

uint64_t folderSize(const std::filesystem::path& folder)
{
    uint64_t total = 0;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec))
            total += it->file_size(ec);
    return total;
}

std::string assessDiskSpace(const std::vector<DiskNeed>& needs,
                            const std::function<std::filesystem::space_info(const std::filesystem::path&)>& spaceOf)
{
    struct Drive {
        std::string name;
        uint64_t available = 0;
        uint64_t need = 0;
        std::vector<std::string> what;
    };
    std::map<std::string, Drive> drives;
    for (const auto& n : needs) {
        if (n.where.empty() || n.bytes == 0)
            continue;
        const auto at = existingParent(n.where);
        std::error_code ec;
        const auto info = spaceOf ? spaceOf(at) : std::filesystem::space(at, ec);
        if (ec || info.capacity == 0)
            continue;
        // The drive: its letter on Windows; elsewhere the size and free space tell drives apart well enough.
        const std::string root = pathToUtf8(at.root_name());
        const std::string key = !root.empty() ? toLower(root)
                                              : std::to_string(info.capacity) + "/" + std::to_string(info.available);
        auto& d = drives[key];
        d.name = !root.empty() ? "Drive " + root : "The drive holding " + pathToUtf8(at);
        d.available = info.available;
        d.need += n.bytes;
        d.what.push_back(n.what + " (" + formatBytes(n.bytes) + ")");
    }
    std::string out;
    for (const auto& [key, d] : drives) {
        if (d.available >= d.need)
            continue;
        if (!out.empty())
            out += "\n\n";
        out += d.name + " has " + formatBytes(d.available) + " free; this needs about " + formatBytes(d.need) +
               " there: " + join(d.what, ", ") + ".";
    }
    return out;
}

} // namespace fo4mx
