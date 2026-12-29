# Checklist: new features to try on a PC

Features new in 0.6.0 (since 0.5.3) that have passed the automated tests and the Windows build on CI, but have not yet been run on a real Windows PC with a large load order. Each item says what to do, what you should see, and what to send back when it doesn't match. Sections 1 to 10 take about an hour, plus a few rebuilds; section 11 is a long playthrough over several hours, section 12 needs *Move precombined new cells* on, and section 13 (about 20 minutes) covers the newest tools.

Work on your usual setup with your saves backed up (Apply to Game backs up your newest saves, and **Switch Back…** on the Compilation page undoes Apply). Only section 12 needs a new game or a test save. Pre-Check and the Ready to Test? check only read your files.

To get the log: Diagnostics page, **Log Folder**, then `multiplexer.log` (the newest run is at the end).

Tick each box, and note anything that doesn't match in the last column or in a message.

## 1. Two rebuilds: speed, cache and memory

The first rebuild on a new version can still recompute parts of the build cache once. The second rebuild shows the real time.

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Install the new version and start it. Run **Update Build** (All Plugins). | The build finishes as before: 0 validation errors, the export passes its check. | the log |
| ☐ | In the log, search for `Build cache:`. | One line per part (plugin index, references, conflicts, merges), each `kept` or `emptied: <reason>`. After this update some may say emptied. | those lines |
| ☐ | Run **Update Build** (All Plugins) again without changing any mod. | It is clearly quicker than the first. | the log of both rebuilds |
| ☐ | In the second rebuild's log, search for `Build cache:`. | Every part `kept`. | those lines |
| ☐ | Search for `Scan results unchanged`. | `Scan results unchanged since the last scan: kept`. Before this version, writing the scan results took 2 to 4 minutes. | the lines around `Hashed the scan results` |
| ☐ | Search for `Compile round`. | One line per round with compile, validate and check times. From round 2 on, a line `Merge: N chains taken from the previous validation round`. | those lines |
| ☐ | Search for `Took`. | Lines such as `Took 85.2 s: <step> (memory 6.1 GB, peak 8.4 GB, 2.3 GB higher in this step)`. The memory figures should be roughly what Task Manager shows for the app (its *Commit size* column under Details). | a few of those lines, and a screenshot of Task Manager if they look far off |
| ☐ | Search for `Update Build (scan, analyse, compile and export)`. | The whole rebuild's time. | the time, with the time of the 13 Dec log (0.5.2) for comparison |

## 2. Memory check before a rebuild

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Start a third **Update Build**, then look in the log for `Memory before the build`. | `the last build peaked at N GB; M GB of commit free now`. N should match the peak in the second rebuild's `Took` lines; M is roughly Task Manager's *Committed* figure (Performance > Memory) subtracted from its limit. | that line and a Task Manager screenshot |
| ☐ | Optional: open many browser tabs or a game launcher until free memory is below the last peak, then press **Update Build**. | A dialog, *Memory may run short*, naming the last build's peak and the memory free, with advice for your page file setting, then *Rebuild anyway?* **No** stops; **Yes** builds as usual. | a screenshot of the dialog, or say it didn't appear |

## 3. Pre-Check save warnings

Do this on a mod that the current build compiled (the Plugins page lists it as *Will compile*), and that you can put back easily. **Don't rebuild while the mod is off.**

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Make sure you are playing with the current build (Apply to Game done) and have a save made with it. Disable or remove one compiled mod in the mod manager (Mod Organizer 2: untick it; Vortex: disable and Deploy). | — | — |
| ☐ | Press **Pre-Check**, then open **Mod Space Changes**. | A *⚠ Your saves* block: *"<mod> was compiled into the build you are playing with and has been removed: your latest save (<character>, level <N>, <place>, saved <date time>) and other saves made with that build lose N records of it…"*. | a screenshot, and the name of your newest save |
| ☐ | Look at the **Dashboard**. | A note that a mod compiled into the build you are playing with was removed or updated. | a screenshot |
| ☐ | Put the mod back (enable it, and Deploy in Vortex), then **Pre-Check** again. | The warning is gone and the status is as it was before. | a screenshot |

## 4. Ready to Test? memory line

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Compilation page, **Ready to Test?** | A *Memory* line with RAM, page file (none, system managed, or fixed and its size), commit free, and the size of the load order's textures. The figures should match Windows (Settings > System > About > Advanced system settings > Performance > Advanced > Virtual memory). | a screenshot of the line and of the Virtual memory dialog |

## 5. Apply to Game and Switch Back (safer file replacement)

