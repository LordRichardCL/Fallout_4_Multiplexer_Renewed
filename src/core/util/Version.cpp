#include "util/Version.hpp"

namespace fo4mx {

std::string versionString()
{
    std::string v = std::string(FO4MX_VERSION) + " alpha";
    if (FO4MX_HOTFIX)
        v += ", hotfix " + std::to_string(FO4MX_HOTFIX);
    return v + " (commit " + buildCommit() + ")";
}

} // namespace fo4mx
