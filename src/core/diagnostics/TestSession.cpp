#include "TestSession.hpp"

namespace fo4mx::diagnostics {

std::vector<TestStep> testSessionSteps(const TestSessionFacts& f)
{
    std::vector<TestStep> steps = {
        {"export", "Compile and export a build",
         "Compile, fix what validation marks critical, then Export.", f.exported},
        {"ready", "Check Ready to Test?",
         "No validation errors, plugin slots, a recent save backed up, F4SE and a crash logger.", f.ready},
        {"apply", "Apply to Game",
         "Switches the load order over to the build. Every file is backed up first.", f.applied},
        {"play", "Play a test session",
         "Start a new game (or a test save), travel through the areas your mods change, then quit to desktop." +
             (f.movedCells == 0 ? std::string()
                                : " This build moved " + std::to_string(f.movedCells) +
                                      (f.movedCells == 1 ? " new cell" : " new cells") +
                                      " with precombined meshes: Cells to Walk Through lists where to go."),
         f.played},
        {"summary", "Read the Last Session Summary",
         "How the session ended, plugins F4SE did not load, scripts filling the Papyrus log, and what changed since "
         "the session before.",
         f.summaryRead},
        {"decide", "Keep the build, or Switch Back",
         f.decided ? (f.keptBuild ? "Kept: play on with this build." : "Switched back to your own load order.")
                   : "If the session went well, keep it; if not, Switch Back undoes Apply, and Crash Search finds "
                     "the plugin behind a crash that keeps happening.",
         f.decided},
    };
    // A later step done means the ones before it were done too (ticked by hand, or done before this app watched).
    for (size_t i = steps.size(); i-- > 0;)
        if (steps[i].done)
            for (size_t j = 0; j < i; ++j)
                steps[j].done = true;
    for (auto& s : steps)
        if (!s.done) {
            s.current = true;
            break;
        }
    return steps;
}

std::string testSessionProgress(const std::vector<TestStep>& steps)
{
    size_t done = 0;
    const TestStep* next = nullptr;
    for (const auto& s : steps) {
        done += s.done;
        if (s.current)
            next = &s;
    }
    if (!next)
        return "All done";
    return std::to_string(done) + " of " + std::to_string(steps.size()) + " done; next: " + next->title;
}

} // namespace fo4mx::diagnostics