Every file these write is now flushed to disk, written through, retried for a moment when another program holds it, and read back afterwards.

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | **Apply to Game…** with your mod manager and antivirus running as usual. | It finishes as before. No error mentions replacing or reading back a file. | the error text and the log |
| ☐ | Start the game and load your save made with this build. | It loads as before. | the crash log (Diagnostics > Read Crash Log) |
| ☐ | Optional: Plugins → *Redundant* → **Switch Off…** for one plugin, mod manager closed. Open the mod manager, look, close it, then **Switch Back On…**. | The mod manager shows the plugin off, and on again afterwards; nothing else in its list moved. | the log |
| ☐ | Optional: **Switch Back…**, then **Apply to Game…** again. | Both finish; the game starts after each. | the log |

## 6. Install an export through the mod manager

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | **Export**, then **Apply to Game…** with the downloads folder set (Vortex: Settings → Installation). | `Multiplexer Output.zip` is copied to the downloads folder, and the message lists the next steps in order. | a screenshot of the message |
| ☐ | Follow the steps: install and enable the package, disable any earlier Multiplexer Output mod, Deploy (Vortex), close the mod manager. | The mod manager lists the zip and installs it. | a screenshot of the mod manager |
| ☐ | **Apply to Game…** again. | It says *Installed*, does not offer to copy the zip again, and switches the load order over. The game starts. | a screenshot, and the log |

## 7. Recommendations

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Scan and analyse, then open the **Dashboard**. | A row *N recommendations for your load order* naming the most serious one (or no row when there are none). | a screenshot |
| ☐ | **Show.** Pick two entries and check them in xEdit or your mod manager. | What each says is true: the master really loads later, the plugin really changes nothing, the two patches really are for the same mods. | the entry's text and what you saw instead |

## 8. Merge NPCs and other whole records (experimental)

