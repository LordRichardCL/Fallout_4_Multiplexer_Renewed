# Fallout 4 Multiplexer Load Monitor

`MultiplexerLoadMonitor.dll` is an F4SE plugin that **only watches**. It logs and shows which part of the start-up or a load the game is in, and which file it was last seen working on, with the game's memory use beside it. It is for narrowing down a long load or a hang. It changes nothing: not the load order, records, archives, file loading, engine limits or saves. Every call it observes is passed on with the same arguments, and the game gets back the same result and error code.

> **LAST OBSERVED OPERATION != CONFIRMED CAUSE OF HANG.**
> The monitor sees F4SE events and the game's file activity. Most of the game's work happens in memory: building forms, linking references, loading cells and running scripts. While that work goes on, no file is opened or read, so nothing here can see it. When the game goes quiet, the last item shown is where activity **stopped being visible**. It is not proof of what the game is stuck on. Use it to choose what to test next, for example by removing that plugin and loading again.

## Install

The Load Monitor is a mod of its own on Nexus Mods, separate from Fallout 4 Multiplexer Renewed: the app does not include, package or download it. Install its zip with your mod manager like any other mod, and start the game through F4SE. The app then finds it, reads its log and records load times per build. Without it, everything else in the app works the same.

By hand: copy the files in the zip's `Data\F4SE\Plugins` (`MultiplexerLoadMonitor.dll`, and optionally `MultiplexerLoadMonitor.ini`, see Settings) into `Data\F4SE\Plugins\` in the game folder. Builds from the source are on GitHub: the *MultiplexerLoadMonitor* download of a build, and its own zip in each release.

The log is written to `Documents\My Games\Fallout4\F4SE\MultiplexerLoadMonitor.log` at each start, beside the Archive Loader's, the Diagnostic Recorder's and F4SE's own logs; the earlier logs and the load times file are in the same folder. Only if that folder can't be written to does the log go beside the DLL (`Data\F4SE\Plugins`). Up to 0.9.0 the log was beside the DLL; 0.9.1 moves the load times file over the first time it runs, and the app still reads the older logs in either folder.

To remove it, delete the DLL (or the mod). It leaves nothing behind except its logs and its load times file.

## One edition (0.8)

