#include "engine/SlotUsage.hpp"

#include "engine/CompilationEngine.hpp"
#include "engine/MediumPlugins.hpp"
#include "engine/Session.hpp"

namespace fo4mx {

namespace {

void count(SlotUsage& u, const PluginInfo& p)
{
    ++(p.isLight() ? u.light : p.medium ? u.medium : u.full);
}

} // namespace

std::string SlotUsage::text() const
{
    return std::to_string(full) + " of " + std::to_string(fullLimit()) + " full plugins" +
           (medium ? ", " + std::to_string(medium) + " of " + std::to_string(kMediumLimit) + " medium plugins" : std::string()) +
           " and " + std::to_string(light) + " of 4,096 light plugins";
}

SlotUsage slotsNow(const Session& session)
{
    SlotUsage u;
    for (auto pi : session.loadOrder)
        count(u, session.plugins[pi]);
    return u;
}

SlotUsage slotsAfter(const Session& session, const CompiledOutput& c)
{
    SlotUsage u;
    for (auto pi : session.loadOrder) {
        const auto& p = session.plugins[pi];
        if (p.generated || c.isCompiled(pi))
            continue;
        count(u, p);
    }
    for (const auto& op : c.outputs)
        if (!op.records.empty() || op.newRecords || op.overrides) // a build reopened from its export keeps counts
            ++(op.light ? u.light : u.full);
    u.light += c.archiveLoaders.size(); // ESL-flagged loaders (placeholders among them)
    return u;
}

} // namespace fo4mx
