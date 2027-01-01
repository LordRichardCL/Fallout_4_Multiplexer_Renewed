# What's New

Recent changes in plain words, newest first. The [User Guide](USER_GUIDE.md) has the details of each.

## 0.6.0-alpha

- **Test Steps:** a checklist from the export to a tested build (Compilation, beside Ready to Test?). It ticks what it sees happen and remembers where you were.
- **Last Session Summary:** one button in Diagnostics reads every log your last session left, says what to look at first, and compares it with the session before.
- **Crash Search:** for a crash that keeps happening. It says which half of the likely plugins to switch off next and remembers the results until one is left.
- **Update Build and Full Rebuild:** Update Build keeps your FormIDs, so saves keep working; Full Rebuild starts again for a new game. Both ask which plugins to read. **Update and Apply** does the update and the switch-over in one go, and **Build History** lists every build.
- **Redundant plugins:** Plugins → *Redundant* lists plugins whose changes never reach the game and what still needs them. **Switch Off…** and **Switch Back On** do it for you.
- **Recommendations:** the Dashboard points out masters that load too late, overlapping patches, large overwrites and more, with what to do about each.
- **More plugins compile with Cell Offset Generator installed:** its cache folders no longer keep plugins in your load order.
- **Move precombined new cells (experimental, off by default):** new interior cells can compile with their precombined meshes. **More → Cells to Walk Through** lists each one with the console command to go there.
- **Merge NPCs and other whole records (experimental, off by default).**
- **Leveled lists that always load:** the game reads at most 255 entries of a leveled list. A longer merged list is now split into sub-lists, so every mod's items stay in, about as likely as before.
- **Safer saves when mods come and go:** a removed mod's FormIDs are never given to another mod, and a mod that returns gets its own back.
- **No more silent lines:** dialogue that names its own voice file keeps its voice after compiling. Run Update Build once to get it.
- **Medium plugins:** with the optional mod Medium Masters installed, the app counts and numbers them as the game does.
- **What the game was doing, by name:** for Fallout 4 1.10.163, the Load Monitor and crash log readings name the game's own functions.
- **Reads the Load Monitor's log.** The Load Monitor is now a separate mod on Nexus Mods. With it installed, the app shows where the loading time went, by plugin, what stopped it, and how two sessions compare.
- **Settings profiles:** save your build choices under a name, switch between them, or share them as a file.
- **Apply to Game says what is next:** it puts the zip in your mod manager's downloads folder, then lists the steps to install it, in order.
- **Clearer pages:** Validation says *Fix before playing*, *Check in game* or *Nothing to do*; the button for the next step stands out; text can be larger; the Dashboard's buttons no longer run off the edge.
- **Faster on a large load order,** and updating the app keeps the build cache.
- **xEdit as a second check:** Diagnostics starts FO4Edit and reads its results with the original mod behind each error.

- **Ask the game which start-up quests are running:** Check Startup writes a console batch into the game folder. In game, type `scof "Multiplexer_QuestCheck_Result.txt"` then `bat Multiplexer_QuestCheck`, and run Check Startup again: it lists which quests are running, which ran and stopped, and which never started, by mod.

- **Where are the missing scripts?** Check Startup looks up every script the Papyrus log says is missing in your scanned install, and says whether any mod ships it, which archive has it, and whether the game opened that archive. That tells a mod's own missing script from one the build should have kept loading.

## 0.5.3-alpha (includes 0.5.2)

- **Load Monitor in four editions:** the standard one; **ExclusiveFS**, which draws the overlay inside the game in exclusive full screen; **Memory**, which also shows the game's and your PC's memory use (RAM, page file, video memory) and where it grew during a load; and **Memory ExclusiveFS**, both together. Install one: the Load Monitor guide has a table to choose.
- **Load Monitor and exclusive full screen, stated plainly:** Windows shows no other window over a game in exclusive full screen, so the overlay can't appear there (not with `Overlay=1`, the toggle key or Alt+Tab). The log, ini and guide now say so and point to borderless windowed; the log has everything the overlay shows.