Up to 0.7 there were four DLLs: the standard one, ExclusiveFS (drawn in the game's picture), Memory, and Memory ExclusiveFS. From 0.8 there is one, `MultiplexerLoadMonitor.dll`, that does all of it:

- **Memory is always read** (`Memory=0` turns it off).
- **The overlay is drawn in the game's picture only when `Fallout4Prefs.ini` asks for exclusive full screen** (`DrawInGame=auto`). In windowed and borderless it is its own small window, which keeps counting while the game hangs. `DrawInGame=1` always draws in the picture, `DrawInGame=0` never does (then the swap chain is not wrapped at all).
- **Remove the 0.7 editions.** `MultiplexerLoadMonitorExclusiveFS.dll`, `MultiplexerLoadMonitorMemory.dll` and `MultiplexerLoadMonitorMemoryExclusiveFS.dll` rank themselves above the new one, so with one of them installed it runs and 0.8 stays off (its log then says `staying off`). The app's Load Monitor card names the old editions your mods install, and **Remove Old Editions…** deletes them.

### Drawn in the game's picture (exclusive full screen)

In exclusive full screen the window overlay can't appear, because Windows shows only the game's own picture. The monitor then draws the same box **into the game's picture** instead:

- **What it adds is a hook into the game's rendering**, made only in this mode. It wraps the swap chain's `Present`, the call that shows each finished frame. Before each frame is shown, it copies the box onto the frame, then calls the game's `Present` with the same arguments and returns its result. The copy sets no shader or render state. The swap chain is found by wrapping Fallout4.exe's import of `D3D11CreateDeviceAndSwapChain`. If the game has no such import, it is found with a small swap chain of the monitor's own, 3 s after the game window appears. Works with ENB and ReShade, whose `d3d11.dll` is the one used. The log has `In-game overlay:` lines.
- **The toggle key** (F10 by default) works there too.
- **Limit: when the game hangs, the box freezes.** The picture changes only when the game shows a new frame, so during a hang the last frame stays on screen with the box as it was. The log keeps being written. To watch a hang as it happens, borderless windowed keeps counting.
- **Not drawn** when the game's frame is in HDR (16-bit float) format or uses multisampling. The log says which. Fallout 4 normally uses 8-bit colour, which is supported (10-bit too).
- The box is opaque (the window overlay is slightly see-through).
- Virus scanners may like this hook less than the rest, which is why it is made only when needed.

### Memory use alongside the load

Memory use tells a slow or failing load on a large load order apart: is the game still building something in memory, running out of RAM, or short of page file?

- **What it reads, about once a second, all from Windows.** Nothing more is hooked, and the game's own memory manager is not touched.
  - The game: **committed memory** (private bytes: what counts against RAM plus page file) and its peak, the **working set** (what is in RAM) and its peak, and the handle count. The working set can be larger than committed memory: it also counts files the game has mapped into memory, such as archives, which Windows can drop and re-read at any time.
  - The system: **free RAM**, and the **commit charge** against the **commit limit** (RAM plus page files).
  - **Video memory**: the game's use of the graphics card's memory against the budget Windows gives it, from game data ready on (Windows 10 and later; the log names the graphics card).
- **What it adds to the log and the overlay**
  - A `Memory:` line in the overlay, and in the log at each stage and every 5 s during loads, beside the read summaries.
  - With each silence note: what committed memory did since the silence began. *Grew* means the game is still working in memory (building forms, cells, scripts), even though no file is being read. *Did not change* means it is not allocating: it is computing or waiting, and the thread samples that follow tell which (a thread near 100% is computing).
  - At game data ready, the main menu and each loaded save, each covering the time since the previous one: **memory growth by the plugin or archive being read at the time** (the 15 largest, e.g. `BigMod.esp +1.2 GB (4 s)`), and **memory by stage** (committed at its start and end, and its peak).
  - **Warnings**, once each time a limit is crossed (not again while the value hovers at it): the system's commit charge near its limit (Windows can soon refuse the game memory; a larger page file raises the limit), free RAM low (Windows is paging, loads slow down), video memory at its budget (textures move to system memory, which stutters).
- **Growth by file is by time, not proof.** Each second's change in committed memory is put against the plugin or archive the game read in the last 3 seconds. Loose files are left out: the game reads some, like the main menu music, now and then for minutes. Most of what a plugin's records use is built after its file is read, often while the next file is being read, so treat the list as where to look, not as each mod's memory use. Growth while no plugin or archive was being read is listed under the stage.

## Earlier sessions' logs (0.8)

Each start moves the previous log into `MultiplexerLoadMonitor Logs\` beside it, named by when it was written (`MultiplexerLoadMonitor 2026-12-19 14-10-05.log`), and keeps the newest `KeepLogs` (5 by default; 0 replaces the log as before). So the log of the session that hung is still there after you start the game again to check.

## Load times (0.8)

Each start-up (from the process starting to the main menu) and each save load (from `PreLoadGame` to `PostLoadGame`) is written to the log (`Load time: …`) and appended to `MultiplexerLoadMonitor Load Times.tsv` beside the log: when, what, how long, the save's name, the peak committed memory and the monitor's version. The overlay shows how long the last one took while the next one counts up (*Starting for 1 min 12 s (last time 2 min 5 s to the main menu)*). The app's **Build History** gives each exported build the typical start-up and save load time recorded while it was the build in the game, so a build that made loading slower stands out. `LoadTimes=0` turns this off. Once the file passes 256 KB it is cut to its newest 1,000 lines.

## The mods behind each output, in the overlay (0.8)

With each export, when the Load Monitor is installed, the app writes `Documents\My Games\Fallout4\F4SE\MultiplexerLoadMonitor Names.tsv`: each output plugin of the build with the plugins most of its records come from. The monitor reads it at start (the log says so), and while the game reads an output plugin the overlay adds a line: *Mods in it: TheSewers.esm, Weapons.esp, … (+3 more)*. It describes the latest export; if the game runs an older build, the names can be off.

## In the app (0.8)

- **Diagnostics → Read Load Monitor Log** (and the Load Monitor card's **Read Log**, and `fo4mx load-log [FILE] [--times]`) reads the newest log in plain words: how the session ended, the stages with how long each took, the longest silences with what was last observed, what the threads were doing and (Fallout 4 1.10.163) what the game itself was doing, by the names of its functions, memory warnings and growth, the load times, and, for output plugins of a Multiplexer build, the mods their records come from.
- **The Load Monitor card** says whether your mods install it (and from which mod), names old editions left installed, says whether the overlay will be drawn in the game's picture or as a window (from `Fallout4Prefs.ini`), and gives the last load times.
- **Where the loading time went, by plugin.** The reading ranks the plugins by the time each was the one read most (from the 5 s read summaries) plus the silences after it, so a plugin the game spends a minute on stands out. It is by time, not proof: most of a plugin's work is done in memory after its file is read.
- **Compare Sessions…** (and `fo4mx load-log --compare [A.log B.log]`) puts two sessions side by side, by default the one before the newest and the newest: each stage's time and the change, the time to the main menu, the silences new in the later one, the slowest plugins with the earlier session's time, memory warnings and load times.
- **A build that made loading slower** is named in Build History and on the Dashboard (and by `fo4mx history`): when the latest exported build's typical start-up or save load is at least a quarter, and 10 s, slower than the build exported before it with load times, with the plugins it added, updated, compiled for the first time or returned. The slower cells are marked in Build History.
- **After the game closes**, the app (while it is open) checks the newest log every 20 s. When a new session ended in a hang or a likely crash, it offers to read it; for a crash, the crash log written within 5 minutes of the log's end is read with it. A session that closed normally is not offered.
- **Ready to Test?** warns about a 0.7 edition left installed, says where the monitor's logs will be (Mod Organizer 2's overwrite, or Data\F4SE\Plugins), and with 500 plugins or more recommends it when it is not installed.
- **The support bundle** includes the newest log and the two before it, the load times file, any 0.7 editions' logs, and the reading (`load monitor.txt`).
- **0.9 readings** (the file inside an archive, missing files, loose overrides, file access, video memory, loading during play) and the time line with its HTML report: see the section above. Names of files need the load order scanned in the app; without a scan the reading says so.

## File access, loading during play and the report (0.9)

The monitor still only watches Windows calls the game makes (opening and reading files) and Windows' own counters; nothing in the game is changed.

- **The file inside an archive.** For each archive it keeps where the last read started. A silence note is followed by `Last archive position: SomeMod - Textures.ba2 at byte 123456789`, and the app (with the load order scanned) names the file whose data is there: *In the archive: textures\somemod\rock_d.dds (in SomeMod - Textures.ba2, from SomeMod)*. The game reads 64 KB at a time, so when several files are stored in that block it says *one of …* (0.9.7).
- **Files not found.** Each file the game asked for under `Data` that was not there is logged once (`Not found: Meshes\Gone\x.nif`, up to 5,000). The game also looks for loose files that it then finds in an archive, so the app counts a file as missing only when no archive or mod provides it, and only for assets (meshes, textures, materials, sounds, animations, scripts, interface files; not Strings files or INIs). The reading groups them by folder, which usually names the mod.
- **Loose files.** With `LooseFiles=0` (the default) each loose file opened is now named once (`Loose file: …`, up to 5,000) instead of only counted. The app lists, by mod, the loose files that replace a copy an archive also has (*Old Patch: 120 files over SomeMod - Main.ba2*). Leftovers from an older version of a mod are a common cause of crashes and missing walls.
- **File access.** At game data ready, the main menu and each loaded save: `File opens: N, average X ms, slowest Y ms (path)` and `Reading speed: D: 110 MB/s (2.6 GB read, 23.6 s inside reads; …)`, per drive. The reading says when opening files is slow (2 ms or more on average, which usually means antivirus scanning each file: exclude the game and mods folders) and when a drive with at least 512 MB read reads under 150 MB/s, like a hard disk. Reads served from Windows' file cache count as fast, so a slow figure is meaningful and a fast one may be the cache.
- **Video memory.** The monitor has read video memory against the budget Windows gives the game since 0.7 (it is in each `Memory:` line, with a warning at 95%). The reading now gives the largest use with when and in which stage, and says when it came within 10% of the budget.
- **Loading during play.** F4SE does not say when a loading screen starts or ends during play, so after a save has loaded the monitor times bursts of reading from plugins and archives: a 5 s window with at least 24 MB read starts one, a window under 4 MB ends it, and bursts of 4 s or more are logged (`Loading during play: 14.0 s, 340.0 MB read (from +316.0 s); most from …`) and written to the load times file as *in play*. Build History has an **In play** column with the typical one per build. They are timed from file reads, not from the loading screen itself; walking through a texture-heavy area can also count as one.
- **Progress in the overlay.** While starting or loading a save, the overlay says how far along it probably is from the last load of the same kind (*Starting for 1 min 12 s (last time 3 min 10 s to the main menu: about 37%)*), and how much longer it is taking once it passes that.
- **The time line and the report.** The app's Load Monitor reading has the session on a time line above the text: the stages, silences (orange), hangs (red), loading during play (blue), what was read in each 5 s summary (bars) and the committed memory (a line); pointing at it says what is there. **Save Report (HTML)…** (and `fo4mx load-log --html FILE`) writes the time line and the reading as one web page to share on a forum or Discord.

## Helping with a load that hangs (0.9.6)

- **The F4SE mods in use.** Once F4SE has loaded its plugins, the log lists the DLLs loaded from `F4SE\Plugins` with their versions (`F4SE mod: Addictol.dll 1.9.0`), read from memory. The app's Compare Sessions shows which ones only one session had, and which have another version.
- **The order of the saves.** `Save order: Save126 (QASmoke, level 50), first save loaded since the game started`, or `loaded after …`. The place is named because the game uses a save's number again after an earlier save was loaded.
- **Loads that never finished.** The load times file gets a line when a save starts to load, so the next session knows when a load never ended. `Save history: …` says so at the start, when that save is loaded again, and when it then loads in another order. A load that never finished means the game crashed or was closed during it; the monitor can't tell which.
- **Quick checks.** While a save loads, the threads are also sampled after 5, 8 and 11 seconds without activity (`Quick check: …`), before the first note at 15 seconds. The reading speaks of being stuck only when the same DLL was found for 45 seconds or more.
- **Advice in the overlay.** After 15 seconds of silence during a save load, the overlay says how much longer to wait for a useful log, and after 2 minutes that the game can be closed. It is only about the log: a slow load can still finish.
- **The short report.** `MultiplexerLoadMonitor Report.txt`, beside the log, is one page to paste when asking for help: the saves and how each load went, where it went quiet, what the threads were doing and how sure that is, and the F4SE mods. Folder paths and the character's name are left out. It is written by the monitor's own thread when something in it changes, and the last session's is kept as `MultiplexerLoadMonitor Report (last session).txt`. `Report=0` turns it off.

## More detail: what is needed, and what is read (0.9.7)

`Detail=1` in the ini, on by default since 0.9.9. It works in its own low-priority thread: at start it reads the first few KB of each plugin, and while a save loads it reads the save's plugin list and notes which parts of the archives are read. With `Detail=0` that thread isn't started. An ini kept from 0.9.7 or 0.9.8 still says `Detail=0`.

- **What the plugins need.** Before the game reads its plugins, the monitor reads the masters of each plugin that `Plugins.txt` switches on, and logs the ones that aren't loaded: `Plugin needs: B.esp needs ammo.esl (not in Data)`, or `(in Data, but switched off)`. A plugin that is switched on but not in Data is logged too. Plugins.txt and Fallout4.ccc are read as the game process sees them, so Mod Organizer 2's profile is the one used. If Plugins.txt can't be read, only plugins missing from Data are named.
- **What the save needs.** When a save starts to load, its own plugin list is read from the save file: `Save needs: Save110 (Commonwealth, level 48): 2 of the 755 plugins it was made with not loaded: …`. This is what is behind the game's "content no longer present" question. Both lists are also in the short report.
- **What is read from the archives.** With `Compact=0`, while a save loads, each part of an archive the game reads is noted, and written about twice a second: `Archive reads: SomeMod - Main.ba2 | 1F0000+20000` (where, and how much, in hex). The app, with the load order scanned, names the files there with their mod, lists the skeletons and the last files read, and saves the whole list as a table (**Save File List…**). `TrackReads=0` turns this part off too.

- **What F4SE mods stored with the save (0.9.8).** F4SE keeps mods' own data in a `.f4se` file beside each save and hands it to them as the save loads. `Mod data in the save: Save100 (Commonwealth, level 48): 12.3 MB from 14 F4SE mods: …` lists each mod's share, largest first, marks 10 MB or more as LARGE (this monitor's own choice, not a limit of the game's), and says when a mod's data doesn't add up. F4SE knows mods only by a short code each one chose, such as `F4EE`, so some have to be matched to a mod by hand.

What it can't tell:

- The game reads archives 64 KB at a time. Small files stored in the same block can't be told apart, so the app says *or a file beside it*.
- A file the game already had in memory isn't read again, and a file in no archive is never read. A file that isn't listed was not necessarily missing. The game looks files up in a list of its own, so a missing mesh leaves no trace here; seeing that would need a hook inside the game, which this monitor doesn't do.
- The game doesn't say which plugin asked for a file.

## The compact log (0.10.0)

`Compact=1` (or `true`) is the default. In a full log about nine lines in ten name one opened or missing file each, which made players' logs 400 to 570 KB. The same five logs come to 35 to 73 KB as compact ones. `Compact=0` (or `false`) writes the full log exactly as before. An ini from an earlier version has no `Compact` line, so it gives a compact log.

What a compact log keeps in full: stages, load times, the order and history of saves, F4SE mods, what plugins and saves need, mod data, silences and freezes with their thread samples and readings, warnings, file access, and loading during play.

What is shorter in it:

- **Files opened.** Only the last 20 are named, always at the end of the log under `-- The last files opened …`, so a log cut short by a crash still ends with them. Before a note about a silence, a freeze or a refused save they stay in place. The lines there are older than the ones above them; the times say so.
- **Loose files** are counted by folder (`Loose files by folder: …`), and files looked for and not found by type (`Not found and not listed: …`). Missing meshes, textures, sounds, scripts and the like are still named, up to 300.
- **Plugins** that are switched on are listed on a few long lines (`Plugins switched on, 1 to 130 of 748: …`), with `Detail=1`.
- **Archive reads** (`Detail=1`): only the last 200 before each of those notes.
- **Memory** is logged every 30 seconds instead of every 5 while loading, and at once when the game's memory moves by 1 GB or its video memory by 5% of the budget. `Still running` is kept every 10 minutes. The newest of either is always at the end.

The log says near its top that it is compact and how to get a full one, and so does the app's reading. For *which loose files replace an archive's copy* and **Save File List…** it needs a full one.

## Reads that can't be seen, and the save itself (0.9.8)

- **Another mod reads the files.** Some mods replace the way the game reads files. The monitor then sees files opened but not read, and a silence may be a load that is still going. The log and the report say so (`File reads: the game's file reads can't be seen in this session …`), with the DLL that took over when that can be told. The app says it for older logs too.
- **What was read during a silence.** Each note about a silence is followed by `Read by any route during this silence: …`, from Windows' own count for the whole process (nothing more is hooked). Hundreds of MB mean a slow load; next to nothing means that it isn't waiting for files. Files mapped into memory aren't in that count.
- **The save file.** While a save loads, reading its `.fos` file counts as activity: `Save file opened: …` and `Save file closed: …, 12.3 MB of it read in 0.4 s`. Earlier editions looked for `.ess` and never saw it. The saves the load menu opens for its list aren't logged.
- **A hint in the report.** After a load that never finished, the short report suggests one more try with `Detail=1` when `Detail=0` is set.
- **For the mod author (0.9.9).** When the game went quiet or froze with a thread at work in a mod's DLL, the short report has a part to paste into a bug report: the DLL and its version, the game and F4SE versions, up to five exact places in the DLL with what called it, and the other mods on the way there. The author can look the places up only with that exact version. It is where the game was, not proof of a fault.

## What can be observed (research for v0.1)

The mechanisms were checked against the F4SE source (`PluginAPI.h`, `Hooks_Papyrus.cpp` and `Hooks_Scaleform.cpp`, in F4SE 0.6.23 and the current 0.7.x). Timings come from the Multiplexer Archive Loader's start-up trace on a real load order of 2,587 plugin files.

| Event | Observable? | Method | Requires hook? | Earliest point | Risk / limitation |
|---|---|---|---|---|---|
| ESP/ESM/ESL loading | **Partly.** Opening a plugin file and reading from it are seen. Parsing the records in memory is not. | Wrap Fallout4.exe's `CreateFileW`/`CreateFileA` import, plus `ReadFile` and `CloseHandle` to attribute reads. | IAT wrapper of kernel32 imports. No game code is patched. | Plugin files start opening about 14 s after F4SE load. F4SE plugins load before that. | Plugin files were opened within about 5 s, then the game spent about 170 s with no new opens. Whether that time shows up as reads is what v0.1's read counts will tell. If the game reads by memory mapping or by calls that bypass the import, the counts stay at zero and the log says so. |
| Individual plugin names | **Yes**, when the file is opened or read. | The file path of `CreateFile`. | As above. | Each plugin's first open. | The name is the file being opened or read. That isn't necessarily the plugin whose records the engine is processing at that moment. |
| BA2 loading | **Partly.** Opening and reads are seen. Registration in the engine's archive list is not. | As for plugins. | As above. | The first archive opens about 6 s after F4SE load, on the main thread. | Reading a texture or mesh from an archive later in the game is also a "read". Read summaries are only logged during start-up and loads. |
| Individual BA2 names | **Yes.** | As above. | As above. | Each archive's first open. | Reopens share one set of counters per file. |
| Main menu initialisation | **Yes**, as F4SE milestones. | F4SE messages: `InputLoaded` ("right before the main menu initializes"), then `GameLoaded`. Also the first Scaleform menu movie. | F4SE messaging. F4SE's Scaleform callback, called once for each menu movie. | `InputLoaded` / the first menu movie. | Which menu a movie belongs to isn't read: that would need GFx structures. The monitor counts the movies. Registering the callback adds an empty `f4se.plugins.MultiplexerLoadMonitor` object to each menu, as every Scaleform-using F4SE plugin does. `MenuMovies=0` turns this off. |
| Papyrus initialisation | **The VM's creation, yes. The scripts' own initialisation, no.** | F4SE Papyrus interface `Register`. F4SE calls it from its hook on the game's native-function registration, after the VM exists. | F4SE's own hook. The monitor adds none. | When the VM is created. | Individual script `OnInit` events are only visible in `Papyrus.0.log` (with logging on) or through engine event sinks. Those need CommonLibF4 and the Address Library, which v0.1 doesn't use. |
| Save loading | **Start and end, yes.** | F4SE `PreLoadGame` (with the save path) and `PostLoadGame` (with success or failure). The `.ess` file's open and reads. | F4SE messaging, plus the IAT wrapper. | `PreLoadGame`. | What happens between the two messages (reading change forms, loading the cell) is inside the engine. |
| New game | **Start yes; end worked out.** | F4SE `NewGame`. The end (0.9.4): at least 20 s later, under 4 MB read for 10 s and the game window answering, or the game saving. | F4SE messaging. | `NewGame`. | F4SE sends no message when a new game finishes loading the world, so the time it was loaded is an estimate; the log says how it was decided. |
| Cell/world loading | **Not in v0.1.** | Needs the engine's cell events (for example `TESCellFullyLoadedEvent` / `BGSActorCellEvent` sinks) through CommonLibF4 and the Address Library. | Engine event sinks, which need game addresses. | — | Planned for a later version once verified against CommonLibF4. Meanwhile, reads from archives during a load show that the game is still fetching assets. |

## Design

- **Event sources**
  - F4SE messages.
  - The F4SE Papyrus and Scaleform callbacks.
  - Wrappers around four of Fallout4.exe's own kernel32 imports: `CreateFileW`, `CreateFileA`, `ReadFile` and `CloseHandle`.

  This is the same technique the Multiplexer Archive Loader uses: it doesn't depend on the game version, and it works alongside other DLLs that wrap the same imports, because each wrapper calls the one it replaced. The monitor uses no game addresses, no game structures and no code patches.
- **Shared state** (`MonitorCore.hpp`, unit-tested on every platform). One lock-protected record holds:
  - the current stage and when it started;
  - the current item and when it became current;
  - the previous item;
  - the last completed event;
  - the last plugin and the last archive;
  - the time of the last observation.

  **Stages change only when an event is observed, never because time has passed.**
- **Files.** Plugins, archives and saves are tracked. Loose files under `Data` are only counted unless `LooseFiles=1`, because there can be many thousands. Each tracked file keeps atomic counters for opens, reads and bytes. Reads are matched to files by handle under a shared lock, so the game's reading threads don't wait on each other. Each file's first open is logged once. Individual reads are never logged: a summary is written every 5 s during loads, listing the files read most.
- **Watchdog thread.** While the game is starting or loading, it logs a note after 15 s with no observed activity, then at longer and longer intervals. The note gives the stage, the last item, the previous item, the last plugin, the last archive and the "not a cause" warning. When activity resumes, it logs how long the silence lasted. Since 0.9.2, reads of streamed sound (`.xwm`, `.wav`, `.fuz`: the main menu's music, voices) are not activity: the main menu's music plays on while the engine builds its data, and used to hide that silence. Opening such a file still counts, and a 5 s summary of nothing but streamed sound ends in *(streamed sound only: not counted as loading)*.
- **Overlay**
  - It is its own click-through window that never takes focus, in the top-left corner of the game window.
  - Its own thread draws it with GDI, so it keeps counting when the game stops responding. It stays visible when Windows replaces the hung game window with its "not responding" ghost.
  - It appears once the game window exists, which is the sign that rendering has started. Until then, everything is in the log.
  - It hides when another program is in front, and 10 s after the main menu is reached or a save has loaded. After `NewGame` it stays, because no event says the world has loaded.
  - **It needs windowed or borderless windowed mode.** In exclusive full screen, Windows sends only the game's own picture to the screen, so no other window can appear over it: not this overlay, and not even with `Overlay=1`. With `Overlay=1` it shows only for a moment at start-up, while the screen mode changes. The toggle key (`ToggleKey`, F10) doesn't bring it back either: it still switches the overlay on and off, but Windows keeps it out of sight. Alt+Tab doesn't bring it back: the overlay only shows while the game is in front, and in front the game is full screen again (while you are away, the game is minimised and the overlay hides). `Overlay=auto` doesn't start it at all when `Fallout4Prefs.ini` asks for exclusive full screen. To see it while loading, use borderless windowed, or let the monitor draw it in the game's picture (`DrawInGame=auto` does when exclusive full screen is set): in `Fallout4Prefs.ini`, `[Display]` `bFull Screen=0` and `bBorderless=1`, or the launcher's *Windowed* + *Borderless* options. The log has everything the overlay shows, in any mode.
- **Log.** Lines are written without forcing each to disk: Windows keeps written data when the game hangs or is ended. Milestones and watchdog notes are flushed. Times are computed in integer milliseconds, because the game changes the floating-point settings of its threads.
- **Thread samples** (v0.2). Each silence note is followed by two lines. The first lists which of the game's threads used CPU over one second. The second gives where the main thread, and the two busiest other threads, are in the code: a call stack written as module+offset (`Fallout4.exe+0x…`, `SomeMod.dll+0x…`), like a crash log. This tells you whether the game is computing inside Fallout4.exe, waiting in Windows (`ntdll.dll`, `KERNELBASE.dll`), or inside a mod's DLL. A thread is suspended only long enough to read its registers: nothing is allocated and no lock is taken while it is stopped. Its stack is walked after it runs again, and only the memory above its stack pointer is read, guarded against bad memory. An offset in Fallout4.exe names a place in the game's code. It does not name a mod. `ThreadSamples=0` turns this off.
- **Shutdown.** When the process exits, a last line is written and the log is closed. If the DLL were ever unloaded before the process ends, the game's imports are put back first.

The overlay shows:

```
Multiplexer Load Monitor
Stage: Opening plugin files
Current: Reading Dummy_Plugin_05.esp (120.4 MB of 189.7 MB read so far)
Previous: Opened plugin PennsWoods.esp
On current: 12.3 s   No new activity: 6.0 s
Last observed is not a confirmed cause
[██████████░░░░░░  Dummy_Plugin_05.esp: 63% read  ]
```

"Read so far" is what the game asked for, not progress: a file can be read more than once, or out of order.

The bar at the bottom (0.3) fills with how much of the file being read has been read, against the file's size. That's a real measurement for that one file, not a progress bar for the whole load: nothing tells how much of a load is left. When no file is being read, the bar stays empty and says "No file being read: the game is working in memory", rather than moving. A file read more than once shows 100% with "(parts read again)".

`FontSize` (10 to 48 pixels, default 14) sets the text size. The line height, padding, bar and width all follow it. The box widens to fit its longest line and never shrinks back, so it doesn't jump about while text changes. It's never wider than the game window.

## Settings

All settings are optional. Those that are 1 or 0 can also be `true` or `false` (0.10.0). They go in `MultiplexerLoadMonitor.ini`, next to the DLL:

```ini
[Monitor]
Overlay=auto        ; auto (a window when windowed or borderless; drawn in the game's picture in exclusive full screen), 1 = always, 0 = never
LooseFiles=0        ; 1 = also track reads from loose files under Data (many lines); each loose file is named once either way (0.9)
TrackReads=1        ; 0 = only opens, no read observation
MenuMovies=1        ; 0 = do not register the Scaleform callback
QuietSeconds=15     ; no observed activity for this long while loading: a log note
SummarySeconds=5    ; interval of the read summaries during loads
ThreadSamples=1     ; with each silence note, log thread CPU use and where the main thread is
HeartbeatSeconds=60 ; after a load, a "still running" line this often (10 to 3600; 0 = off)
FontSize=14         ; overlay text size in pixels (10 to 48); the box and its bar scale with it
ToggleKey=F10       ; shows or hides the overlay at any time (e.g. F10, Ctrl+X, Ctrl+Shift+M); none = no key
Position=TopLeft    ; TopLeft, TopCenter, TopRight, BottomLeft, BottomCenter or BottomRight
Margin=12           ; pixels from the game window's edges
DrawInGame=auto     ; draw the overlay in the game's picture: auto (only in exclusive full screen), 1 = always, 0 = never
Memory=1            ; read memory use (0 = off)
KeepLogs=5          ; earlier sessions' logs kept in "MultiplexerLoadMonitor Logs" (0 to 50; 0 = replace the log)
LoadTimes=1         ; write each start-up and save load time to "MultiplexerLoadMonitor Load Times.tsv" (0 = off)
Report=1            ; the short report beside the log (0.9.6); 0 = not written
Detail=1            ; what the save and the plugins need, and the files read from archives while a save loads (0.9.7); 0 = off
Compact=1           ; a compact log: files opened are counted, only the last ones named (0.10.0); 0 = the full log
```

The toggle key (0.4) shows the overlay at any time, also in the game after a load, or hides it, until it is pressed again. The monitor only reads the key's state while the game is in front: it never catches the key, so the game gets it too. That's why the default is F10, which Fallout 4 doesn't use. Ctrl is sneak by default, so Ctrl+X also crouches. With `Overlay=0` there is no overlay, and the key does nothing.

## Reading the log

- `Started: …` (0.9.3) is the date and time the session started; the other lines carry only the time of day. The app says when a log is from an earlier day (with the file's date for older logs) or written by an older monitor than the one it was made for, so an old log left beside an old DLL is not taken for the latest session's.
- `Stage: …` lines are milestones, each with the event that caused it. `Stage: Save load failed` is a save the game refused: the app lists each one, how soon it was refused, whether a message box opened right after (usually *This save relies on content that is no longer present*) and whether the same save then loaded. When that save is still in the saves folder, the reading has **Check Refused Save**, which runs Check a Save on it: the plugins it needs that are missing, and what it loses with the build.
- `Stage: In a new game` (0.9.4) is a new game taken as loaded, with the reason. From then on quiet minutes are not logged as silences, the overlay goes, and loading during play and the heartbeat work as after loading a save. Before 0.9.4 a new game counted as loading until the first save was loaded.
- `Observing the game's imports: …` and `F4SE interfaces: …` show which sources are active. A `NO` means that source sees nothing in this game version or setup.
- `At game data ready: …` gives the totals: archives and plugin files opened, the reads seen on them, loose-file opens and failed opens. These read counts show how much of plugin loading is visible as reads.
- `Reads in the last 5 s: …` lists the files the game was reading from.
- `No observed activity for …` lines are the watchdog notes. Read them together with the warning at their end.
- `Threads using CPU …` follows each note. One thread near 100% means it is computing. All threads near 0% means everything is waiting, which can be a deadlock.
- `thread … (main) is at: A <- B <- C` is the main thread's call stack, innermost first. The same stack in note after note means the thread isn't moving on. A stack that changes each time while the thread uses 100% CPU means a long computation or a loop.
- `Still running. Game window: responding …` (0.7) is the heartbeat, written every `HeartbeatSeconds` once the game has reached the main menu or loaded a save, with the stage and the last thing observed with the memory line.
- `Game window NOT RESPONDING for …` (0.7) means the game's main thread stopped handling window messages for 10 s or more after a load: a hang or a long freeze. Thread samples follow, as with the silence notes, and repeat while it lasts. `Game window responding again after …` ends it.
- `Monitor unloading: the game is closing normally` is written when the game quits normally.
- `Opened loose file …\Meshes\Precombined\…` and `…\Vis\…` (0.7) are logged even with `LooseFiles=0`: a loose precombined mesh or previs file overrides the archives' copies, so it is the first thing to compare with the cell's plugins when a crash names a precombined mesh (the app's Read Crash Log and Check Cells do that).
- When a 0.7 edition is installed too, the overlay says so (`Also installed (off): …`), not only the log, and the 0.8 log says it is staying off.
- `Reading: …` (0.8) follows each silence's thread samples: a plain guess at what the game is doing (waiting, busy in a mod's DLL, working in memory, busy in Windows), also shown in the overlay as `Threads: …` while the silence lasts. It is a guess from where the threads are, not a confirmed cause.
  - While a save loads (0.9.5), the thread judged is the one loading the save: the thread F4SE's `PreLoadGame` message came on, marked `(loading the save)` in the samples. The main thread uses a whole core then just to draw the loading screen. When the loading thread is not the one working, the busiest thread other than the main one is judged.
  - Overlays and screen recorders (Steam, Discord, RivaTuner and others) are never named as the cause: the game's window loop calls them every frame. The script extender and the DLLs that take over the game's memory functions (Addictol, Buffout 4 and others) are named only when no other mod's DLL is on the stack.
  - A call stack is read while its thread runs on, so it can end early. It is then read again, up to six times in all, 7 ms apart (0.9.5), and the longest one is logged. If only a DLL that other mods' work passes through is seen and the stack still ends there, the reading says that what called it could not be read: the cause may be another mod.
  - `the same in N samples over …` (0.9.5) means the same DLL was found in that many samples in a row during this silence. From three on, over 45 seconds or more, the reading says the game may be stuck there.
- `Committed memory climbed to … and fell back to …` (0.9.5) follows a silence note when memory climbed by 4 GB or more, fell back to about where it began, and climbed again. The same work may be repeating (a mod reading damaged data in a loop, for example), so waiting longer may not help.
- The app reads logs of older monitors by the same rules: it judges their thread samples and memory lines again instead of repeating their `Reading:` line.
- `F4SE mod: …`, `Save order: …`, `Save history: …` and `Quick check: …` (0.9.6): see *Helping with a load that hangs*.
- `Plugin needs: …`, `Save needs: …`, `Archive reads: …`, `Mod data in the save: …` (0.9.8) and `Detail: …` (0.9.7, `Detail=1`): see *More detail*.
- `Loose files by folder: …`, `Not found and not listed: …`, `Plugins switched on, …` and `-- The last files opened …` (0.10.0): see *The compact log*.
- `Load time: …` (0.8) gives how long a start-up or a save load took.
- `Mods behind N output plugins read from …` (0.8): the names file for the overlay was found.
- `Last archive position: …`, `Not found: …`, `Loose file: …`, `File opens: …`, `Reading speed: …`, `Files named so far: …` and `Loading during play: …` (0.9): see *File access, loading during play and the report*.

How the log ends tells what happened after a load:

| The log ends with | What happened |
|---|---|
| `Monitor unloading: the game is closing normally` | The game quit normally |
| heartbeats or notes saying `NOT RESPONDING` | The game hung (frozen, ended from Task Manager or Alt+F4) |
| an ordinary heartbeat, within a minute of the end | The game crashed (or was ended without hanging first): look for a crash log from Buffout 4 |

- File counts are per file. v0.1 counted a file once for each spelling of its path the game used, which tripled them.

## Version 0.1 scope and next steps

v0.1 does the following:

- loads as an F4SE plugin;
- writes the log;
- reports real milestones from F4SE events and callbacks;
- records the real file names the game opens and reads;
- shows the overlay once the game window exists;
- shuts down cleanly.

Not yet:

- Cell and world loading, script `OnInit` events, and the end of a new-game load. These need engine event sinks through CommonLibF4 and the Address Library, to be verified for the game version before use.
- Naming the menu behind each menu movie.
