# Changelog

Versions are tagged `vMAJOR.MINOR.PATCH-alpha` while the project is in alpha. Each entry says what was **tested** (and how), not only what was added; [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) keeps the current state. Pushing a version tag makes CI publish a GitHub pre-release with the Windows package and this version's section as its notes; a release created by hand on GitHub (which creates the tag) gets the package attached instead.

Hotfixes: a `v<version>-hotfix<N>` tag publishes a zip holding only the files that changed since that release (listed in docs/release/HOTFIX_FILES.txt), at the same paths as in the release. Extract it over the release's folder and replace the files.

Release policy (alpha):
- A version is tagged only after a build on a real load order has 0 validation errors and its export passes the written-content check.
- Each entry has a **Tested** line: build verified, confirmed in game, or not yet.
- Anything not yet confirmed in game stays off by default (Advanced preset).

## Unreleased

Added
- **The version names its source commit.** The app's version (hover over it, bottom left), `fo4mx version`, each build's `Multiplexer_Build.json` (`"app"`) and `Multiplexer_Run.txt`, support bundles and the logs say which commit the programs were built from (`0.4.0 alpha (commit abc1234def)`), so a report can be matched to the exact code.
- **Release checksums.** A version's release carries `SHA256SUMS.txt`, and its text ends with the zip's SHA-256 and how to check a download in PowerShell.
- **Your choices in a file: export, import and a record with every build.** Conflicts → **Choices…** (or `fo4mx decisions <install> export|import <file>`) saves the winners when compiling and the patch plan's carry/keep choices as `Multiplexer_Decisions.json`, and applies such a file to this or another install, added to yours or replacing them. Choices are matched by plugin name and object ID, so they carry over to another load order with the same plugins; those naming plugins it does not have are kept and listed. Every export writes the choices it was made with beside `Multiplexer_Build.json`, with the plugins it excluded, so a build can be made again from them.
- **Issue forms** for app bugs, in-game crashes and ideas, asking for the version and the support bundle, with what to try first for a crash.
- **Sanitizer and fuzzing CI.** Every push builds the tests with AddressSanitizer and UndefinedBehaviorSanitizer (the `linux-asan` preset) and runs them, then feeds every parser of mod files (plugins and every record's fields, BA2, zip, saves, previs, string tables, Papyrus scripts, DDS/NIF/BGSM headers, crash/Papyrus/F4SE/handle/recorder logs) damaged and random input with `fo4mx_fuzz`, a new seed each run.

Fixed
- **A version 3 BA2 header (Starfield's) overran a buffer** when read: its 12 extra bytes went into 8. Found by the fuzzer.
- **A damaged Papyrus script could make the scan allocate gigabytes**: a call's argument count is now checked against the bytes left in the file. Found by the fuzzer.
- **The 0.4.0-alpha programs report version 0.3.0** (the project version was not raised before tagging). CI now stops a version tag whose version differs from the project's.

## 0.4.0-alpha (3 Dec 2026)

Added
- **Check Cells: what can crash a cell or break it, and why objects vanish or float.** Diagnostics → Check Cells (`fo4mx previs-check <install>`) reads every cell of the load order as it stands, with or without a build, and reports deleted navmeshes and deleted references of other plugins (a crash risk when the cell's precombine or previs list still names the reference), precombined meshes the cell record names that no archive or loose file provides (a crash risk), and previs files that are not installed. Each finding names the cell, record and responsible plugin with the fix; the table filters by cell, record or plugin and to crash risks; the command writes every finding to `Multiplexer_CellCheck.tsv` (exit code 2 with a crash risk); support bundles include the results. The official DLCs' own deletions are left out, and a deletion carried by a build output says so. It also finds previs files the game reads with another plugin's master list than they were made with (the winning cell record's plugin is not the maker and their master lists differ: objects vanish or pop in; the maker is found by which plugin's master list resolves the file's FormIDs), precombines made stale by a later plugin that moves, replaces, rescales or disables a reference baked into them, and winning cell records that drop the precombines or previs an earlier plugin gave the cell. A **By mod** summary names the plugins responsible with what to do (e.g. which previs mod to load after which), **Read Crash Log** lists the findings for the cells a crash names, **Ready to Test?** shows the crash risks of the last check, exterior **previs clusters** are followed (a 3x3 block file that is not installed, a cell whose link to it a later plugin removes or changes), and a deleted navmesh's finding lists what still names it (the navmesh index, other navmeshes, door links). Tuned on the owner's load order: "load X after Y" only where the load order allows it (never the base game, Creation Club content, an ESM before a plain plugin, or a master: a patch or regenerated data instead); the base game's own cells as shipped are left out; deleted references are grouped per plugin and cell; duplicated test cells are notes; and precombined meshes a previs pack (PRP) rebuilds under the same names count as the pack's, so its own fixes are not reported as stale; Creation Club content is treated like the base game; and a missing 3x3 block previs file is not reported when the cell links there as the base game made it (a note when a mod's own cells do). See [docs/WORLD_CHECK.md](docs/WORLD_CHECK.md).

Fixed
- **Multiplexer Output.zip is checked after it is written.** Vortex reported the package as damaged, with many `.dds` and `.uvd` files it could not process. The zip writer passed every structural test (also 70,000 files and 5 GB with zip64 records, read back by Python's zipfile and `unzip -t`), but nothing read the written data back. The export now reads every entry back as an extractor does (local header against the central directory, the data inflated, size and CRC-32) and renames a zip that fails to `.damaged`, naming the files, instead of offering it for installing. `fo4mx verify-zip <zip>` checks any zip, such as one already in Vortex's downloads. A single file of 4 GB or more was also cut at 4 GB when checksummed and compressed (zlib takes 32-bit lengths): it is now fed in pieces.

Changed
- **A smaller, self-contained Windows package.** Qt, its plug-ins, SQLite, the logging library and the Visual C++ runtime are now linked into the programs (static), and the FormID reference is built in. The package is `Fallout4MultiplexerRenewed.exe`, `fo4mx.exe`, the three F4SE plugins (Archive Loader, Diagnostic Recorder, Load Monitor with its ini) and the documents, with no other DLL or folder: nothing to install, and no Qt files to keep together. A `Fallout4_reference_editorids.bin` placed beside the program still overrides the built-in copy. CI checks that the package holds no other DLL and that the programs import none.

**Tested:** Check Cells ran on the owner's load order (about 2,400 plugins) through three rounds of tuning: from thousands of findings to 704 (132 crash risks, mostly deleted references and navmeshes of named mods), with no impossible reorder advice left; not yet confirmed in game which reported cells crash. `fo4mx verify-zip` read back the owner's 14.2 GB package (40,369 entries, every CRC matching). CI on Windows: every test passes against the static Qt, the package holds only the three F4SE plugins as DLLs, the app imports only Windows' own DLLs, and the packaged app starts (download 21.9 MB instead of 23.9 MB). On the owner's PC: the app started from a new folder, looked as before, opened the existing results and scanned.

## 0.3.0-alpha (1 Dec 2026)

**Tested:** built on the owner's load order (Vortex, Fallout 4 1.10.163 Old Gen, about 2,400 plugins, 700 active in game): 13 outputs (6 ESM-flagged, 5 light, 1 plain ESP, and the patch), 12.58 million checks, 0 validation errors. In game, on a new game started with this build: the new game finished loading, the intro, character creation, Vault 111 and the exit to Sanctuary and Red Rocket all worked, over sessions of more than an hour. The Pointer Handle Limit Fix's own log measured 2,039,086 reference handles in use at start-up (the build's estimate: 2,026,534) and at most 2,056,359 after an hour, so it is installed on that load order. The Diagnostic Recorder confirmed all 789 listed archives loaded. Script errors on a clean start match the ones the mods produce without a build. Past-build reports, Manage builds, the earlier-build save warning, workspace restore and the large-log reading are covered by automated tests and not yet confirmed by hand.

**Known issues (load order, not the build):**
- **Objects vanish or pop in, depending on where you stand** (seen at the Vault 111 exit and on Sanctuary's roads; the console command `tpc` makes them reappear): broken previs in cells whose winning plugin is not the one the previs was generated with. On the owner's load order `ZPs Lootable Containers.esp` loads after `prp.esp` and `StoryWealth-PreVis.esp` and wins 272 cells, and its master list puts DLCworkshop03 where PRP's puts DLCCoast, so the game reads their previs with the wrong master. The build keeps this as the game has it. Load the previs plugins after mods that edit their cells, use patches made for PRP, or regenerate the previs. The Compilation Report's Previs Numbering rows list the cells ("point to no record today").
- A save made with an earlier build loses or mixes up records of that build (now warned about by the save check); start a new game after a rebuild.

Fixed
- **Very large builds: references missing in game and a new game that never finishes loading.** The game creates every placed reference of a plain ESP at start-up and stops creating them at a fixed total, about 2.1 million (measured on the owner's load order with the Load Monitor, in-game `prid` checks and `fo4mx startup-refs`: every persistent reference of `Dummy_Plugin_05.esp` after its 388,763rd record was missing, 519 script properties found nothing, and new-game scripts waited forever). ESM-flagged plugins only have their persistent references created at start-up; the others load with their cells. Builds that would pass one million now use **load tiers**: records that need no plain ESP (none as a master, and no plain ESP that stays changes them) go into ESM-flagged outputs, which the game loads before every plain ESP; everything else stays in plain ESP outputs that load after them, so every conflict ends as before. A vanilla cell or worldspace holding references of both tiers is written in both (the plain ESP copy, loading last, is the winner); a new cell is written whole in one tier. Interior temporary references that another record names are made persistent in an ESM-flagged output (the game would not load them otherwise); exterior ones stay in a plain ESP output. An ESM-flagged output lists in its header (ONAM) the references, navmeshes and landscape of its masters it overrides, as the Creation Kit and xEdit write it: the game loads those up front so the overrides apply (without it, changes to vanilla references were not applied: missing objects, a frozen intro). The Compilation Report shows the ESM flag per output and the start-up reference count, and warns from 1.9 million. `--no-esm-outputs` turns load tiers off. Rebuilding over an existing build moves records between outputs: start a new game.

- **Support bundles kept only the last 20 MB of the build's FormID map**, so most compiled FormIDs in it could not be traced to their mod. The build's own records (`export/`) are now included whole; only logs and reports keep their last 20 MB, and the bundle's README lists what was shortened.

- **A Papyrus log of many gigabytes stalled Diagnostics** (Read Papyrus Log, Check Startup, the support bundle's reading): the whole file was read into memory (seen with a 32 GB log). Large logs are now read in part: the last 64 MB for the Papyrus reading, the first 64 MB (the start of the session) for the start-up check, on whole lines, with a note saying so.

Added
- **Reference handles and the Pointer Handle Limit Fix.** The "about 2.1 million" start-up limit found with load tiers is the game's pool of 2,097,152 reference handles, which also has to hold everything that loads while playing. Multiplexer now finds the [Pointer Handle Limit Fix](https://www.nexusmods.com/fallout4/mods/108851) (`FalloutHandleCapRaise.dll`), which doubles the pool: the Startup References warning uses the raised pool when it is installed (and, without it, notes from 1.5 million how little is left); the readiness check recommends it, or says it is installed but did not apply (an older Addictol blocks it); **Diagnostics → Reference Handles** reads its log (applied or not, handles in use per report, the most in use); support bundles include the log and its reading. Multiplexer does not ship it.
- **The save check warns about a save made with an earlier build.** Each build can renumber records and move them between outputs, so a save made with an earlier build holds them under FormIDs that now name other records, or none (seen on the owner's load order: after loading such a save, scenes and topics of moved quests could not be bound by their scripts). Diagnostics > Check a Save, `fo4mx check-save` and the readiness check now say so when the save was made before the output plugins the game loads were written, or names an output the current build does not have, and recommend a new game (or switching back to that build). The save's own date is read from its header.
- **Past builds: read their reports, delete the older ones.** The Reports page can show the reports any past build saved with it (**Showing**: this session's results or a build by its date); with no scan in this session it opens the latest build's, instead of asking for a scan. A large saved report is previewed from its start, and **Open full report** opens all of it in the browser. **Manage builds** lists every build with its date, size, and whether it is the latest, the one the game uses, or has saved reports, and deletes the older ones, keeping the newest N (3 unless you change it), the latest and the one Apply to Game last switched to. The Dashboard says when older builds are taking up space and recommends deleting them. `fo4mx clean-outputs` also keeps the build the game uses.
- **Reopening the app restores your workspace.** A new build of the app no longer clears the scan and analysis results (only a results database of another layout does). At start-up the quick change check (file sizes and dates, no scan) compares them with your install, and the Dashboard says whether they are still valid or what is out of date: plugins or the load order (the plugin, conflict and dependency results), other files (the assets), or the selection, exclusions, record definitions or resolutions (the analysis). It offers Scan or Analyse for just that, and says when an earlier version of the app made them. Waiting patch choices are counted from the saved review state, so they show after a restart. The app also reopens on the page you left, with each results page's search text, filters, check boxes, tab and selected row as they were (a row is found again by what it shows, never by its position).
- **Fallout 4 Multiplexer Load Monitor** (`MultiplexerLoadMonitor.dll`, v0.1), an optional F4SE plugin that only observes. It shows and logs which stage of start-up or a load the game is in, and the file it was last seen opening or reading. Its sources are F4SE's messages, F4SE's Papyrus and Scaleform callbacks, and observing wrappers of the game's own file imports; it changes nothing. A small overlay in the game window's corner shows the stage, the current and previous item, and how long it has been on the current item. A watchdog notes silences in the log. The last observed operation is not a confirmed cause of a hang. See [docs/LOAD_MONITOR.md](docs/LOAD_MONITOR.md).

- Load Monitor 0.5: `Position` in `MultiplexerLoadMonitor.ini` places the overlay top left (default), top centre, top right, bottom left, bottom centre or bottom right of the game window, `Margin` pixels from its edges (default 12); it follows the window and stays inside it as the box grows.
- Load Monitor 0.4: `ToggleKey` in `MultiplexerLoadMonitor.ini` (default F10; any key with Ctrl, Shift or Alt, e.g. `Ctrl+X`) shows or hides the overlay at any time, also in the game, until pressed again. The key is only read, never caught: the game gets it too.
- Load Monitor 0.3: a bar under the overlay's text shows how much of the file being read has been read (a real measurement for that file, never a guess at the whole load; empty, with a note, when the game reads no file), and `FontSize` in `MultiplexerLoadMonitor.ini` (10 to 48 pixels) sets the overlay's text size, with the box, padding and bar scaling to it.
- `fo4mx startup-refs`: counts the placed references of every active plugin in load order from record headers (read only), optionally up to one record (`--at Plugin.esp:FORMID`), and writes `Multiplexer_StartupRefs.tsv` for a support request.
- Load Monitor 0.2: each silence note now shows which game threads use CPU and where the main thread is (module+offset call stack). Files are counted once however the game spells their path (0.1 counted each plugin three times). The package includes a commented `MultiplexerLoadMonitor.ini`.

**Tested (Load Monitor):** unit tests for its core; the DLL compiles without warnings. Run in game on the owner's load order through versions 0.1 to 0.5: it loaded, the overlay showed and followed the game window, the log showed after NewGame that the game reads almost nothing for minutes (the wait is in memory, not file loading; it turned out to be LooksMenu's character creation waiting for input), and its thread samples logged where the main thread was. The 0.5 `Position` setting and the toggle key are not yet confirmed by hand.

## 0.2.0-alpha-hotfix3 (27 Nov 2026) — Hotfix 3 for 0.2.0-alpha (includes Hotfixes 1 and 2)

**Install:** close the app, extract `Fallout4MultiplexerRenewed-v0.2.0-alpha-hotfix3-windows-x64.zip` over the 0.2.0-alpha folder and replace the files. It holds only `Fallout4MultiplexerRenewed.exe` and `fo4mx.exe`. Hotfix 2's licence files are not in it: install Hotfix 2 first if you have not (or skip them; the programs are the same either way). The app shows "v0.2.0 alpha · Hotfix 3". Then scan, compile and export again.

**Tested:** automated tests, and the owner's own files run through the app's code: every OMOD record of CombatRifle Receivers.esp decodes, the one with extra bytes keeps only those 7 zero bytes undescribed; Respawnable Legendary Bosses.esp's 43 placed NPCs decode completely; ghoulification.esm with its Program and HUDFramework scripts gives exactly one group (GHUL_Program and GHUL_HUDFramework, the two quests the 24 Nov build put into different outputs). Not yet a new build on the real load order.

Fixed
- **OMOD DATA with bytes past its own layout** (CombatRifle Receivers.esp: `mod_CombatRifle_Receiver_10mm` has 7 zero bytes after its last property). The whole subrecord used to stay undescribed, and its property count, read as a FormID, kept the plugin in the load order. Now the described part keeps its references and only the extra bytes stay undescribed; zero bytes cannot name a record, so the plugin compiles. Extra bytes that could name a record still keep it out.
- **Worldspace cell offset tables (OFST)** were copied into the output plugin unchanged. The table lists where each cell sits in the plugin file it was saved in, so in an output it points at the wrong place. It is now written as zeros (no offsets), as Bethesda's DLC and Creation Club plugins write it in their own worldspace overrides; the game then finds the cells itself. The overrides of the Commonwealth and Diamond City in the owner's build already had zeros; this covers mods that add a worldspace with its own table (Penns Woods has none).

## 0.2.0-alpha-hotfix2 (24 Nov 2026) — Hotfix 2 for 0.2.0-alpha (includes Hotfix 1)

**Install:** close the app, extract `Fallout4MultiplexerRenewed-v0.2.0-alpha-hotfix2-windows-x64.zip` over the 0.2.0-alpha folder and replace the files. It holds only what changed: `Fallout4MultiplexerRenewed.exe`, `fo4mx.exe`, `LICENSE` and `LICENSE.txt`. It includes everything in Hotfix 1, so it is the only hotfix to install. The app shows "v0.2.0 alpha · Hotfix 2". Then scan, compile and export again, install the new output package as before, and check the MCM menus in game.

**Tested:** automated tests; the fixes come from the owner's build of 24 Nov 2026, where these plugins stayed in the load order. Not yet a new build on the real load order.

Fixed
- **Plugins whose scripts find their records through one name** (a function such as `GetPluginName()`, or one name kept in a variable) stayed in the load order when the build put those records into two outputs: the rewritten name can point at only one (ghoulification.esm, MUTATION.esm and REPUTATION.esm on the owner's load order). With the Auto-Merger on, the compiler now keeps every record one such name finds in the same output plugin.
- **ACHR/REFR XHLP** (a health value, a float) was undescribed: Respawnable Legendary Bosses.esp's 3500.0 looked like a FormID and kept the plugin out. xEdit's Fallout 4 definitions do not list it either; it is now read as a number.
- When a subrecord's bytes are undescribed, the finding now gives the decoder's reason (for example why an OMOD DATA layout did not fit), so the layout can be completed from the report alone.

Package
- The download now includes `LICENSE` (the project's licence) and `LICENSE.txt` (the Mozilla Public License 2.0 notice for xEdit).
- Hotfix zips hold only the files that changed, at the release's own paths (Hotfix 1's zip had them in a subfolder, so extracting it over the release folder did not replace the programs).

## 0.2.0-alpha-hotfix1 (24 Nov 2026) — Hotfix 1 for 0.2.0-alpha

**Install:** extract `Fallout4MultiplexerRenewed-v0.2.0-alpha-hotfix1-windows-x64.zip` over the 0.2.0-alpha folder and replace the files (only `Fallout4MultiplexerRenewed.exe` and `fo4mx.exe` change). The app shows "v0.2.0 alpha · Hotfix 1". Then scan, compile and export again, install the new output package as before, and start a new game or load a save made with the build.

**Tested:** automated tests (a Vortex install whose Data folder holds only the earlier build's rewritten MCM config, its original only in Vortex's staging folder) and against the owner's build of 24 Nov 2026, whose report showed the problem; not yet a new build on the real load order.

Fixed
- **MCM menus showing "Missing plugins" after a rebuild (Vortex).** Vortex puts only the winning copy of each file in the Data folder. When the previous build's rewritten copies of scripts and configs were correctly deployed, the next scan found no original to read beside them and left those files out without a word: the plugins they name compiled without their references, the new package had no rewritten copies, and once it replaced the old one the mods' original configs named plugins that were switched off. On the owner's load order 212 files were affected (75 MCM configs, 96 F4SE configs such as RobCo Patcher and LooksMenu presets, 29 scripts and 12 INIs). The original is now read from Vortex's staging folder (`stagingPath` in vortex.deployment.json), so the rebuild rewrites them again.
- When no original can be read at all, the plugins the earlier copy was made for stay in the load order with the reason given (fail closed), instead of compiling with the file unseen.

## 0.2.0-alpha (24 Nov 2026)

**Tested:** build verified on 22 Nov 2026 (Vortex, Fallout 4 1.10.163, 2,270 plugins: 1,401 compiled into 7 outputs and a patch, 310,224 new FormIDs, 0 validation errors, written plugins verified, Apply to Game switched the load order over). In game: first session (about 9 minutes from a save, normal quit, all 421 archives loaded, no Papyrus failures tied to compiling); a second build with every setting on (1,668 compiled) ran a new game for about 30 minutes without a crash, all 689 archives loaded. A third build the same night (1,668 compiled into 5 outputs and a patch, 791,783 new FormIDs, 0 validation errors, 153 full and 623 light plugin slots) started a new game and played through character creation and Vault 111 into the Commonwealth (about 21 minutes, six saves, normal quit): all 689 archives loaded, no script property pointed at a missing record in the outputs, and the script errors on output records are ones the source mods also have. A baseline comparison without the build is still to follow. On 24 Nov 2026 Switch Back restored the original plugins on the same real install. The changes added on 24 Nov (Check a Mod, the relinked MCM form check, merged and carried changes in Check a Mod, the searchable plugin filter, Winner for Listed, and the Check Startup fixes) are covered by the automated tests and were run against that session's logs, but not yet by a new build on the real load order.

Safety and testing
- Presets from least to most change: **Safest** (the first-run default), **Recommended**, **Advanced**; an alpha notice on the Compilation page.
- **Ready to Test?** before Apply to Game: validation, export, plugin slots, your newest save, F4SE, a crash logger.
- **Switch Back** undoes the last Apply to Game in one click.
- **Check a Save** says whether a save would lose anything with the load order or the next build.
- FormID Stability and Returning Plugins stop a rebuild that would cost saves their records.

Diagnostics
- Crash logs (Buffout 4) and Papyrus logs name the original mod behind compiled records; readings warn when a log is older than the build.
- Support bundle: one zip with the reports, logs, readings and load order, personal details removed.
- Build comparison: what a rebuild changes against the previous build.
- Check Startup (Diagnostics): which start-up quests of the build ran or could not attach, the message boxes they hold, popups that found no message, and the MCM menus whose required plugin was relinked, from the Papyrus log, MCM.log and f4se.log's load order. `fo4mx startup-check`.
- Check a Mod (Diagnostics): for a mod that doesn't seem to work, the later plugins that overwrite its changes (and its patches' changes), with the records, the patch that held them until then, and what to do. `fo4mx overwritten`.
- Auto-Merger: every rewritten `Plugin|FormID` pair (MCM configs included) is checked to name the same record as before, by type and Editor ID, against the build's map and the records the outputs hold; a mismatch keeps the plugin out. The report says how many pairs were checked.
- Check a Mod counts apart the changes a build's merge keeps (lists and other merged fields), which are lost only without a build.
- Check a Mod also counts apart the changes the last build carried with the Compatibility Patch option.
- Conflicts: **Winner for Listed** makes the plugin chosen in the Plugin filter win every listed record it takes part in when compiling (the per-record "Winner when compiling" choice for a whole list, after a confirmation), or puts them all back to automatic.
- Conflicts: the Plugin filter is a search. Type any part of a plugin's name to see the plugins that match. The Check a Mod picker searches the same way.
- Check Startup reads the plugin list f4se.log has after loading a save (not only after saving one). Without a load order it no longer counts every quest as holding a message box.
- The User Guide explains the Faster Loose Files warning that appears while the Diagnostic Recorder is installed (harmless: the recorder passes every file open on).

Faster
- An app update keeps the build cache's parts whose code did not change (plugin index, references, conflicts, merges, each versioned by the code that produces it), instead of deleting the whole cache; the results database keeps the last build's record. Damaged entries are recomputed; an unreadable cache file is set aside and recreated.
- Compile anyway (FormID changes accepted) keeps the compilation that just stopped instead of compiling again, when nothing else changed since; any other change compiles again.

Scanning
- Scan asks what to read, with the counts: what the game loads (always what the build uses) or also a preview of inactive plugins (would it compile, what would it conflict with). Settings → Scan; `--scan-scope`.
- Inactive plugins are hidden on the Plugins page until *Show inactive plugins* is on.

Conflict Centre
- Accept Automatic for one record or for every waiting one; a Review column and filters for records waiting for you and records with your choices; manual choices confirmed as saved; a roomier list.
- Applying a build to the game is no longer reported as a change that needs a rebuild.

Compiling
- More plugins compile: plugin INIs, unused masters (placeholders), LOD billboards, constants and cross-script calls in scripts, Master Redirection (experimental).
- Precombined Cell Check (read only) for new cells with precombine or previs data.
- About ten times faster analysis on large load orders; readers refuse damaged files instead of crashing.

Fewer files
- Each export writes its reports as three files in `Multiplexer Reports\` instead of eighteen: `Multiplexer Report.html` (every report, with a contents bar), `.txt` (the same as plain text) and `.json` (every row). The Reports page still exports a single report in any format.
- A smaller download: the Windows package leaves out libraries the app never uses (OpenGL and Direct3D shader compilers, unused database drivers) and carries the Visual C++ runtime as three DLLs instead of its 25 MB installer. CI starts the packaged app on its own before publishing, so a missing DLL stops the release.

Interface
- Dashboard steps are the actions; plugin slots; the status bar shows step n of N and the time left; the build status updates while the app is open.
- Diagnostics organised by situation; Validation explained in the User Guide.

## 0.1.0

First public code: scan, analyse, compile and export for Mod Organizer 2, Vortex and manual installs; reports; Diagnostic Recorder; Auto-Merger. **Tested:** builds on real load orders (see docs/RECORD_HANDLING_AUDIT.md); in game: early results only.