## 0.5.1-alpha

- **Output Details tab:** the output plugins, generated records, FormID mappings and assets used now have their own full-width tab on the Compilation page.
- **No check unless you ask:** at start-up too, Pre-Check waits for its button (or the setting).
- **Your last export right after starting:** Open Folder, Ready to Test? and Apply to Game work before a scan; the last two scan first, then carry on.
- **Files that say what they are:** every program and plug-in shows its name, version and publisher under Properties → Details, and release zips carry GitHub's signed build provenance, so you (and virus scanners) can check they were built from this repository's source.

## 0.5.0-alpha

- **Pre-Check when you want it:** changing your mods no longer starts a check each time; the status bar says *Pre-Check is recommended* with a **Pre-Check** button. Settings → Scan turns the automatic check back on.
- **An older build can still be applied:** when Pre-Check says a rebuild is needed, Open Folder, Ready to Test? and Apply to Game still work, with a clear *not recommended* warning and an **Apply Anyway** button.
- **Your saves are backed up before switching over:** Apply to Game copies your 5 newest saves (and their F4SE co-saves) to `My Games\Fallout4\Multiplexer Save Backups` before it changes your load order. The newest 5 backups are kept; a checkbox turns it off.
- **Save and share your choices:** Conflicts → **Choices…** exports your conflict winners and patch plan choices to a file and imports them again, on this PC or another with the same mods. Every build also keeps a copy of the choices it was made with.
- **A damaged results database fixes itself:** after a crash or power cut, the app sets the damaged file aside, makes a new one and puts your conflict winner choices back, and tells you. Before, every task failed until you deleted the file.
- **The version shows its commit** (hover over it, bottom left), so a bug report names the exact code; releases list SHA-256 checksums.
- **Safer reading of damaged mod files:** every file reader is now tested with damaged and random input on each change, which found and fixed two problems (a Starfield-style BA2 header and a damaged Papyrus script).

## 23 November 2026

- **Updates keep the build cache:** after updating the app, a rescan and recompile reuse every part of the cache the update did not change (each part is checked against the code that produced it) instead of starting from nothing. The log says what was kept, what was recomputed and why.

## 22 November 2026

- **Compile anyway is instant:** accepting FormID changes after a compilation stopped on them keeps that compilation (it only changes how that one finding is graded) instead of compiling it again, which took about 8 minutes on a large load order. If anything else changed since (a setting, a patch plan choice, a rescan), it compiles again as before.

- **Scan asks what to read:** before scanning, a short question shows how many active and inactive plugins and archives there are, and lets you also preview inactive plugins (never part of the build). Turn the question off there or in Settings → Scan.
- **Preview inactive plugins:** the Plugins page says, for each plugin you have not enabled, whether it would likely compile and which active mods it would conflict with if you did. `--scan-scope preview-inactive` on the command line.
- **Inactive plugins are hidden by default** on the Plugins page; *Show inactive plugins* lists them.

- **Applying a build no longer asks for a rebuild:** the changes check ignores what switching over does by design (the outputs installed and enabled, the compiled plugins disabled, the Multiplexer package in your mod manager) and a load-order move of a plugin that is not in the build.
- **Conflict Centre review:** a *Review* column and *Waiting for you* / *Your choices* filters; **Accept Automatic** for one record, or for every waiting record at once, clears them from the waiting count; manual choices say they are saved and are marked *Your choice*. The list has more room and fewer columns at first (right-click a header for the rest).
- **Conflict Centre is easier to work through:** a card at the top with **Review Them**, counts on every filter chip, a plain-words verdict for each record (who wins, whether anything needs you), **Accept Automatic** that moves on to the next waiting record, **Next Waiting**, and the choices tab opening by itself when something waits.

## 21 November 2026

