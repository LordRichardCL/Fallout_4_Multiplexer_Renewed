#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace fo4mx::diagnostics {

// The names of the game's own functions, for the places a log gives as "Fallout4.exe+0x..." (a hang's call
// stack, a crash). Built into the program from the f4_decomp project (tools/build_game_functions.py), for
// Fallout 4 1.10.163 only: in another version the same address is another function. Some names are that
// project's guesses, so whatever shows them says where they come from (kGameFunctionNote).

// Whether a log's game text ("F4SE 0.6.23, Fallout 4 1.10.163", "Fallout 4 v1.10.163") is that version.
bool gameFunctionsKnown(std::string_view game);

// "BGSSaveLoadManager::DoLoadGame" for a place in Fallout4.exe (its offset in the program), "" for none.
// `returnAddress`: the place is where a call returns to, which can be the first byte after the function.
std::string_view gameFunctionAt(uint32_t offset, bool returnAddress = false);

// The named functions of a call stack as the Load Monitor writes it ("ntdll.dll+0x10 <- Fallout4.exe+0x20 <-
// ..."), innermost first, each once: "TESLeveledList::HasObject <- TESDataHandler::CompileFiles". At most
// `most` of them; "" when none has a name.
std::string gameFunctionsIn(std::string_view stack, size_t most = 5);

inline constexpr const char* kGameFunctionNote =
    "Names of the game's own functions: from the f4_decomp project, for Fallout 4 1.10.163; some are its best guess.";

} // namespace fo4mx::diagnostics
