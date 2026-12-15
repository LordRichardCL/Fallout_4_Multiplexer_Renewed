// One part of the generated value layouts (esp/ValueDefinitions.inc, tools/gen_value_defs.py). Included by
// RecordValuesGenerated<n>.cpp after it defines FO4MX_VALUE_PART and FO4MX_VALUE_FN, so each part compiles
// on its own: one function holding all of them was the slowest file in the build.

#include "esp/RecordDefinitionsBuild.hpp"

namespace fo4mx::defbuild {

void FO4MX_VALUE_FN(RecordDefinitions& d)
{
    using T = ValueType;
    auto gen = [&](const char* rec, const char* sub, const char* label, uint16_t stride, bool complete,
                   std::vector<ValueMember> m) { applyGenerated(d, rec, sub, label, stride, complete, std::move(m)); };
    const auto& B = Bytes;
#include "esp/ValueDefinitions.inc"
}

} // namespace fo4mx::defbuild
