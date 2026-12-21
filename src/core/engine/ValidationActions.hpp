#pragma once

// Validation findings in plain language, grouped by what the user does about them: fix before playing (errors,
// which block export), check in game (warnings, with what to look for), or nothing to do (information).

#include <string>
#include <vector>

namespace fo4mx {

enum class ValidationAction { FixBeforePlaying, CheckInGame, NothingToDo };

const char* validationActionName(ValidationAction a); // "Fix before playing", "Check in game", "Nothing to do"
// severity: "Error", "Warning" or "Info" (as stored in ValidationResults).
ValidationAction validationAction(const std::string& severity, const std::string& category);
// What to do about a finding of this category, in one sentence.
std::string validationActionHint(const std::string& severity, const std::string& category);

struct ValidationActionGroup {
    ValidationAction action{};
    size_t findings = 0;
    // category, findings, hint; the most findings first.
    struct Category {
        std::string name;
        size_t findings = 0;
        std::string hint;
    };
    std::vector<Category> categories;
};
// From (severity, category, count) rows: the three groups in order, empty ones included.
struct ValidationCount {
    std::string severity, category;
    size_t count = 0;
};
std::vector<ValidationActionGroup> groupValidationByAction(const std::vector<ValidationCount>& counts);

} // namespace fo4mx
