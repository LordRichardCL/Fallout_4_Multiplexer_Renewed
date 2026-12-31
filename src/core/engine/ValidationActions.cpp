#include "ValidationActions.hpp"

#include <algorithm>
#include <map>

namespace fo4mx {

const char* validationActionName(ValidationAction a)
{
    switch (a) {
    case ValidationAction::FixBeforePlaying:
        return "Fix before playing";
    case ValidationAction::CheckInGame:
        return "Check in game";
    case ValidationAction::NothingToDo:
        break;
    }
    return "Nothing to do";
}

ValidationAction validationAction(const std::string& severity, const std::string&)
{
    if (severity == "Error")
        return ValidationAction::FixBeforePlaying;
    if (severity == "Warning")
        return ValidationAction::CheckInGame;
    return ValidationAction::NothingToDo;
}

std::string validationActionHint(const std::string& severity, const std::string& category)
{
    const auto action = validationAction(severity, category);
    if (action == ValidationAction::FixBeforePlaying)
        return "Export is held back until this is fixed: the Likely Cause says how (often a missing master, or "
               "a plugin to keep out of the build).";
    if (action == ValidationAction::NothingToDo)
        return "For your information: nothing to do.";
    auto has = [&](const char* word) { return category.find(word) != std::string::npos; };
    if (has("Missing Reference"))
        return "Visit what the record belongs to: an item, NPC or object missing there is this.";
    if (has("Broken in Source"))
        return "Already broken in the source plugin: the game behaves as it did without this app.";
    if (has("Cell Configuration"))
        return "Visit the cell: its lighting, music, water and ownership should be as the winning mod meant.";
    if (has("Startup References") || has("Large References"))
        return "Watch the start-up and the first save load: a hang there is this.";
    if (has("Save Impact") || has("FormID Stability"))
        return "Load your newest save and check what it had (quests, items, settlements); a new game avoids it.";
    if (has("Archive") || has("archive"))
        return "Look at the mods using those archives: missing or purple textures and invisible items are this.";
    if (has("Precombine Dates"))
        return "Visit the cells of the plugins named: they look right but can run slower.";
    if (has("Leveled List Limit"))
        return "Too many mods add to one list: items or enemies of the mods left out turn up less often, or not at all. "
               "Switching off one of the mods named, or making it load last, changes which ones are kept.";
    if (has("Compatibility Patch"))
        return "Check the patched records behave as both mods mean them to.";
    if (has("Load Order") || has("Load Tiers") || has("Returning") || has("Kept Out") || has("Redirection") ||
        has("load in a different order"))
        return "Check the plugins named still work in game: their quests, items and places.";
    if (has("Unreadable Record") || has("Definitions"))
        return "The record was copied as it is: check the mod's content it belongs to looks right.";
    return "Read the message, then watch for it in game.";
}

std::vector<ValidationActionGroup> groupValidationByAction(const std::vector<ValidationCount>& counts)
{
    std::vector<ValidationActionGroup> out(3);
    std::map<std::string, ValidationActionGroup::Category> by[3];
    for (const auto& c : counts) {
        const auto a = validationAction(c.severity, c.category);
        const int i = static_cast<int>(a);
        out[i].findings += c.count;
        auto& cat = by[i][c.category];
        cat.name = c.category;
        cat.findings += c.count;
        if (cat.hint.empty())
            cat.hint = validationActionHint(c.severity, c.category);
    }
    for (int i = 0; i < 3; ++i) {
        out[i].action = static_cast<ValidationAction>(i);
        for (auto& [_, c] : by[i])
            out[i].categories.push_back(c);
        std::stable_sort(out[i].categories.begin(), out[i].categories.end(),
                         [](const auto& a, const auto& b) { return a.findings > b.findings; });
    }
    return out;
}

} // namespace fo4mx
