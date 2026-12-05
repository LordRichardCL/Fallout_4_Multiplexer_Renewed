#include "engine/Decisions.hpp"

#include "util/Json.hpp"

#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace fo4mx {

namespace {

// An object ID: the record's number within its defining plugin, without a load order index (6 digits).
std::string hex6(uint32_t v)
{
    char b[12];
    std::snprintf(b, sizeof(b), "%06X", v & 0xFFFFFFu);
    return b;
}

} // namespace

std::string DecisionsFile::toJson() const
{
    json::Value root;
    root.set("format", kFormat);
    root.set("app", app);
    json::Value res{json::Array{}};
    for (const auto& r : resolutions) {
        json::Value v;
        v.set("plugin", r.origin);
        v.set("objectId", hex6(r.objectId));
        v.set("winner", r.winner);
        res.push(v);
    }
    root.set("resolutions", res);
    json::Value plan{json::Array{}};
    for (const auto& [key, action] : this->plan.choices) {
        const auto bar = key.rfind('|');
        json::Value v;
        v.set("record", key.substr(0, bar));
        v.set("change", key.substr(bar + 1));
        v.set("action", action == PlanAction::CarryForward ? "carry" : "keep");
        plan.push(v);
    }
    root.set("plan", plan);
    json::Value excluded{json::Array{}};
    for (const auto& p : excludedPlugins)
        excluded.push(p);
    root.set("excludedPlugins", excluded);
    return root.dump() + "\n";
}

DecisionsFile DecisionsFile::fromJson(std::string_view text)
{
    const auto root = json::Value::parse(text);
    if (!root.isObject() || !root["resolutions"].isArray())
        throw std::runtime_error(std::string("not a ") + kFile + " (no list of resolutions)");
    const int format = static_cast<int>(root["format"].asNumber());
    if (format != kFormat)
        throw std::runtime_error(std::string(kFile) + " has format " + std::to_string(format) + ", this app reads " +
                                 std::to_string(kFormat));
    DecisionsFile d;
    d.app = root["app"].asString();
    for (const auto& v : root["resolutions"].asArray()) {
        ResolutionChoice r;
        r.origin = v["plugin"].asString();
        r.winner = v["winner"].asString();
        const std::string id = v["objectId"].asString();
        char* end = nullptr;
        const unsigned long n = std::strtoul(id.c_str(), &end, 16);
        if (r.origin.empty() || r.winner.empty() || id.empty() || !end || *end || n > 0xFFFFFFul)
            throw std::runtime_error("a resolution is incomplete or its object ID is not a hexadecimal object ID of at most 6 digits "
                                     "(leading zeros allowed, no load order index): " +
                                     r.origin + " " + id + " -> " + r.winner);
        r.objectId = static_cast<uint32_t>(n);
        d.resolutions.push_back(std::move(r));
    }
    if (root["plan"].isArray())
        for (const auto& v : root["plan"].asArray()) {
            const std::string rec = v["record"].asString(), change = v["change"].asString(), action = v["action"].asString();
            if (rec.empty() || change.empty() || (action != "carry" && action != "keep"))
                throw std::runtime_error("a patch plan choice is incomplete: " + rec + " " + change + " " + action);
            d.plan.choices[rec + "|" + change] = action == "carry" ? PlanAction::CarryForward : PlanAction::KeepWinner;
        }
    if (root["excludedPlugins"].isArray())
        for (const auto& v : root["excludedPlugins"].asArray())
            if (v.isString())
                d.excludedPlugins.push_back(v.asString());
    return d;
}

std::string DecisionsImport::summary() const
{
    auto part = [](size_t added, size_t changed, size_t same, const char* what) {
        return std::to_string(added) + " new, " + std::to_string(changed) + " changed and " + std::to_string(same) +
               " already set " + what;
    };
    std::string s = part(resolutionsAdded, resolutionsChanged, resolutionsSame, "conflict winner choice(s)") + "; " +
                    part(planAdded, planChanged, planSame, "patch plan choice(s)") + ".";
    if (!unknownPlugins.empty()) {
        s += " Kept but not in this load order: ";
        for (size_t i = 0; i < unknownPlugins.size(); ++i)
            s += (i ? ", " : "") + unknownPlugins[i];
        s += " (they apply when those plugins are there).";
    }
    return s;
}

} // namespace fo4mx
