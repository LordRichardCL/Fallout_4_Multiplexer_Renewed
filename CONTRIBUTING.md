# Contributing

Thank you for helping. Bug reports with a support bundle are the most useful thing at this stage: **Diagnostics → Support Bundle…** collects the reports, logs and readings into one zip (no mod files; your user name is taken out). Use the issue forms on GitHub: *Bug in the app* for the app, *Crash or problem in game* for something that goes wrong in the game with a build.

## Building and testing

See [README.md](README.md#building). On Linux:

```bash
cmake --preset linux-dev
cmake --build build/linux-dev -j4
./build/linux-dev/tests/fo4mx_tests                                       # core (a name filter as the first argument)
QT_QPA_PLATFORM=offscreen ./build/linux-dev/tests/fo4mx_gui_widget_tests  # GUI widgets
QT_QPA_PLATFORM=offscreen ./build/linux-dev/tests/fo4mx_gui_tests         # GUI settings
```

The sanitizer build (`cmake --preset linux-asan`) runs the core tests under AddressSanitizer and UndefinedBehaviorSanitizer; CI runs it, the Windows (MSVC) build and the package smoke test on every push.

## Changes

- **Tests first.** Every change to what a build writes comes with a test on a synthetic install (`tests/PipelineFixtures.hpp` builds small plugins in code). No real mod files go into the repository, not even small ones.
- **The build cache.** A new source file that cached work includes must be listed in `cmake/CacheComponents.cmake` (the build stops and says so).
- **Windows.** Code the Linux build never compiles (F4SE plugins, `#ifdef _WIN32` parts) is checked with `x86_64-w64-mingw32-g++ -std=c++20 -fsyntax-only` before pushing; MSVC builds it in CI.
- **Changelog.** Each entry in `CHANGELOG.md` says what was **tested** and how, including what has not been tried in game.
- **Wording.** The app and its documents speak plainly: say what happened and what to do, in short sentences, without jargon where a plain word works.

## Licence

Contributions are under the GPL 3 ([LICENSE](LICENSE)); see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the parts under other licences.