- **Calmer Dashboard:** the steps are the actions (click Scan, Analyse, Review...), so the row of buttons above them is gone; the status line also says when patch choices are waiting; the plugin slots tile has its own icon.
- **Why a plugin cannot compile** shows in full under the Compilation page's plugin list when you select it.
- **Diagnostics** explains the Diagnostic Recorder until a log is opened, instead of showing an empty table; **Validation** keeps Message and Likely Cause in view.
- **Ready to Test?** beside Apply to Game checks validation, the export, plugin slots, your newest save, F4SE and a crash logger before you switch over.
- **The support bundle holds a whole test session:** the Papyrus log and its reading, a check of your newest save, the build comparison and the Precombined Cell Check rows, besides the crash log.
- **Readings warn about old logs:** a crash or Papyrus log written before the build was exported is flagged, since its FormIDs may belong to another build.
- **From a Precombined Cell Check to its files:** select the row in Validation and open the cell's precombined meshes and previs file in Assets in one click.
- **User Guide:** a new section, *Reading the Validation page*, explains each check, its severity and what to do about it.
- **Precombined Cell Check (read only):** for each new cell that keeps its plugin out for its precombine or previs data, Validation says whether its files could be moved to the output in the next stage, or why not, with a count of the plugins that would then compile.
- **The status updates while the app is open:** editing your load order, mod list, or adding and removing mods is noticed within seconds, without a restart.
- **Papyrus readings name the script's mod:** scripts in errors are listed with the mod that provides each one, and those the game could not load at all.
- **Large load orders:** the Dashboard's tiles keep the same size whatever the counts, the Dependency Graph shows one plugin with its neighbours above 200 plugins, and long lists in the Plugins page's details stop at 50 with a count of the rest.
- **Design:** [compiling new cells with precombine and previs data](PRECOMBINED_CELLS_DESIGN.md), the largest group of plugins still kept out.
- **Diagnostics is easier to find your way in:** four cards say which tool is for which situation (the game crashed, scripts misbehave, before loading a save, asking for help); the Diagnostic Recorder has its own section. The Dashboard fits the window again.
- **Check a save before you load it:** Diagnostics → Check a Save… compares the plugins a save was made with against your load order, or the one after the build you just compiled, and says what the save would lose.
- **Plugin slots on the Dashboard:** full plugins now and after the build, out of the game's 254 (and light ones out of 4,096), with a warning when a load order is over the limit.
- **Papyrus logs name the real mod:** Diagnostics → Read Papyrus Log lists the most frequent script errors and translates every compiled record the log names back to its original mod.
- **LOD billboards move with their records:** a plugin whose `textures\terrain\lodgen\<plugin>` files are all named after its own records can now compile; the export copies each billboard under the output's name and the record's new FormID.
- **What changes since the previous build:** the Compilation Report lists records that keep their FormID, are new, move or are renumbered, or are gone, and plugins compiled for the first time or back in the load order. Validation sums it up in one line. `fo4mx compare-builds` compares two exports.
- **Support bundle:** Diagnostics → Support Bundle… saves one zip with the latest build's reports and records, the logs, your load order, the newest crash log and its reading, and the recorder log. It holds no mod files, and your home folder and user name are taken out.

## 20 November 2026

### Master Redirection (advanced, new)
- A framework that could compile, but stays because a plugin that stays uses its records, can now compile. That plugin stays as a copy in the output, with the same name, that points at the output plugins instead. The copy loads after the outputs, and the game shows the same thing as before.
- Plugins whose cells have previs data qualify too: their previs files are translated into the copy's numbering.
- It is off by default (Compilation page → Compile more plugins) and works with Mod Organizer 2 only. It covers only plugins the app can copy exactly. Every copy is checked and read back, and switching the output mod off restores the original.