Off by default. Try it on a copy of a save, or a new game.

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Compilation page, *When mods change the same thing*: turn on **Merge NPCs and other whole records**, then **Update Build** and Export. | 0 validation errors. Only the merges of NPCs, leveled spells, locations, encounter zones, classes and combat styles are worked out again (the log's merge cache line). | the Validation report and the log |
| ☐ | Conflicts page, filter on NPC_: pick an NPC two mods change. | It shows as merged, with both mods' factions or inventory in the result. | a screenshot |
| ☐ | In game, find that NPC (console: `prid <id>`, then look at them). | Their face matches their body colour (no dark face), and they have the items, factions or perks from both mods. | a screenshot, with the NPC's FormID |
| ☐ | Turn it off again, **Update Build**, Export. | The build is as before; the save made with it loads. | the log |

## 9. xEdit

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Diagnostics → xEdit. | It names your FO4Edit and how it starts (through MO2 when you use it). | a screenshot |
| ☐ | **Start xEdit**, Check for Errors on the output plugins as the card says, close xEdit, **Read xEdit Log**. | The errors counted by kind and plugin, output errors with the mod they came from (or *No errors found*). | `FO4Edit_log.txt` and the reading |

## 10. Load Monitor 0.9

Only with the Load Monitor installed (a separate mod on Nexus Mods; replace any earlier edition with 0.10.0). Scan the load order in the app before reading the log, so it can name files.

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | Start the game and load a save; watch the overlay while it loads. | *Starting for … (last time …: about N%)*, the percentage rising. | a screenshot |
| ☐ | Open `MultiplexerLoadMonitor Report.txt` in `Documents\My Games\Fallout4\F4SE` (0.9.6). | The save with *loaded in …* and *first save loaded since the game started*, and your F4SE mods with versions. No folder path or character name. | the report |
| ☐ | Load a save, and end the game from Task Manager while it loads. Start the game again and open the log. | `Save history: Last time, the load of … never finished` near the top. | the log |
| ☐ | With `Compact=1` in `MultiplexerLoadMonitor.ini` (the default), start the game, load a save and quit. Look at the log's size and its end. | Under about 100 KB, `compact log on` in the `Settings:` line, `-- The last files opened` near the end with no more than 20 files under it, and `Monitor unloading` as the last line. | the log |
| ☐ | Set `Compact=0`, and `Detail=1` (the default). Switch off a plugin one of your saves was made with, start the game and load that save. Close the game without saving. | The log has `Detail: checked what N plugins need`, `Save needs: …` naming that plugin as switched off, `Mod data in the save: …` with no DAMAGED, `Save file opened:` and `Save file closed:` once for that save, and `Archive reads:` lines. Opening the load menu alone adds no `Save file` lines. Load the save once more with `Detail=0`: it takes about as long. | the log |
| ☐ | Read that log in the app with the load order scanned; press **Save File List…**. | *Files read from archives while saves loaded*, with a skeleton listed, and a table with the files. | the log and the reading |
| ☐ | Set `Compact=1` and `Detail=1` again, switch the plugin back on. | — | — |
| ☐ | Play 10 minutes: go through two doors and fast travel once. Quit normally. | — | — |
| ☐ | **Diagnostics → Read Load Monitor Log**. | A time line above the text; *File access* with your drives' speed; *Video memory* with a peak; *Loading during play* with roughly one burst per door or fast travel. | the log and the reading |
| ☐ | If the reading lists *Files the game asked for that were not in Data*: check one of the named files in the mod manager. | It really is missing (no mod has it), and the folder names a mod you have. | the folder and file names |
| ☐ | If it lists loose files that replace an archive's copy: check the mod named. | That mod does ship those loose files. | the mod and file names |
| ☐ | **Save Report (HTML)…** and open the file in a browser. | The time line and the reading, readable in light and dark mode. | the file |
| ☐ | Build History. | An *In play* time for the build in the game. | a screenshot |

## 11. A long playthrough

The real test: a build that holds up over hours of play and several rebuilds. Make a note of each step's date and time, so the logs can be matched.

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | **Baseline first.** Without any build applied (Switch Back, or before the first Apply), play 15 minutes of an existing save with the Load Monitor and your crash logger installed. Quit normally. | The game's own behaviour, to compare with: its start-up time, save load time, and Papyrus errors. | Support Bundle (it includes the Load Monitor log and Papyrus log) |
| ☐ | **Apply to Game…** a build made with the Recommended preset. Mod Organizer 2: start the game from MO2 as usual. | Start-up reaches the main menu; Build History has a Start-up time close to the baseline. | the Load Monitor log |
| ☐ | Play for 2 hours or more in one go across the map: Diamond City, an exterior cell with lots of mods' objects, a settlement with a workbench (build something), a dungeon, fast travel several times, and a quest from a mod. Save every 30 minutes (new save each time). | No crash, no missing objects or floating items, the quest progresses, the workbench lists your mods' items. | the crash log (Diagnostics → Read Crash Log), screenshots with the console's cell name |
| ☐ | Quit, then **Diagnostics → Read Load Monitor Log** and **Compare Sessions…** (baseline against this). | No stage much slower than the baseline; no new long silences. | the comparison text |
| ☐ | **Mid-game change.** Add or update one or two mods in the mod manager, then **Update Build** and **Apply to Game…**. Use **Pre-Check** on your newest save first. | Pre-Check names what the save would lose (if anything); the newest save loads and the character, inventory and settlements are as they were. | the Pre-Check text and the save check (Diagnostics → Check a Save) |
| ☐ | Play another hour on the same save. | As before. | as before |
| ☐ | **Switch Back…** (Vortex or MO2). | Your original load order is back; a save made before the first Apply loads. | the log |
| ☐ | Apply the build again and load the newest save. | It loads with nothing lost. | the save check |

## 12. Moved precombined cells

Needs a build made with *Move precombined new cells* on, and a new game or a test save.

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | After **Export**: **Compilation → More → Cells to Walk Through…** | The cells this build moved, most meshes first, each with a `coc` command. | Support Bundle |
| ☐ | In game, type the first cell's command in the console. Walk every room, turn around in doorways, go out and back in. | Nothing missing, flickering or doubled; no purple surfaces; you do not fall through the floor; the frame rate is normal. Then **Looked Right**. | **Had a Problem**, a screenshot, and the Support Bundle |
| ☐ | If one had a problem: **Switch Back…**, and the same command again. | The problem is gone (then it is the build's), or still there (then it is the mod's own). | which of the two |
| ☐ | Repeat for the first ten, and at least one cell of each mod. | As above. | as above |

## 13. Test Steps, session summary, crash search, redundant plugins and profiles

| ✓ | Do | Expected | If not, send |
|---|---|---|---|
| ☐ | After an **Export**, press **Compilation → Test Steps…**. | *Export* is ticked. **Ready to Test?** and **Apply to Game…** tick themselves once you have done them. | a screenshot |
| ☐ | Play a session, quit, then **Diagnostics → Last Session Summary**. | It names the logs it read, says what to look at first, and compares with the session before from the second time on. | Support Bundle |
| ☐ | **Plugins → Redundant**, select a few. | Each says why it changes nothing and what still needs it, if anything. | the plugin's name, and what xEdit shows |
| ☐ | Close your mod manager, then **Switch Off…** one that nothing needs. Look at the load order, then **Switch Back On…**. | The plugin goes off, then on; the rest of the load order is unchanged. | `plugins.txt` before and after |
| ☐ | **Diagnostics → Crash Search…** (only if you have a crash that keeps happening). | It lists a half to switch off; after each session you say whether it crashed, and the list halves. | Support Bundle |
| ☐ | **Settings → Profiles**: **Save As…**, change a build choice, save, then **Use** the profile. | The choice goes back, and the profile shows as in use. | a screenshot |
| ☐ | Make the window small and look at the Dashboard with an update needed. | Every button is in view, **Update Build** first. | a screenshot |

## What to send back

- `multiplexer.log` covering both rebuilds (Diagnostics > **Support Bundle…** collects the logs into one zip).
- Screenshots for any row that didn't match, with the row's number.
- The whole rebuild time from section 1, so it can be compared with 0.5.2.
