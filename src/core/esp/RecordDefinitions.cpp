#include "esp/RecordDefinitions.hpp"
#include "esp/RecordDefinitionsBuild.hpp"

#include "util/Text.hpp"

#include <algorithm>
#include <string>
#include <vector>
#include <initializer_list>

// Field layouts for Fallout 4 1.10.163 (form version 131).
//
// These describe only what the compiler must know: where FormIDs and
// localised strings are. They were written from the community-documented
// record structures (xEdit / UESP). Every structured decoder validates the
// exact byte count it consumes; anything that does not fit is reported and
// scanned heuristically instead of being trusted. The Validation Engine also
// measures how many decoded FormIDs resolve against the real load order, so a
// wrong offset shows up as a "suspect definition" rather than silent damage.

namespace fo4mx {

bool RegionDef::startsWith(Signature s) const
{
    return std::find(start.begin(), start.end(), s) != start.end();
}

bool RegionDef::contains(Signature s) const
{
    return std::find(members.begin(), members.end(), s) != members.end() || s == end;
}

using namespace defbuild; // helpers and builders shared with RecordLayoutsPart*.cpp and RecordValues.cpp


const RecordDefinitions& RecordDefinitions::get(RuntimeProfile profile)
{
    static const RecordDefinitions oldGen = [] {
        RecordDefinitions d;
        buildOldGen(d);
        d.applyCatalogue(RecordCatalogue::get());
        buildValues(d);
        // After the value layer: it describes the gaps of partial structs with complete layouts, which
        // changes decoding, so cached work made without it is not reused.
        d.computeFingerprint();
        return d;
    }();
    static const RecordDefinitions nextGen = [] {
        // Next Gen changes several layouts (e.g. WEAP DAMA gains a curve
        // table). Until those are described, Next Gen shares the Old Gen
        // definitions and relies on size validation to catch differences.
        RecordDefinitions d;
        buildOldGen(d);
        d.profileName_ = "Fallout 4 Next Gen (experimental, Old Gen layouts)";
        d.applyCatalogue(RecordCatalogue::get());
        buildValues(d);
        d.computeFingerprint();
        return d;
    }();
    return profile == RuntimeProfile::NextGen ? nextGen : oldGen;
}

void RecordDefinitions::computeFingerprint()
{
    // Everything the definitions hold, as text: the parts every record type reads (the common subrecords and
    // assets, the condition functions), then each record type's own. A type's fingerprint is the shared part's
    // and its own; the whole fingerprint covers them all.
    auto addField = [](std::string& text, Signature sub, const FieldDef& f) {
        text += "|" + sub.str() + ":" + std::to_string(int(f.kind)) + "/" + std::to_string(int(f.merge)) + "/" +
                std::to_string(f.stride) + "+" + std::to_string(f.arrayStart) + "~" + std::to_string(f.skipCountAt) +
                "*" + std::to_string(f.skipStride) + "/" + std::to_string(f.requiredSize) + "/" + std::to_string(f.partial) +
                "/" + f.countSig.str() + std::to_string(f.countWidth) + "/" + f.companion.str();
        for (auto o : f.offsets)
            text += "," + std::to_string(o);
        for (auto [b, e] : f.plain)
            text += "~" + std::to_string(b) + "-" + std::to_string(e);
        // The value layer: shown in conflicts, and it describes the gaps of partial structs.
        text += "{" + f.label + "/" + std::to_string(f.valueStride) + "/" + std::to_string(f.valueSize) + "/" +
                std::to_string(f.valuesComplete);
        for (const auto& m : f.values) {
            text += ";" + m.name + ":" + std::to_string(int(m.type)) + "@" + std::to_string(m.offset) + "#" +
                    std::to_string(m.size);
            for (const auto& l : m.labels)
                text += "," + std::to_string(l.size()) + ":" + l;
        }
        text += "}";
    };
    auto sortedFields = [](const std::unordered_map<Signature, FieldDef>& m) {
        std::vector<std::pair<std::string, const FieldDef*>> v;
        for (const auto& [k, f] : m)
            v.emplace_back(k.str(), &f);
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return v;
    };
    std::string shared = profileName_;
    for (const auto& [k, f] : sortedFields(common_))
        addField(shared, Signature::fromString(k.c_str()), *f);
    std::vector<std::pair<std::string, int>> commonAssets;
    for (const auto& [k, role] : commonAssets_)
        commonAssets.emplace_back(k.str(), int(role));
    std::sort(commonAssets.begin(), commonAssets.end());
    for (const auto& [k, role] : commonAssets)
        shared += "@" + k + "=" + std::to_string(role);
    std::vector<std::pair<uint16_t, uint8_t>> params(conditionFormParams_.begin(), conditionFormParams_.end());
    std::sort(params.begin(), params.end());
    for (auto [fn, mask] : params)
        shared += "!" + std::to_string(fn) + "=" + std::to_string(mask);
    sharedFingerprint_ = fnv1a64(shared.data(), shared.size());

    // Each type: its definition and how it is handled (compiled, strategy, overrides only, name).
    std::vector<std::string> recs;
    for (const auto& [k, _] : records_)
        recs.push_back(k.str());
    for (const auto& [k, _] : names_)
        recs.push_back(k.str());
    std::sort(recs.begin(), recs.end());
    recs.erase(std::unique(recs.begin(), recs.end()), recs.end());
    typeFingerprints_.clear();
    std::string all = shared;
    for (const auto& r : recs) {
        const Signature sig = Signature::fromString(r.c_str());
        std::string text = "#" + r + "=" + recordName(sig) + (isCompilable(sig) ? "+" : "-") +
                           strategyName(strategy(sig)) + (overridesOnly(sig) ? "o" : "");
        if (auto it = records_.find(sig); it != records_.end()) {
            const auto& rd = it->second;
            text += (rd.layout ? "L" : "") + std::string("/") + rd.name;
            for (const auto& [k, f] : sortedFields(rd.fields))
                addField(text, Signature::fromString(k.c_str()), *f);
            std::vector<std::pair<std::string, int>> assets;
            for (const auto& [k, role] : rd.assets)
                assets.emplace_back(k.str(), int(role));
            std::sort(assets.begin(), assets.end());
            for (const auto& [k, role] : assets)
                text += "@" + k + "=" + std::to_string(role);
            for (const auto& reg : rd.regions) {
                text += "[" + reg.name + "]" + reg.end.str();
                for (auto s : reg.start)
                    text += "<" + s.str();
                for (auto s : reg.members)
                    text += ">" + s.str();
            }
        }
        typeFingerprints_[sig] = fnv1a64(text.data(), text.size(), sharedFingerprint_);
        all += text;
    }
    fingerprint_ = fnv1a64(all.data(), all.size());
}

uint64_t RecordDefinitions::typeFingerprint(Signature s) const
{
    auto it = typeFingerprints_.find(s);
    if (it != typeFingerprints_.end())
        return it->second;
    // A type the definitions do not know: only the shared part (and that it is unknown) decides how it decodes.
    return sharedFingerprint_ ^ (uint64_t(s.value) * 0x9E3779B97F4A7C15ULL) ^ 0x5EEDULL;
}

const RecordDef* RecordDefinitions::record(Signature s) const
{
    auto it = records_.find(s);
    return it == records_.end() ? nullptr : &it->second;
}

const FieldDef& RecordDefinitions::field(Signature rec, Signature sub) const
{
    static const FieldDef unknown{};
    if (auto r = record(rec)) {
        auto it = r->fields.find(sub);
        if (it != r->fields.end())
            return it->second;
    }
    auto it = common_.find(sub);
    return it == common_.end() ? unknown : it->second;
}

bool RecordDefinitions::isCompilable(Signature s) const
{
    auto r = record(s);
    return r && r->compilable;
}

std::string RecordDefinitions::recordName(Signature s) const
{
    if (auto e = catalogue_ ? catalogue_->find(s) : nullptr)
        return e->name;
    auto it = names_.find(s);
    return it == names_.end() ? s.str() : it->second;
}

void RecordDefinitions::applyCatalogue(const RecordCatalogue& catalogue)
{
    catalogue_ = &catalogue;
    strategyWithoutLayout_.clear();
    compilable_.clear();
    std::vector<Signature> sigs;
    for (const auto& [s, _] : records_)
        sigs.push_back(s);
    std::sort(sigs.begin(), sigs.end());
    for (Signature s : sigs) {
        auto& rd = records_[s];
        auto e = catalogue.find(s);
        // Only types the plugin writer can place compile: top-level types, and cells, worldspaces and
        // placed references as overrides only (written with their cell). Dialogue never compiles.
        rd.compilable = rd.layout && e && e->writable() &&
                        (e->strategy == MergeStrategy::Specialised || e->strategy == MergeStrategy::Winner);
        if (rd.compilable)
            compilable_.push_back(s);
    }
    for (const auto& e : catalogue.entries())
        if (e.strategy != MergeStrategy::Preserve && !hasLayout(e.sig))
            strategyWithoutLayout_.push_back(e.sig);
}

bool RecordDefinitions::hasLayout(Signature s) const
{
    auto r = record(s);
    return r && r->layout;
}

MergeStrategy RecordDefinitions::strategy(Signature s) const
{
    auto e = catalogue().find(s);
    if (!e || !hasLayout(s))
        return MergeStrategy::Preserve;
    // A described type that cannot be written is analysed and checked, never compiled.
    if (!e->writable() && e->strategy != MergeStrategy::Preserve)
        return MergeStrategy::Candidate;
    return e->strategy;
}

bool RecordDefinitions::overridesOnly(Signature s) const
{
    auto e = catalogue().find(s);
    return e && e->overridesOnly;
}

std::string RecordDefinitions::supportSummary(Signature s) const
{
    auto e = catalogue_ ? catalogue_->find(s) : nullptr;
    if (!e)
        return "Unknown record type: not part of Fallout 4";
    switch (strategy(s)) {
    case MergeStrategy::Specialised: return "Compiled: described field by field";
    case MergeStrategy::Winner:
        return e->overridesOnly ? "Compiled: overrides only (new records keep their plugin), winning version taken whole"
                                : "Compiled: winning version taken whole (fields not merged)";
    case MergeStrategy::Candidate:
        if (!e->writable())
            return "Described (analysed and checked); not compiled: stored inside cells, worldspaces or dialogue "
                   "topics, which the app does not write";
        return std::string("Candidate: described, waiting for the definition check on a real load order (not compiled "
                           "yet") + (e->overridesOnly ? "; overrides only once enabled)" : ")");
    case MergeStrategy::Preserve: break;
    }
    switch (e->placement) {
    case RecordPlacement::Header: return "File header";
    case RecordPlacement::TopWithChildren: return "Preserved: owns child groups (stays in its plugin)";
    case RecordPlacement::Cell:
    case RecordPlacement::CellChild: return "Preserved: placed in cells (stays in its plugin)";
    case RecordPlacement::TopicChild:
    case RecordPlacement::QuestChild: return "Preserved: dialogue (stays in its plugin)";
    case RecordPlacement::Top: break;
    }
    if (e->strategy != MergeStrategy::Preserve)
        return std::string("Preserved: marked ") + strategyName(e->strategy) + " but has no layout";
    return "Preserved: not described yet (stays in its plugin)";
}

AssetRole RecordDefinitions::assetRole(Signature rec, Signature sub) const
{
    if (auto r = record(rec)) {
        auto it = r->assets.find(sub);
        if (it != r->assets.end())
            return it->second;
    }
    auto it = commonAssets_.find(sub);
    return it == commonAssets_.end() ? AssetRole::None : it->second;
}

const char* assetRoleName(AssetRole r)
{
    switch (r) {
    case AssetRole::None: return "";
    case AssetRole::Mesh: return "Mesh";
    case AssetRole::Texture: return "Texture";
    case AssetRole::Material: return "Material";
    case AssetRole::Sound: return "Sound";
    case AssetRole::Icon: return "Icon";
    }
    return "";
}

const char* assetRoot(AssetRole r)
{
    switch (r) {
    case AssetRole::None: return "";
    case AssetRole::Mesh: return "meshes\\";
    case AssetRole::Texture:
    case AssetRole::Icon: return "textures\\";
    case AssetRole::Material: return "materials\\";
    case AssetRole::Sound: return "sound\\";
    }
    return "";
}

uint8_t RecordDefinitions::conditionParam(uint16_t function, int param) const
{
    auto it = conditionFormParams_.find(function);
    if (it == conditionFormParams_.end())
        return 0;
    return param == 1 ? (it->second & 0x0F) : (it->second >> 4);
}

bool RecordDefinitions::conditionFunctionKnown(uint16_t function) const
{
    return conditionFormParams_.count(function) != 0;
}

uint16_t valueMemberSize(const ValueMember& m)
{
    switch (m.type) {
    case ValueType::Bytes: return m.size;
    case ValueType::U8:
    case ValueType::I8:
    case ValueType::Flags8:
    case ValueType::Enum8: return 1;
    case ValueType::U16:
    case ValueType::I16:
    case ValueType::Flags16: return 2;
    default: return 4;
    }
}

} // namespace fo4mx