### Your saves are safer across rebuilds
- **FormIDs stay put.** A rebuild keeps every FormID the build you play with gave. New records that older ones now use go beside them rather than forcing the old ones to move. If a FormID would still change, compiling stops with a **FormID Stability** error and asks first.
- **Compiled plugins never come back unasked.** If a new or updated mod would put a compiled plugin back into the load order, which would cost saves what they used of it, compiling stops with **Returning Plugins** and lets you choose.
- **Light outputs leave room to grow.** A new output is ESL-flagged only if 200 of its 2,048 new-record places stay free (adjustable). An output never switches between light and full on its own, so this stops a small mod update from forcing that switch, and the FormID changes it would bring, later.
- **Form lists keep their order.** Entries several mods add to the same form list are kept in place, which matters for lists that scripts read by position.

### More plugins compile
- **Unused masters.** A plugin that stays but lists a master without using any of its records is reported. With **Placeholders for unused masters** on (Mod Organizer 2), that master compiles anyway.
- **Plugin INIs** (`<plugin>.ini`) of compiled plugins are carried into the output's INI. Their settings end up with the same values, and a plugin is kept only if its INI would otherwise change a final value, or sets archive lists.
- **Scripts read more precisely.** Plugin names are now followed through named constants, joined text, functions that return them, Auto property defaults, and function calls into other scripts. More plugins are cleared as safe, and anything that cannot be followed still keeps its plugin out.
- **New quests, dialogue and NPCs** have their own switch (Compilation page → Compile more plugins). Turn it off in the middle of a playthrough to keep such plugins as they are.

### You choose what compiles
- **Plugins to compile** (Compilation page): compile everything eligible with a switch to leave some out, or **only the ones you choose**, such as just your weapon mods. A plugin left out keeps its masters in the load order too, and the list shows that straight away.
- **Holding Back** (Plugins page) shows which plugins that stay keep the most other plugins out, and why.

### Previews and asset tracing
- Textures in BC7 and BC6H, the formats many modern textures use, now preview instead of showing details only.
- Asset tracing follows textures named directly inside meshes, not only those named in material files.

### Faster on large load orders
- Analyse is about ten times faster on a load order the size of Fallout 4 with its DLC and 1,400 mods. Starting the app again on an unchanged load order (scan and analyse) went from about 30 seconds to 3 in the benchmark.
- Damaged mod files (archives, meshes, previs files) are now refused with a message instead of risking a crash. A test feeds every reader thousands of damaged files.

### Easier to use
- **Crash logs name the real mod.** Diagnostics → Read Crash Log reads a Buffout 4 crash log and names the original mod and record behind every output plugin FormID in it.
- **Switch back** undoes the last Apply to Game in one click: your load order, mod list and INI return to exactly how they were, from Apply's backups.
- **The Compilation page is regrouped into cards that each answer one question:** what to compile, the output, conflicts, compiling more plugins, patch and advanced. The switches that let more plugins compile say, under each one, what they would change on your load order.
- **Plain status words** everywhere: Will compile, Stays in load order, Kept by you, Base game, Not enabled.
- **Sort any table** by clicking a column header, and right-click a header to show or hide columns.
- **Go to (Ctrl+K)** jumps to any page, plugin or record by typing part of its name. Plugin names in reasons are links.
- **Glossary (F1)** explains the words the app cannot avoid, such as master, override and ESL.
- **Stop** cancels a running task, and the status bar shows the time left.
- **A summary card** after each task says what happened and offers buttons to what needs you next.
- **The setup screen** explains what will and will not happen to your game before you start.

### Fixes
- Scripts calling a native, missing or untyped function with a plugin name are no longer treated as safe.
- Quick search no longer opens the previous result when Enter is pressed straight after typing.
- The Holding Back view no longer hides its key column.
- Windows builds survive temporary download outages (cached packages and retries).


## 18–19 November 2026

- **Compatibility patch:** changes inside structs (for example weapon stats) are traced and carried member by member, and patch choices are made per change in the Conflict Centre.
- **Script pair evidence:** reports show how scripts use plugin name and FormID pairs (Sim Settlements 2 add-ons, for example). This is evidence only and changes nothing.
- **Tool configs:** `0xID~Plugin` entries are read correctly.
- **Worldspace large references** are kept as the game uses them today.
- **New layout** for the Dashboard, the Compilation page, the navigation and every other page.
