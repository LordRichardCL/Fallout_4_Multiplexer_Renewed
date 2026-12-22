#include "engine/MovedCells.hpp"

#include "engine/CompilationEngine.hpp"
#include "engine/Session.hpp"
#include "util/Binary.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <set>

namespace fo4mx {

namespace {

const NormSub* subOf(const EmittedRecord& e, const char* sig)
{
    for (const auto& f : e.fields.fields)
        for (const auto& sub : f.subs)
            if (sub.sig == Signature::fromString(sig))
                return &sub;
    return nullptr;
}

// Where a cell is, as a player would look for it: its name, or its worldspace and grid position.
std::string placeName(const Session& session, const CompiledOutput& out, FormKey cell)
{
    const std::string name = session.editorIdOf(cell);
    if (const auto it = out.indexByKey.find(cell); it != out.indexByKey.end()) {
        const auto& e = out.records[it->second];
        if (e.placement == Placement::Kind::WorldCell && e.parent.valid()) {
            const std::string world = session.editorIdOf(e.parent);
            if (const auto* xclc = subOf(e, "XCLC"); xclc && xclc->bytes.size() >= 8)
                return (name.empty() ? std::string() : name + ", ") + world + " " +
                       std::to_string(loadLE<int32_t>(xclc->bytes.data())) + "," +
                       std::to_string(loadLE<int32_t>(xclc->bytes.data() + 4));
            return name.empty() ? world : name + ", " + world;
        }
    }
    return name.empty() ? session.formLabel(cell) : name;
}

} // namespace

std::string cellKey(const MovedCell& cell)
{
    return toLower(cell.output) + "|" + toLower(cell.formId);
}

std::vector<MovedCell> movedCells(const Session& session, const CompiledOutput& out)
{
    std::map<FormKey, MovedCell> found;
    for (const auto& f : out.precombinedFiles) {
        const auto it = out.indexByKey.find(f.cell);
        if (it == out.indexByKey.end())
            continue;
        const auto& e = out.records[it->second];
        auto& c = found[f.cell];
        c.editorId = e.editorId.empty() ? session.editorIdOf(e.key) : e.editorId;
        c.plugin = session.pluginName(e.key.origin);
        c.output = f.output;
        c.formId = formatFormId(e.objectId & 0xFFFFFFu).substr(2);
        if (f.kind == "previs")
            c.previs = true;
        else if (f.kind == "mesh")
            ++c.meshes;
    }
    // A cell whose data names no files still moved: worth a look too.
    for (const auto& key : out.movedPrecombinedCells) {
        const auto it = out.indexByKey.find(key);
        if (found.count(key) || it == out.indexByKey.end() || out.records[it->second].output < 0)
            continue;
        const auto& e = out.records[it->second];
        auto& c = found[key];
        c.editorId = e.editorId.empty() ? session.editorIdOf(e.key) : e.editorId;
        c.plugin = session.pluginName(e.key.origin);
        c.output = out.outputName(e.output);
        c.formId = formatFormId(e.objectId & 0xFFFFFFu).substr(2);
    }
    if (found.empty())
        return {};
    std::map<FormKey, std::set<std::string>> doors;
    for (const auto& e : out.records) {
        const auto* teleport = e.sig == Signature("REFR") ? subOf(e, "XTEL") : nullptr;
        if (!teleport || !e.parent.valid())
            continue;
        for (const auto& [at, target] : teleport->refs) {
            const auto it = target.valid() ? out.indexByKey.find(target) : out.indexByKey.end();
            if (at != 0 || it == out.indexByKey.end())
                continue;
            const FormKey cell = out.records[it->second].parent;
            if (cell.valid() && !(cell == e.parent) && found.count(cell))
                doors[cell].insert(placeName(session, out, e.parent));
        }
    }
    std::vector<MovedCell> list;
    for (auto& [key, c] : found) {
        for (const auto& d : doors[key])
            if (c.doorsIn.size() < 4)
                c.doorsIn.push_back(d);
        list.push_back(std::move(c));
    }
    std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.meshes > b.meshes; });
    return list;
}

std::string movedCellsTable(const std::vector<MovedCell>& cells)
{
    std::string out = "# Fallout 4 Multiplexer Renewed cells to walk through v1\n"
                      "#editor_id\tplugin\toutput\tform_id\tmeshes\tprevis\tdoors_in\n";
    for (const auto& c : cells)
        out += c.editorId + "\t" + c.plugin + "\t" + c.output + "\t" + c.formId + "\t" + std::to_string(c.meshes) +
               "\t" + (c.previs ? "1" : "0") + "\t" + join(c.doorsIn, "; ") + "\n";
    return out;
}

std::vector<MovedCell> readMovedCells(const std::filesystem::path& exportFolder)
{
    std::vector<MovedCell> out;
    if (exportFolder.empty())
        return out;
    for (const auto& dir : {exportFolder / "Data", exportFolder}) {
        std::ifstream in(dir / kMovedCellsFile, std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            std::vector<std::string> col;
            for (size_t at = 0;;) {
                const size_t tab = line.find('\t', at);
                col.push_back(line.substr(at, tab == std::string::npos ? tab : tab - at));
                if (tab == std::string::npos)
                    break;
                at = tab + 1;
            }
            if (col.size() < 7)
                continue;
            MovedCell c{col[0], col[1], col[2], col[3], size_t(std::strtoull(col[4].c_str(), nullptr, 10)), col[5] == "1", {}};
            if (!col[6].empty())
                c.doorsIn.push_back(col[6]);
            out.push_back(std::move(c));
        }
        if (!out.empty())
            break;
    }
    return out;
}

std::string formatMovedCells(const std::vector<MovedCell>& cells, const std::map<std::string, std::string>& results)
{
    size_t ok = 0, bad = 0;
    std::string rows;
    for (const auto& c : cells) {
        const auto it = results.find(cellKey(c));
        const std::string r = it == results.end() ? std::string() : it->second;
        ok += r == "ok";
        bad += r == "problem";
        rows += (r == "ok" ? "[looked right] " : r == "problem" ? "[HAD A PROBLEM] " : "[not visited] ") +
                (c.editorId.empty() ? "(no name) " + c.formId : c.command()) + "  - " + c.plugin + ", now " + c.output + " " +
                c.formId + ", " + std::to_string(c.meshes) + " precombined meshes" + (c.previs ? ", previs" : "") +
                (c.doorsIn.empty() ? "" : "; door from " + join(c.doorsIn, "; ")) + "\n";
    }
    return std::to_string(cells.size()) + (cells.size() == 1 ? " cell" : " cells") + " moved: " + std::to_string(ok) +
           " looked right, " + std::to_string(bad) + " had a problem, " + std::to_string(cells.size() - ok - bad) +
           " not visited.\n\n" + rows;
}

} // namespace fo4mx
