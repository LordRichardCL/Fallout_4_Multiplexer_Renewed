#pragma once

// The guided test session: the steps the testing guide asks for, in order, with what is done so far. The app works
// out most of them (exported, Ready to Test passed, applied, the game played and closed, the summary read, switched
// back or kept); the user can tick any step by hand.

#include <ctime>
#include <string>
#include <vector>

namespace fo4mx::diagnostics {

struct TestSessionFacts {
    std::time_t build = 0;        // the build being tested (its history time); 0: none exported yet
    bool exported = false;
    size_t movedCells = 0;        // new cells the build moved with their precombines (Cells to Walk Through)
    bool ready = false;           // Ready to Test? found nothing marked ✗
    bool applied = false;
    bool played = false;          // the game ran and closed since Apply
    bool summaryRead = false;     // the Last Session Summary was read after playing
    bool decided = false;         // switched back, or kept the build
    bool keptBuild = false;       // decided by keeping it (else by Switch Back)
};

struct TestStep {
    std::string id; // export, ready, apply, play, summary, decide
    std::string title, detail;
    bool done = false;
    bool current = false; // the first step not done
};

std::vector<TestStep> testSessionSteps(const TestSessionFacts& facts);
// "3 of 6 done; next: Play a test session", or "All done" once decided.
std::string testSessionProgress(const std::vector<TestStep>& steps);

} // namespace fo4mx::diagnostics
