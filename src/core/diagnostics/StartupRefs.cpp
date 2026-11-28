#include "diagnostics/StartupRefs.hpp"

#include "util/Text.hpp"

#include <cstring>
#include <fstream>
#include <sstream>

namespace fo4mx::diagnostics {

namespace {

constexpr uint32_t kHeader = 24;

bool placedType(const char* t)
{
    static const char* kTypes[] = {"REFR", "ACHR", "PGRE", "PMIS", "PHZD", "PARW", "PBAR", "PBEA", "PCON", "PFLA"};
    for (const char* k : kTypes)
        if (std::memcmp(t, k, 4) == 0)
            return true;
    return false;
}

uint32_t le32(const char* p)
{
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

} // namespace

PluginRefCounts countPluginRefs(const std::filesystem::path& file, std::optional<uint32_t> stopObjectId)
{
    PluginRefCounts out;
    out.name = pathToUtf8(file.filename());
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return out;
    out.found = true;
    std::error_code ec;
    out.bytes = std::filesystem::file_size(file, ec);

    char head[kHeader];
    if (!in.read(head, kHeader) || std::memcmp(head, "TES4", 4) != 0) {
        out.error = "not a plugin";
        return out;
    }
    const uint32_t tes4Size = le32(head + 4);
    const uint32_t tes4Flags = le32(head + 8);
    out.masterFlag = (tes4Flags & 0x1) != 0;
    out.lightFlag = (tes4Flags & 0x200) != 0;
    std::string tes4(tes4Size, '\0');
    in.read(tes4.data(), tes4Size);
    for (size_t i = 0; i + 6 <= tes4.size();) {
        const uint16_t sz = static_cast<uint16_t>(static_cast<uint8_t>(tes4[i + 4]) | static_cast<uint8_t>(tes4[i + 5]) << 8);
        if (std::memcmp(tes4.data() + i, "MAST", 4) == 0)
            ++out.masters;
        i += 6 + sz;
    }
    const uint32_t ownIndex = out.masters;

    // Walk headers: a GRUP header is followed by its contents, a record header by its data (skipped).
    bool stopping = false;
    while (in.read(head, kHeader)) {
        if (std::memcmp(head, "GRUP", 4) == 0)
            continue;
        const uint32_t size = le32(head + 4), flags = le32(head + 8), formId = le32(head + 12);
        if (stopObjectId && !stopping && (formId >> 24) == ownIndex && (formId & 0xFFFFFF) == *stopObjectId) {
            stopping = true;
            out.stopFound = true;
            out.beforeStop = out.all;
        }
        RefCounts& c = out.all;
        ++c.records;
        const bool own = (formId >> 24) == ownIndex;
        if (own)
            ++c.newRecords;
        if (placedType(head)) {
            const bool persistent = (flags & 0x400) != 0;
            if (own) {
                ++c.newRefs;
                c.newPersistent += persistent;
                c.newDeleted += (flags & 0x20) != 0;
            } else {
                ++c.overrideRefs;
                c.overridePersistent += persistent;
            }
        }
        in.seekg(size, std::ios::cur);
    }
    return out;
}

std::string formatRefCounts(const std::vector<PluginRefCounts>& rows)
{
    std::ostringstream s;
    s << "# Fallout 4 Multiplexer Renewed: placed references per plugin, in load order\n"
         "#order\tplugin\tfound\tesm_flag\tesl_flag\tbytes\tmasters\trecords\tnew_records\tnew_refs\tnew_persistent\t"
         "new_deleted\toverride_refs\toverride_persistent\tstop\tstop_records\tstop_new_refs\tstop_new_persistent\n";
    size_t i = 0;
    for (const auto& r : rows) {
        s << i++ << '\t' << r.name << '\t' << (r.found ? 1 : 0) << '\t' << r.masterFlag << '\t' << r.lightFlag << '\t'
          << r.bytes << '\t' << r.masters << '\t' << r.all.records << '\t' << r.all.newRecords << '\t' << r.all.newRefs
          << '\t' << r.all.newPersistent << '\t' << r.all.newDeleted << '\t' << r.all.overrideRefs << '\t'
          << r.all.overridePersistent << '\t' << (r.stopFound ? 1 : 0) << '\t' << r.beforeStop.records << '\t'
          << r.beforeStop.newRefs << '\t' << r.beforeStop.newPersistent;
        if (!r.error.empty())
            s << "\t# " << r.error;
        s << '\n';
    }
    return s.str();
}

} // namespace fo4mx::diagnostics
