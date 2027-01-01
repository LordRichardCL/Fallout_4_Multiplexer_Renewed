#include "engine/ValidationEngine.hpp"

#include "engine/Diagnosis.hpp"
#include "engine/MediumPlugins.hpp"
#include "engine/Normalizer.hpp"
#include "engine/ParallelFor.hpp"
#include "engine/SlotUsage.hpp"
#include "esp/LayoutCheck.hpp"
#include "esp/PluginFile.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <map>
#include <mutex>
#include <unordered_map>
#include <set>
#include <unordered_set>

#include <spdlog/spdlog.h>

namespace fo4mx {

void ValidationReport::fail(Severity s, std::string category, std::string message, std::string plugin,
                            std::string formId)
{
    checks++;
    if (s == Severity::Error)
        errors++;
    else if (s == Severity::Warning)
        warnings++;
    else
        passed++; // informational findings do not fail a check
    issues.push_back({s, std::move(category), tidyPlurals(std::move(message)), std::move(plugin), std::move(formId),
                      context});
}

std::string ValidationReport::blockingSummary(size_t max) const
{
    std::string out = "Validation found " + std::to_string(errors) + " critical error" + (errors == 1 ? "" : "s") +
                      ", so the build stopped before export:";
    size_t shown = 0, listed = 0;
    for (const auto& is : issues) {
        if (is.severity != Severity::Error)
            continue;
        ++listed;
        if (shown >= max)
            continue;
        ++shown;
        std::string where = is.plugin;
        if (!is.formId.empty())
            where += (where.empty() ? "" : " ") + is.formId;
        std::string message = is.message;
        if (message.size() > 400)
            message = message.substr(0, 397) + "...";
        out += "\n- " + is.category + (where.empty() ? "" : " (" + where + ")") + ": " + message;
    }
    if (listed > shown)
        out += "\n...and " + std::to_string(listed - shown) + " more.";
    out += "\nThe Validation Centre lists every one, with its likely cause.";
    return out;
}

void ValidationReport::fillCauses()
{
    for (auto& is : issues)
        if (is.cause.empty())
            is.cause = diagnosis::forCategory(is.category, is.message);
}

void ValidationReport::merge(const ValidationReport& o)
{
    checks += o.checks;
    passed += o.passed;
    warnings += o.warnings;
    errors += o.errors;
    issues.insert(issues.end(), o.issues.begin(), o.issues.end());
}

ValidationReport ValidationEngine::validate(const Session& session, const CompiledOutput& c, ProgressSink& progress)
{
    progress.stage("Validate");
    ValidationReport v;

    for (const auto& is : c.issues) {
        std::string fid = is.form.valid() ? session.loadOrderFormId(is.form) : std::string();
        // Findings about a generated record carry it, so automatic isolation can act on them.
        v.context = c.indexByKey.count(is.form) ? is.form : FormKey{};
        v.fail(is.severity, is.category, is.message, is.plugin, fid);
        v.issues.back().cause = is.cause;
    }
    v.context = FormKey{};

    // Every record of every compiled plugin must be accounted for.
    std::set<FormKey> emittedKeys;
    for (const auto& e : c.records)
        emittedKeys.insert(e.key);
    for (const auto& g : session.groups) {
        auto inst = session.instances(g);
        const auto& first = inst[0];
        if (!first.key.valid() || !c.isCompiled(first.key.origin))
            continue;
        if (emittedKeys.count(first.key) || (session.records[g.end - 1].flags & RecordFlags::Deleted))
            v.pass();
        else
            v.fail(Severity::Error, "Orphaned Records",
                   session.formLabel(first.key) + " from a compiled plugin is missing from the output",
                   session.pluginName(first.key.origin), session.loadOrderFormId(first.key));
    }

    // Load order slots after switching over: Fallout 4 loads at most 254 full (not ESL-flagged)
    // plugins; the plugins that stay and every output that is not ESL-flagged share them. Medium plugins
    // (MediumMasters.dll) take none of them, but together they need the last one.
    {
        size_t full = 0, outputsFull = 0;
        SlotUsage after;
        for (auto pi : session.loadOrder) {
            const auto& p = session.plugins[pi];
            if (p.active && !p.isLight() && !c.isCompiled(pi)) // an archive loader is ESL-flagged
                ++(p.medium ? after.medium : full);
        }
        for (const auto& op : c.outputs)
            if (!op.records.empty() && !op.light)
                ++outputsFull;
        const size_t total = full + outputsFull;
        const std::string counts = std::to_string(total) + " full plugins after switching over (" +
                                   std::to_string(full) + " that stay, " + std::to_string(outputsFull) +
                                   " outputs); Fallout 4 loads at most " + std::to_string(after.fullLimit()) +
                                   (after.medium ? " beside " + std::to_string(after.medium) + " medium plugin" +
                                                       (after.medium == 1 ? "" : "s")
                                                 : std::string());
        if (total > after.fullLimit())
            v.fail(Severity::Error, "Load Order", counts + ". Lower the number of output plugins, or ESL-flag "
                                                  "some plugins that stay");
        else if (total > 240)
            v.fail(Severity::Warning, "Load Order", counts + ": little room is left");
        else
            v.pass();
        if (const auto text = mediumWarning(session); !text.empty())
            v.fail(Severity::Warning, "Load Order", text);
    }

    // Output plugins: masters and their order.
    std::set<std::string> loadedNames;
    for (auto pi : session.loadOrder)
        loadedNames.insert(session.plugins[pi].key);
    for (const auto& op : c.outputs) {
        if (op.records.empty())
            continue;
        if (op.masterNames.size() <= 254)
            v.pass();
        else
            v.fail(Severity::Error, "Missing Masters", op.name + " has more than 254 masters", op.name);
        for (auto pi : op.retainedMasters) {
            if (c.isCompiled(pi))
                v.fail(Severity::Error, "Missing Masters",
                       op.name + " depends on " + session.pluginName(pi) + ", which is disabled after compilation",
                       op.name);
            else if (!loadedNames.count(session.plugins[pi].key))
                v.fail(Severity::Error, "Missing Masters", op.name + " depends on inactive " + session.pluginName(pi),
                       op.name);
            else
                v.pass();
        }
        for (int o : op.outputMasters) {
            if (o < op.index && !c.outputs[static_cast<size_t>(o)].records.empty())
                v.pass();
            else
                v.fail(Severity::Error, "Circular Dependencies",
                       op.name + " requires " + c.outputName(o) + ", which does not load before it", op.name);
        }
        if (op.light) {
            for (auto r : op.records) {
                const auto& e = c.records[r];
                if (!e.isNew)
                    continue;
                if (e.objectId >= kFirstObjectId && e.objectId <= kLightPluginMaxObjectId)
                    v.pass();
                else
                    v.fail(Severity::Error, "Broken FormIDs", "Light plugin FormID out of range in " + op.name,
                           op.name, formatFormId(e.rawFormId));
            }
        }
    }

    // Records: identity, references.
    std::set<std::pair<int, uint32_t>> seenNew;
    std::set<FormKey> seenOverride;
    std::map<std::pair<Signature, Signature>, std::pair<uint64_t, uint64_t>> slotStats; // resolved / total
    size_t n = 0;
    for (const auto& op : c.outputs) {
        for (size_t ri = 0; ri < op.records.size(); ++ri) {
            const auto& e = c.records[op.records[ri]];
            v.context = e.madeFor.valid() ? e.madeFor : e.key; // a sub-list made here: the list it is for
            const std::string fid = formatFormId(e.rawFormId);
            const std::string label = e.madeFor.valid() ? e.editorId + " (a sub-list of " + session.formLabel(e.madeFor) + ")"
                                                        : session.formLabel(e.key);
            if ((++n & 0xFFF) == 0)
                progress.progress(n, c.records.size(), "validating records");

            if (e.isNew) {
                if (seenNew.insert({op.index, e.objectId}).second)
                    v.pass();
                else
                    v.fail(Severity::Error, "Duplicate IDs", "Duplicate FormID " + fid + " in " + op.name, op.name, fid);
            } else {
                if (seenOverride.insert(e.key).second)
                    v.pass();
                else
                    v.fail(Severity::Error, "Duplicate IDs", label + " is overridden by more than one output plugin",
                           op.name, fid);
            }
            uint32_t selfIndex = static_cast<uint32_t>(op.masterNames.size());
            if (masterIndexOf(e.rawFormId) <= selfIndex && (e.isNew == (masterIndexOf(e.rawFormId) == selfIndex)))
                v.pass();
            else
                v.fail(Severity::Error, "Broken FormIDs", label + " has an invalid FormID " + fid, op.name, fid);

            // Decoding notes are about the source record. A FormID past a source's master list names
            // that plugin itself (as in xEdit); the note names the plugin that stores it (any version of
            // the record, not only the winner). The output writes the resolved record through its own
            // master list, so it is Info; a record that does not exist is reported under Broken in Source.
            for (const auto& is : e.issues) {
                const bool badMaster = is.message.find("past its master list") != std::string::npos;
                const std::string source = e.winner != kInvalidPlugin ? session.pluginName(e.winner) : op.name;
                if (badMaster)
                    v.fail(Severity::Info, "Record Decoding",
                           label + " " + is.sub.str() + ": " + is.message +
                               (is.message.find("that record exists") != std::string::npos
                                    ? "; " + op.name + " points to that record"
                                    : std::string()),
                           source, fid);
                else
                    v.fail(is.severity == Severity::Error ? Severity::Error : is.severity, "Record Decoding",
                           label + " " + is.sub.str() + ": " + is.message + " (from " + source + ")", source, fid);
            }

            for (const auto& f : e.fields.fields) {
                auto checkSub = [&](const NormSub& s) {
                    for (const auto& [off, k] : s.refs) {
                        auto& stat = slotStats[{e.sig, s.sig}];
                        if (k.valid() || k.objectId)
                            stat.second++; // empty (null) slots say nothing about the layout
                        if (!k.valid()) {
                            if (k.objectId)
                                v.fail(Severity::Error, "Missing References",
                                       label + " " + s.sig.str() + " has an unresolvable FormID", op.name, fid);
                            else
                                v.pass();
                            continue;
                        }
                        bool exists = session.exists(k) || c.indexByKey.count(k); // the latter: a sub-list made here
                        if (exists)
                            stat.first++;
                        bool ok = true;
                        uint32_t raw = c.translate(session, k, op.index, &ok);
                        if (!ok)
                            v.fail(Severity::Error, "Missing References",
                                   label + " " + s.sig.str() + " cannot reach " + session.formLabel(k), op.name, fid);
                        else if (masterIndexOf(raw) > selfIndex)
                            v.fail(Severity::Error, "Broken FormIDs", label + " writes an out-of-range FormID",
                                   op.name, fid);
                        else if (!exists && !c.isCompiled(k.origin)) {
                            v.fail(Severity::Warning, "Missing References",
                                   label + " " + s.sig.str() + " references " + formatFormId(k.objectId) + " in " +
                                       session.pluginName(k.origin) + ", which does not exist (also broken in the source)",
                                   op.name, fid);
                            v.issues.back().cause = diagnosis::missingReference(session, e.winner, k);
                        }
                        else
                            v.pass();
                    }
                    // Undescribed bytes are written exactly as their source plugin wrote them. They are
                    // safe to move only when they mean the same in the output whatever they hold: every
                    // 4-byte window (at any offset) is zero, or its load order index names the same
                    // plugin, not compiled, in the source's master list and the output's. That is a
                    // proof, not a guess about which values are FormIDs; anything else is blocking.
                    for (const auto& [b, en] : s.opaque) {
                        if (en < b + 4)
                            continue;
                        std::string why;
                        if (s.origin == kInvalidPlugin || s.origin >= session.plugins.size()) {
                            why = "its elements come from several plugins, whose master lists differ";
                        } else {
                            const auto& src = session.plugins[s.origin];
                            for (uint32_t o = b; o + 4 <= en && o + 4 <= s.bytes.size(); ++o) {
                                // A described FormID slot inside the span is rewritten as described.
                                bool described = false;
                                for (const auto& [ro, rk] : s.refs)
                                    described |= o < ro + 4 && ro < o + 4;
                                if (described)
                                    continue;
                                const uint32_t v = loadLE<uint32_t>(s.bytes.data() + o);
                                if (v == 0)
                                    continue;
                                const uint32_t mi = masterIndexOf(v);
                                const PluginIndex from =
                                    mi < src.masters.size() ? session.resolve(src, v).origin : kInvalidPlugin;
                                const bool same = from != kInvalidPlugin && !c.isCompiled(from) &&
                                                  mi < op.retainedMasters.size() && op.retainedMasters[mi] == from;
                                if (same)
                                    continue;
                                char idx[8];
                                std::snprintf(idx, sizeof(idx), "%02X", mi);
                                why = std::string("the value ") + formatFormId(v) + " at +" + std::to_string(o) +
                                      ": as a FormID, load order index " + idx + " means " +
                                      (mi < src.masters.size()
                                           ? session.pluginName(from)
                                           : std::string(mi == src.masters.size() ? "" : "(past its masters) ") +
                                                 src.name + " itself") +
                                      " in " + src.name + " but " +
                                      (mi < op.retainedMasters.size() && op.retainedMasters[mi] != kInvalidPlugin
                                           ? session.pluginName(op.retainedMasters[mi])
                                           : mi < op.masterNames.size() ? op.masterNames[mi] : op.name + " itself") +
                                      " in " + op.name;
                                break;
                            }
                        }
                        if (why.empty()) {
                            v.pass();
                            continue;
                        }
                        // What the decoder said about this subrecord (a layout that did not fit, and why).
                        std::string decoder;
                        for (const auto& is : e.issues)
                            if (is.sub == s.sig && decoder.find(is.message) == std::string::npos)
                                decoder += (decoder.empty() ? "" : "; ") + is.message;
                        v.fail(Severity::Error, "Undescribed Data",
                               label + " " + s.sig.str() + " +" + std::to_string(b) + ".." + std::to_string(en) +
                                   ": bytes the record definitions do not describe (kept exactly as " +
                                   (s.origin < session.plugins.size() ? session.pluginName(s.origin) : std::string("written")) +
                                   " wrote them, never rewritten" + (decoder.empty() ? "" : "; decoder: " + decoder) +
                                   "); " + why +
                                   ". Whether they hold a FormID is unknown, so they cannot be shown to be safe to move "
                                   "and the record is not compiled",
                               op.name, fid);
                        v.issues.back().cause =
                            "Preserved, not safe to move: these bytes are not described by the definitions (an "
                            "unlisted subrecord, a layout that did not decode, or data past the known layout). The "
                            "plugin stays in the load order. Describing the subrecord (from xEdit) lets it compile.";
                        break; // one finding per subrecord
                    }
                };
                for (const auto& s : f.subs)
                    checkSub(s);
                for (const auto& item : f.items)
                    for (const auto& s : item.subs)
                        checkSub(s);
            }
        }
    }

    v.context = FormKey{};

    // Definition self-check: a described FormID slot that rarely resolves is suspect.
    for (const auto& [key, stat] : slotStats) {
        if (stat.second < 20)
            continue;
        double rate = static_cast<double>(stat.first) / static_cast<double>(stat.second);
        if (rate < 0.8)
            v.fail(Severity::Warning, "Definitions",
                   "Only " + std::to_string(static_cast<int>(rate * 100)) + "% of FormIDs in " + key.first.str() + " " +
                       key.second.str() + " resolve; the field layout for this runtime may be wrong");
        else
            v.pass();
    }

    // Orphan info: new keywords / form lists nothing references.
    std::unordered_set<uint32_t> referenced;
    for (const auto& e : c.records)
        for (auto d : e.deps)
            referenced.insert(d);
    for (uint32_t i = 0; i < c.records.size(); ++i) {
        const auto& e = c.records[i];
        if (e.isNew && (e.sig == sig::KYWD || e.sig == sig::FLST) && !referenced.count(i))
            v.fail(Severity::Info, "Orphaned Records",
                   session.formLabel(e.key) + " is not referenced by any compiled record (it may be used by scripts)",
                   c.outputName(e.output), formatFormId(e.rawFormId));
    }

    spdlog::info("Validation: {} checks, {} passed, {} warnings, {} errors", v.checks, v.passed, v.warnings, v.errors);
    return v;
}

ValidationReport ValidationEngine::validateWrittenFiles(const CompiledOutput& c,
                                                        const std::vector<std::filesystem::path>& files)
{
    ValidationReport v;
    for (const auto& path : files) {
        std::string name = pathToUtf8(path.filename());
        const OutputPlugin* plan = nullptr;
        for (const auto& op : c.outputs)
            if (iequals(op.name, name))
                plan = &op;
        if (!plan) {
            v.fail(Severity::Warning, "Export", "Unexpected file " + name);
            continue;
        }
        try {
            auto file = PluginFile::load(path);
            const auto& h = file.header();
            std::vector<std::string> masters;
            for (const auto& m : h.masters)
                masters.push_back(m.name);
            if (masters == plan->masterNames)
                v.pass();
            else
                v.fail(Severity::Error, "Missing Masters", name + ": master list on disk differs from the plan", name);

            std::map<uint32_t, Placement> expected;
            std::map<uint32_t, size_t> builtAt;
            for (size_t i = 0; i < plan->built.size(); ++i) {
                expected[plan->built[i].header.formId] = i < plan->placements.size() ? plan->placements[i] : Placement{};
                builtAt[plan->built[i].header.formId] = i;
            }
            std::set<uint32_t> seen;
            size_t count = 0;
            file.forEachRecord([&](const RecordLocation& loc) {
                ++count;
                try {
                    const Record onDisk = Record::parse(loc.header, loc.rawData);
                    if (!seen.insert(loc.header.formId).second)
                        v.fail(Severity::Error, "Duplicate IDs",
                               name + ": " + formatFormId(loc.header.formId) + " is written more than once", name);
                    // The payload as planned: every subrecord, in order, byte for byte.
                    if (auto b = builtAt.find(loc.header.formId); b != builtAt.end()) {
                        const auto& plannedSubs = plan->built[b->second].subrecords;
                        std::string diff;
                        if (onDisk.signature() != plan->built[b->second].signature())
                            diff = "its record type differs";
                        else if (onDisk.subrecords.size() != plannedSubs.size())
                            diff = std::to_string(onDisk.subrecords.size()) + " subrecords, " +
                                   std::to_string(plannedSubs.size()) + " planned";
                        else
                            for (size_t k = 0; k < plannedSubs.size() && diff.empty(); ++k)
                                if (onDisk.subrecords[k].signature != plannedSubs[k].signature ||
                                    onDisk.subrecords[k].data != plannedSubs[k].data)
                                    diff = "subrecord " + std::to_string(k + 1) + " (" +
                                           plannedSubs[k].signature.str() + ") differs from the plan";
                        if (diff.empty())
                            v.pass();
                        else
                            v.fail(Severity::Error, "Export",
                                   name + ": " + loc.header.signature.str() + " " + formatFormId(loc.header.formId) +
                                       " on disk does not match what was compiled: " + diff,
                                   name);
                    }
                    auto it = expected.find(loc.header.formId);
                    if (it == expected.end())
                        v.fail(Severity::Error, "Broken FormIDs",
                               name + ": unexpected record " + formatFormId(loc.header.formId), name);
                    else if (!(it->second == loc.placement()))
                        v.fail(Severity::Error, "World Layout",
                               name + ": " + loc.header.signature.str() + " " + formatFormId(loc.header.formId) +
                                   " was written as a " + placementKindName(loc.placement().kind) + " of " +
                                   formatFormId(loc.placement().parent) + ", planned as a " +
                                   placementKindName(it->second.kind) + " of " + formatFormId(it->second.parent),
                               name);
                    else
                        v.pass();
                } catch (const std::exception& e) {
                    v.fail(Severity::Error, "Export", name + ": record " + formatFormId(loc.header.formId) +
                                                          " does not parse: " + e.what(),
                           name);
                }
                return true;
            });
            if (count == plan->built.size())
                v.pass();
            else
                v.fail(Severity::Error, "Export",
                       name + ": wrote " + std::to_string(count) + " records, expected " + std::to_string(plan->built.size()),
                       name);
        } catch (const std::exception& e) {
            v.fail(Severity::Error, "Export", name + " cannot be read back: " + e.what(), name);
        }
    }
    return v;
}

namespace {
// A decoding failure without its numbers, so failures group by cause; a navmesh version is kept.
std::string failureReason(const std::string& message)
{
    std::string m = message;
    if (auto p = m.find("not decoded: "); p != std::string::npos)
        m = m.substr(p + 13);
    else if (auto q = m.find("could not decode: "); q != std::string::npos)
        m = m.substr(q + 18);
    std::string out;
    for (size_t i = 0; i < m.size();) {
        if (std::isdigit(static_cast<unsigned char>(m[i]))) {
            const bool keep = out.ends_with("version ");
            while (i < m.size() && std::isdigit(static_cast<unsigned char>(m[i])))
                if (keep)
                    out += m[i++];
                else
                    ++i;
            if (!keep)
                out += 'N';
        } else {
            out += m[i++];
        }
    }
    return out;
}
} // namespace

DefinitionCheck ValidationEngine::checkDefinitions(Session& session, const std::vector<Signature>& types,
                                                   ProgressSink& progress, unsigned threads, bool groupLayouts)
{
    progress.stage("Check definitions");
    DefinitionCheck out;
    auto wanted = [&](Signature sig) {
        if (!types.empty())
            return std::find(types.begin(), types.end(), sig) != types.end();
        return session.defs.hasLayout(sig); // compiled types and candidates
    };
    std::vector<const FormGroup*> groups;
    for (const auto& g : session.groups)
        if (!session.instances(g).empty() && wanted(session.instances(g)[0].signature))
            groups.push_back(&g);

    struct Key {
        Signature record, sub;
        bool operator<(const Key& o) const { return record < o.record || (record == o.record && sub < o.sub); }
    };
    std::map<Key, DefinitionStat> stats;
    std::mutex mutex;
    std::atomic<size_t> done{0};
    parallelFor(
        groups.size(),
        [&](size_t gi) {
            std::map<Key, DefinitionStat> local;
            std::map<Signature, uint64_t> records;
            Normalizer norm(session);
            for (const auto& inst : session.instances(*groups[gi])) {
                if (!session.plugins[inst.plugin].active)
                    continue;
                NormRecord nr;
                try {
                    nr = norm.normalize(inst);
                } catch (const std::exception&) {
                    continue;
                }
                records[nr.sig]++;
                std::string where = session.formLabel(nr.key) + " in " + session.pluginName(inst.plugin);
                for (const auto& sub : nr.subs) {
                    auto& st = local[{nr.sig, sub.sig}];
                    st.record = nr.sig;
                    st.sub = sub.sig;
                    const auto& fieldDef = session.defs.field(nr.sig, sub.sig);
                    st.described = fieldDef.kind != FieldKind::Unknown;
                    st.occurrences++;
                    // The value layer (named members) checked against the sizes the load order uses.
                    if (!fieldDef.values.empty() && fieldDef.valuesComplete && fieldDef.valueSize) {
                        const size_t size = sub.bytes.size();
                        const bool fits = fieldDef.valueStride ? size % fieldDef.valueStride == 0
                                                               : size == fieldDef.valueSize;
                        if (!fits) {
                            st.valueSizeOther++;
                            st.valueSizes[static_cast<uint32_t>(size)]++;
                        }
                    }
                    for (const auto& [off, k] : sub.refs) {
                        if (!k.valid() && k.objectId == 0)
                            continue; // null
                        st.formIds++;
                        if (session.exists(k)) {
                            st.resolved++;
                        } else {
                            st.unresolvedOffsets[off]++;
                            if (st.example.empty())
                                st.example = where;
                        }
                    }
                    if (!sub.softRefs.empty()) {
                        st.softRefs += sub.softRefs.size();
                        for (const auto& [off, k] : sub.softRefs)
                            st.softOffsets[off]++;
                        if (st.example.empty())
                            st.example = where;
                    }
                }
                for (const auto& is : nr.issues) {
                    auto& st = local[{nr.sig, is.sub}];
                    st.record = nr.sig;
                    st.sub = is.sub;
                    if (is.message.find("size") != std::string::npos || is.message.find("expected") != std::string::npos) {
                        st.sizeIssues++;
                        if (st.example.empty())
                            st.example = where + ": " + is.message;
                    } else if (is.message.find("not decoded") != std::string::npos ||
                               is.message.find("could not decode") != std::string::npos) {
                        st.decodeFailures++;
                        st.failureReasons[failureReason(is.message)]++;
                        if (st.failureExample.empty())
                            st.failureExample = where + ": " + is.message;
                    }
                }
            }
            std::lock_guard lock(mutex);
            for (auto& [k, v] : local) {
                auto& t = stats[k];
                if (t.occurrences == 0 && t.sizeIssues == 0) {
                    t = v;
                    continue;
                }
                t.described |= v.described;
                t.occurrences += v.occurrences;
                t.sizeIssues += v.sizeIssues;
                t.decodeFailures += v.decodeFailures;
                for (const auto& [r, n] : v.failureReasons)
                    t.failureReasons[r] += n;
                if (t.failureExample.empty())
                    t.failureExample = v.failureExample;
                t.formIds += v.formIds;
                t.resolved += v.resolved;
                t.softRefs += v.softRefs;
                t.valueSizeOther += v.valueSizeOther;
                for (auto [o, n] : v.valueSizes)
                    t.valueSizes[o] += n;
                for (auto [o, n] : v.softOffsets)
                    t.softOffsets[o] += n;
                for (auto [o, n] : v.unresolvedOffsets)
                    t.unresolvedOffsets[o] += n;
                if (t.example.empty())
                    t.example = v.example;
            }
            for (auto [sig, n] : records)
                out.recordsByType[sig] += n;
            size_t n = ++done;
            if ((n & 0x3FF) == 0 || n == groups.size())
                progress.progress(n, groups.size(), "decoding records");
        },
        progress, threads);

    auto& v = out.report;
    auto pct = [](uint64_t a, uint64_t b) { return b ? std::to_string((a * 1000 / b) / 10) + "." + std::to_string((a * 1000 / b) % 10) + "%" : std::string("-"); };
    // "at +92 (900), +100 (8)": the offsets with the most hits, so a missing or wrong field can be located.
    auto topOffsets = [](const std::map<uint32_t, uint64_t>& m) {
        std::vector<std::pair<uint64_t, uint32_t>> v;
        for (auto [o, n] : m)
            v.emplace_back(n, o);
        std::sort(v.rbegin(), v.rend());
        std::string out;
        for (size_t i = 0; i < v.size() && i < 6; ++i)
            out += (i ? ", +" : "at +") + std::to_string(v[i].second) + " (" + std::to_string(v[i].first) + ")";
        if (v.size() > 6)
            out += ", ...";
        return out;
    };
    std::map<Signature, std::pair<uint64_t, uint64_t>> perType; // resolved / FormIDs
    std::map<Signature, std::vector<std::string>> candidateProblems;
    for (auto& [k, st] : stats) {
        // Candidates must be fully confirmed before they compile: any doubt keeps them out.
        if (session.defs.strategy(st.record) == MergeStrategy::Candidate) {
            auto& problems = candidateProblems[st.record];
            if (st.sizeIssues)
                problems.push_back(st.sub.str() + " has an unexpected size in " + std::to_string(st.sizeIssues) + " records");
            if (st.decodeFailures)
                problems.push_back(st.sub.str() + " could not be decoded in " + std::to_string(st.decodeFailures) +
                                   " records");
            if (st.softRefs)
                problems.push_back(st.sub.str() + (st.described ? "" : " (not described)") + " holds " +
                                   std::to_string(st.softRefs) + " values that look like FormIDs");
        }
        out.stats.push_back(st);
        if (st.valueSizeOther) {
            // Descriptive only (named values for display): never affects compiling.
            const auto& fd = session.defs.field(st.record, st.sub);
            std::string sizes;
            size_t shown = 0;
            for (auto [size, n] : st.valueSizes) {
                if (shown++ == 6) {
                    sizes += ", ...";
                    break;
                }
                sizes += (sizes.empty() ? "" : ", ") + std::to_string(size) + " bytes (" + std::to_string(n) + ")";
            }
            v.fail(Severity::Info, "Value Layout",
                   st.record.str() + " " + st.sub.str() + ": the named-value layout is " +
                       std::to_string(fd.valueSize) + (fd.valueStride ? " bytes per element" : " bytes") + ", but " +
                       std::to_string(st.valueSizeOther) + " of " + std::to_string(st.occurrences) +
                       " have another size: " + sizes +
                       ". Values past the end show as not present, extra bytes as (rest).");
        }
        perType[st.record].first += st.resolved;
        perType[st.record].second += st.formIds;
        std::string label = st.record.str() + " " + st.sub.str();
        bool flagged = false;
        // A described FormID slot that rarely names a real record means the offsets are wrong.
        if (st.formIds >= 10 && st.resolved * 10 < st.formIds * 9) {
            v.fail(Severity::Warning, "Definitions",
                   label + ": only " + pct(st.resolved, st.formIds) + " of " + std::to_string(st.formIds) +
                       " FormIDs at the described offsets name an existing record; the layout is probably wrong; "
                       "failing " + topOffsets(st.unresolvedOffsets) + " (e.g. " + st.example + ")");
            flagged = true;
        }
        if (st.sizeIssues) {
            v.fail(Severity::Warning, "Definitions",
                   label + ": unexpected size in " + std::to_string(st.sizeIssues) + " of " +
                       std::to_string(st.occurrences) + " records; these are scanned instead of decoded (e.g. " +
                       st.example + ")");
            flagged = true;
        }
        // A described field that could not be decoded, with why, so the layout can be corrected.
        if (st.decodeFailures) {
            std::vector<std::pair<uint64_t, std::string>> reasons;
            for (const auto& [r, n] : st.failureReasons)
                reasons.emplace_back(n, r);
            std::sort(reasons.rbegin(), reasons.rend());
            std::string list;
            for (size_t i = 0; i < reasons.size() && i < 8; ++i)
                list += (i ? "; " : "") + reasons[i].second + " (" + std::to_string(reasons[i].first) + ")";
            if (reasons.size() > 8)
                list += "; ...";
            v.fail(Severity::Warning, "Definitions",
                   label + ": not decoded in " + std::to_string(st.decodeFailures) + " of " +
                       std::to_string(st.occurrences) + " records, scanned instead: " + list + " (e.g. " +
                       st.failureExample + ")");
            flagged = true;
        }
        // Undescribed data that keeps looking like FormIDs is a field the definitions should cover.
        if (st.softRefs && st.softRefs * 4 >= st.occurrences) {
            v.fail(st.described ? Severity::Warning : Severity::Info, "Definitions",
                   label + (st.described ? " (partly described)" : " (not described)") + ": " +
                       std::to_string(st.softRefs) + " values in " + std::to_string(st.occurrences) +
                       " records look like FormIDs " + topOffsets(st.softOffsets) +
                       "; compiled records are protected by validation, but this field should be described (e.g. " +
                       st.example + ")");
            flagged = true;
        }
        if (!flagged)
            v.pass();
    }
    std::sort(out.stats.begin(), out.stats.end(), [](const DefinitionStat& a, const DefinitionStat& b) {
        return a.record.str() != b.record.str() ? a.record.str() < b.record.str() : a.sub.str() < b.sub.str();
    });
    for (const auto& [sig, n] : out.recordsByType) {
        auto [res, total] = perType[sig];
        v.fail(Severity::Info, "Definitions",
               sig.str() + " (" + session.defs.recordName(sig) + "): " + std::to_string(n) + " records decoded, " +
                   (total ? std::to_string(total) + " FormIDs, " + pct(res, total) + " resolve"
                          : std::string("no FormIDs to check")));
    }
    // Verdict per candidate type found in the load order.
    for (const auto& [sig, n] : out.recordsByType) {
        if (session.defs.strategy(sig) != MergeStrategy::Candidate)
            continue;
        auto problems = candidateProblems[sig];
        auto [res, total] = perType[sig];
        if (total && res * 100 < total * 99) {
            // Which subrecords fail, so the layout (or the data) can be looked at.
            std::vector<std::string> subs;
            for (const auto& st : out.stats)
                if (st.record == sig && st.formIds && st.resolved * 100 < st.formIds * 99)
                    subs.push_back(st.sub.str() + " " + pct(st.resolved, st.formIds) + " of " +
                                   std::to_string(st.formIds) + ", failing " + topOffsets(st.unresolvedOffsets) +
                                   (st.example.empty() ? std::string() : " (e.g. " + st.example + ")"));
            problems.push_back("only " + pct(res, total) + " of its FormIDs resolve (99% needed)" +
                               (subs.empty() ? std::string() : ": " + join(subs, "; ")));
        }
        const std::string label = sig.str() + " (" + session.defs.recordName(sig) + ")";
        if (problems.empty()) {
            out.readyCandidates.push_back(sig);
            const auto* entry = session.defs.catalogueEntry(sig);
            const bool writable = entry && entry->writable();
            v.fail(Severity::Info, "Definitions",
                   label + ": candidate confirmed by your load order (" + std::to_string(n) + " records). " +
                       (writable ? std::string("It can be compiled winner-only") +
                                       (entry->overridesOnly ? " (overrides only)" : "") +
                                       ": send this result to the developer"
                                 : std::string("Its layout is used for conflict analysis and checks; it is not "
                                               "compiled (stored inside cells, worldspaces or dialogue topics)")));
        } else {
            v.fail(Severity::Warning, "Definitions",
                   label + ": candidate not confirmed: " + join(problems, "; ") + ". It stays out of compilation");
        }
    }
    // Candidate types with no record anywhere in the load order: nothing to confirm them with. Said
    // explicitly, so a missing line is never mistaken for a check that was not run.
    for (const auto& e : session.defs.catalogue().entries()) {
        if (session.defs.strategy(e.sig) != MergeStrategy::Candidate || out.recordsByType.count(e.sig))
            continue;
        v.fail(Severity::Info, "Definitions",
               e.sig.str() + " (" + session.defs.recordName(e.sig) +
                   "): candidate not present in your load order (no records in any plugin, the base game "
                   "included), so it cannot be confirmed. It stays out of compilation; a plugin that contains "
                   "one is kept in the load order");
    }
    if (groupLayouts)
        checkGroupLayouts(session, out, progress, threads);
    spdlog::info("Definition check: {} record types, {} subrecord layouts, {} warnings", out.recordsByType.size(),
                 out.stats.size(), v.warnings);
    return out;
}

void ValidationEngine::checkGroupLayouts(const Session& session, DefinitionCheck& out, ProgressSink& progress,
                                         unsigned threads)
{
    // The nested group writer against every plugin with cells, worldspaces or dialogue topics.
    constexpr uint64_t kRebuildLimit = 64ull * 1024 * 1024;
    std::vector<const PluginInfo*> plugins;
    for (const auto& p : session.plugins)
        if (p.active && p.scanned && p.error.empty() &&
            (p.typeCounts.count(sig::CELL) || p.typeCounts.count(Signature("WRLD")) || p.typeCounts.count(Signature("DIAL")) ||
             p.typeCounts.count(Signature("QUST"))))
            plugins.push_back(&p);
    progress.stage("Check group layouts");
    std::vector<LayoutCheck> results(plugins.size());
    std::atomic<size_t> done{0};
    parallelFor(
        plugins.size(),
        [&](size_t i) {
            try {
                auto file = PluginFile::load(plugins[i]->path);
                results[i] = checkLayout(file, file.bytes().size() <= kRebuildLimit);
            } catch (const std::exception& e) {
                results[i].nested = true;
                results[i].problems.push_back(std::string("could not be read: ") + e.what());
            }
            size_t n = ++done;
            progress.progress(n, plugins.size(), plugins[i]->name);
        },
        progress, std::min(threads ? threads : 4u, 4u)); // whole plugins in memory: a few at a time

    auto& v = out.report;
    for (size_t i = 0; i < plugins.size(); ++i) {
        const auto& r = results[i];
        if (!r.nested)
            continue;
        ++out.layoutPlugins;
        out.layoutRebuilt += r.rebuilt && r.problems.empty();
        out.layoutSameOrder += r.sameOrder;
        out.layoutEmptyGroups += r.emptyGroups;
        out.layoutRepeatedTop += r.repeatedTopGroups;
        if (r.problems.empty() && !r.defects.empty()) {
            // A fault of the plugin, not of the writer: reported, not counted against the writer.
            ++out.layoutDefects;
            v.fail(Severity::Warning, "Group Layout",
                   plugins[i]->name + ": not rebuilt, the plugin itself is faulty: " + join(r.defects, "; "),
                   plugins[i]->name);
            continue;
        }
        if (r.problems.empty()) {
            v.pass();
            continue;
        }
        ++out.layoutProblems;
        v.fail(Severity::Warning, "Group Layout", plugins[i]->name + ": " + join(r.problems, "; "), plugins[i]->name);
    }
    // World types are written in nested groups: they are confirmed only when the writer is too.
    if (out.layoutProblems) {
        auto& ready = out.readyCandidates;
        for (auto it = ready.begin(); it != ready.end();) {
            const auto* entry = session.defs.catalogueEntry(*it);
            if (entry && entry->placement != RecordPlacement::Top && entry->writable()) {
                v.fail(Severity::Warning, "Definitions",
                       it->str() + " (" + session.defs.recordName(*it) + "): layout confirmed, but the group layout "
                       "check found differences (see Group Layout); it stays out of compilation");
                it = ready.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (out.layoutPlugins)
        v.fail(Severity::Info, "Group Layout",
               std::to_string(out.layoutPlugins) + " plugins with cells, worldspaces, quests or dialogue topics "
                   "checked: " + std::to_string(out.layoutRebuilt) + " rebuilt by the nested group writer and read "
                   "back with every record and group in place (" + std::to_string(out.layoutSameOrder) +
                   " with records in the same order), " +
                   std::to_string(out.layoutPlugins - out.layoutRebuilt - out.layoutProblems - out.layoutDefects) +
                   " checked by placement only (over 64 MB), " + std::to_string(out.layoutProblems) +
                   " with differences, " + std::to_string(out.layoutDefects) +
                   " not rebuilt because the plugin itself is faulty. " + std::to_string(out.layoutEmptyGroups) +
                   " empty groups were left out (no effect in game), " + std::to_string(out.layoutRepeatedTop) +
                   " repeated top-level groups written once. Send this result to the developer");
}

namespace {
// Load sequence after switching over: INI archives as today, then compiled plugins' archives
// (appended to the INI list in load order), then the archives of plugins that stay. Calls `changed`
// for each file whose winning archive changes.
template <class F>
void forEachArchiveChange(const Session& session, const CompiledOutput& compiled, F changed)
{
    const auto& idx = session.assets;
    std::vector<uint64_t> rank(idx.archives.size());
    for (size_t a = 0; a < idx.archives.size(); ++a) {
        const auto& ar = idx.archives[a];
        bool movesToIni = ar.owner != kInvalidPlugin && compiled.isCompiled(ar.owner) && !compiled.hasArchiveLoader(ar.owner);
        uint64_t tier = ar.owner == kInvalidPlugin ? 0 : movesToIni ? 1 : 2;
        rank[a] = (tier << 32) | a;
    }
    for (const auto& e : idx.entries) {
        if (e.sources.size() < 2)
            continue;
        const AssetSource& before = e.winner();
        if (before.archive == kLooseFile)
            continue; // a loose file wins either way
        const AssetSource* after = nullptr;
        for (const auto& s : e.sources)
            if (s.archive != kLooseFile && (!after || rank[s.archive] > rank[after->archive]))
                after = &s;
        if (after && after->archive != before.archive)
            changed(e, before, *after);
    }
}
} // namespace

std::map<PluginIndex, size_t> ValidationEngine::archiveLosers(const Session& session, const CompiledOutput& compiled)
{
    std::map<PluginIndex, size_t> out;
    forEachArchiveChange(session, compiled, [&](const AssetEntry&, const AssetSource& before, const AssetSource&) {
        const auto owner = session.assets.archives[before.archive].owner;
        if (owner != kInvalidPlugin && compiled.isCompiled(owner))
            ++out[owner];
    });
    return out;
}

std::vector<std::pair<uint32_t, uint32_t>> ValidationEngine::archiveWinners(const Session& session,
                                                                          const CompiledOutput& compiled)
{
    std::vector<std::pair<uint32_t, uint32_t>> out;
    const auto& idx = session.assets;
    forEachArchiveChange(session, compiled, [&](const AssetEntry& e, const AssetSource& before, const AssetSource&) {
        out.emplace_back(static_cast<uint32_t>(&e - idx.entries.data()), static_cast<uint32_t>(&before - e.sources.data()));
    });
    return out;
}

std::vector<ArchivePriorityChange> ValidationEngine::checkArchivePriority(const Session& session,
                                                                         const CompiledOutput& compiled)
{
    const auto& idx = session.assets;
    std::vector<ArchivePriorityChange> out;
    forEachArchiveChange(session, compiled, [&](const AssetEntry& e, const AssetSource& before, const AssetSource& after) {
        out.push_back({idx.path(e), idx.archives[before.archive].name, idx.modName(before),
                       idx.archives[after.archive].name, idx.modName(after)});
    });
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    return out;
}

} // namespace fo4mx
