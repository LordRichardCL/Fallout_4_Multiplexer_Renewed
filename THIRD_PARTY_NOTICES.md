# Licences and third-party notices

**Fallout 4 Multiplexer Renewed** is free software under the **GNU General Public License, version 3** ([LICENSE](LICENSE)).

## xEdit (Mozilla Public License 2.0)

The record definitions (the layouts of Fallout 4's record types and their subrecords, their value names, and the condition functions with their parameter kinds) are ported from xEdit's `wbDefinitionsFO4.pas`. xEdit is © the xEdit team and is under the **Mozilla Public License 2.0**: its text is in [LICENSE.txt](LICENSE.txt). The files with ported definitions:

- `src/core/esp/RecordLayoutsPart1.cpp`, `RecordLayoutsPart2.cpp`, `RecordLayoutsPart3.cpp`
- `src/core/esp/RecordValues.cpp`, `src/core/esp/ConditionFunctions.inc`
- the comments marked "xEdit" in `src/core/esp/FieldDecoder.cpp`, `FieldValues.cpp`, `LayoutCheck.cpp`, `PluginWriter.cpp` and `RecordDefinitions.cpp`

The MPL 2.0 allows these files to be part of a larger work under the GPL (section 3.3). xEdit's source is at <https://github.com/TES5Edit/TES5Edit>.

## f4_decomp (CC0 1.0)

`resources/Fallout4_1_10_163_functions.bin` holds the addresses, sizes and names of the game's functions as listed by the f4_decomp project (<https://github.com/momusdigital/f4_decomp>), whose contributors gave their work to the public domain (CC0 1.0). It is used to name places in the game's program when a log is read. None of the project's code is included. `tools/build_game_functions.py` makes the file.

## Libraries in the Windows package

The programs link these statically; their licences allow that in a GPL program:

| Library | Licence | Source |
|---|---|---|
| Qt 6 (Core, Gui, Widgets, Sql) | GPL 3 / LGPL 3 | <https://www.qt.io/download-open-source> |
| SQLite | Public domain | <https://sqlite.org> |
| zlib | zlib licence | <https://zlib.net> |
| spdlog, with {fmt} | MIT | <https://github.com/gabime/spdlog>, <https://github.com/fmtlib/fmt> |
| The Microsoft C++ runtime (static) | Microsoft Visual C++ redistributable terms | part of Visual Studio |

The F4SE plugins (`MultiplexerArchiveLoader.dll`, `MultiplexerDiagnosticRecorder.dll`, `MultiplexerLoadMonitor.dll`) use only Windows and the C++ runtime.

## Game content

Fallout 4 and its data are © Bethesda Softworks. This program reads the game's and mods' files on your PC; it ships none of them, and its outputs contain only records built from the mods you have installed.
