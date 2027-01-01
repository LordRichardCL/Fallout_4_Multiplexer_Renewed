# User Guide

## Before you start

- Use a **test profile** for your first compilations (in MO2, copy your profile). Compilation writes new files and only changes your load order when you ask it to.
- Work on a **new game** or a save you can afford to lose. Compiled records get new FormIDs.
- Fallout 4 **1.10.163** (Old Gen) is the supported runtime.

**Hotfixes.** A hotfix (for example "0.2.0-alpha Hotfix 2") is a small download holding only the files that changed since the release it fixes, usually just the two programs. Close the app, extract it over the release's folder and replace the files; the bottom left of the app then shows the hotfix number. A later hotfix includes the earlier ones. Its release notes (and CHANGELOG.md) list the files and say whether you need to compile and export again.

**Checking a download.** Every program and plug-in names itself under right-click → Properties → Details (Fallout 4 Multiplexer Renewed, its description, version and publisher). Each GitHub release states the zip's SHA-256 (also in `SHA256SUMS.txt`): `(Get-FileHash <zip> -Algorithm SHA256).Hash` in PowerShell must match. Release zips also carry GitHub's signed build provenance, which shows they were built by this repository's GitHub Actions from the tagged source: with the GitHub CLI, `gh attestation verify <zip> --repo LordRichardCL/Fallout_4_Multiplexer_Renewed`. Some virus scanners flag the F4SE plug-ins because they hook file reads in the game (that is how they work); the provenance shows the files are the ones built from the public source.

## 1. Setup

![Setup](images/00-setup.png)

The **Setup** screen opens when the app starts.

1. **How are your mods installed?** Mod Organizer 2, Vortex, or manually.
2. **Folders.** The Fallout 4 folder (**Find** reads it from the registry), the MO2 instance (**Find** looks in `%LOCALAPPDATA%\ModOrganizer`) and profile, and the output folder for the generated plugins. Leave the output folder empty to choose it automatically. With Vortex: its **downloads folder** (press **Find**), so *Apply to Game* can put `Multiplexer Output.zip` there, ready to install.
3. **Load order.** Leave `plugins.txt` empty to use the one your mod manager uses, or select another file.

The **Checks** list confirms that the game, the mod manager and the load order were found. The right-hand side shows the exact load order that will be used, with inactive plugins greyed out. **Save and Continue** is available once every check passes. **Skip for Now** opens the app without saving.

Untick **Show this screen at start-up** to go straight to the Dashboard next time. The screen still appears if the saved folders stop working, for example after moving the game. **Settings → Open Setup Screen** opens it at any time.

## 2. Settings

**Finding your way around.** Every page starts with its icon, a title and one line saying what it is for. The longer explanation is behind the **?** next to the title (hover over it); options have their own **?** too. Options are switches with a short description under them. The page's main action is the green button; Save Settings is an ordinary button on the pages that have it, except on Settings itself.

**Shortcuts and help.**
- **Ctrl+K** (or **Go to…** under the navigation): type part of a page, plugin or record name (Editor ID) and press Enter to open it. A plugin opens on the Plugins page; a record with conflicts in the Conflict Centre; any other record in the record graph.
- **F1** (or **Glossary**): what the words mean (plugin, master, override, ESL, ITM, ...).
- **Ctrl+1 … Ctrl+9**: the pages in order.
- Click a column header to sort a table by it. On the Plugins page, right-click the header to show or hide columns.
- In a plugin's details, every plugin named (reasons, masters, required by) is a link that opens it.
- While a task runs, the status bar shows which step it is on (*Step 3 of 9*, counted from the last time the same task ran), the counts within the step (*1,234 / 22,000*), the time left for the whole task, and a **Stop** button. When it finishes, a card in the corner says what it did in plain words, with buttons to what needs you (closes by itself after 30 seconds).

**Plugin status words.** **Will compile**: goes into the outputs. **Stays in load order**: cannot be compiled, with the reason beside it (it holds something the compiler cannot reproduce, or a plugin that stays needs it as a master). **Kept by you**: excluded, or not among the plugins you chose. **Base game**, **Not enabled**, **Error**. (Reports and exported files keep the technical names: Eligible, Ineligible, Retained, Inactive.)

**Settings** holds the same installation details plus everything else. Choose your installation type:

| Type | What to enter |
|---|---|
| Mod Organizer 2 | The MO2 instance folder (the one containing `ModOrganizer.ini`; for global instances it is under `%LOCALAPPDATA%\ModOrganizer\<name>`). Pick a profile or leave "selected in MO2". The game folder is read from MO2. |
| Vortex | The Fallout 4 folder. Vortex deploys into `Data`, and its `vortex.deployment.json` is used to attribute files to mods. |
| Standalone | The Fallout 4 folder. `plugins.txt` is read from `%LOCALAPPDATA%\Fallout4`. |

Optional overrides: a different `plugins.txt`, a different INI folder, and a language. Translated text and voices follow the game's own language (`sLanguage` in its INIs); the one in Settings is used only when the INIs name none. A plugin with no text or voices in that language gets its English ones.

**Never compile these plugins** lets you keep plugins in the load order. For example, keep a patch you are still editing.

**Text size.** Settings → Appearance → *Text size* (Normal, Larger, Largest: 1.15 and 1.3 times) makes every page's text larger; it shows the next time the app starts. Keyboard: **Ctrl+K** jumps to a page, a plugin or a record by name, **Ctrl+1** to **Ctrl+9** open the pages in the side bar, and **F1** opens the glossary.

**Settings profiles.** Settings → Profiles keeps named sets of build choices: the Compilation page's options and preset, the plugins never compiled or chosen, allowed back and kept from redirecting, the output rules, and the diagnostics helpers (not the installation or folders, which belong to this PC). **Save As…** saves the current choices under a name, **Use** switches to a profile's (the settings are saved first; the next build uses them, and an Update Build notices what changed), **Export…** and **Import…** write and read a `.json` file to keep or share. An imported file is read only for those settings. The profile last saved or used is shown under the list, with a note once the saved settings differ from it.

**Saving settings.** The Settings page is where all settings live, but the Compilation and Auto-Merger pages have options too, and each of these pages has a **Save Settings** button. All of them save the same settings, wherever the changes were made. A change is kept as soon as you make it, while you move between pages, and the next Scan, Analyse or Compile uses it. **Save Settings** keeps it after the app is closed. While something is unsaved the button shows a dot (**Save Settings •**). Closing the app with unsaved changes asks whether to save them. A new results database path is used only once saved. Running a task never saves settings for you. Excluding a plugin on the Plugins page is saved at once, without saving anything else.

## 3. Scan

**Dashboard → Scan** builds the virtual Data folder and reads the plugins the game loads, their archives and the loose files.

**What a scan reads.** Before scanning, the app asks (until you untick *Ask me before each scan*) and shows the counts from your plugin list:

- **What the game loads (recommended):** the active plugins (enabled in plugins.txt or your mod manager's profile), their archives, and loose files as the game sees them. This is all a build ever uses. Inactive plugins in Data are listed (behind *Show inactive plugins* on the Plugins page) but not read, and never compiled.
- **Also preview inactive plugins:** reads the inactive plugins too, apart from the load order, and says for each what it would bring if you enabled it: whether it would likely compile, which active mods it would conflict with (by today's winner), and masters that are not active. It is an estimate from masters and record types; enable the plugin and scan for the full check. The build is exactly the same either way.
- **An active plugin you want left alone** still has to be read, because the game loads it and the outputs load after it: skipping it would let the build overwrite its edits without telling you. Use **Choose Plugins to Compile…** (also in the question) or *Never compile these plugins* to keep it out of the outputs instead.

The same choices are in **Settings → Scan**. The command line uses `--scan-scope game|preview-inactive`.

**The Dashboard** shows, from the top:
- the build's status in one line, with the one button that matters now (Scan my mods, Compile or Update Build; Pre-Check, Review Changes and Full Rebuild once there is a build);
- the steps from Scan to Play & check: done steps are green, the one waiting on you is amber. **Click a step** to run it (Scan, Analyse) or open its page (Review: Conflicts; Compile and Install: Compilation; Play & check: Diagnostics); with the keyboard, Tab to the steps, arrows and Enter;
- five numbers: plugins (and how many are compiled), output plugins, **plugin slots**, conflicts (and how many need a choice), validation errors and warnings. Fallout 4 loads at most 254 full plugins and 4,096 light (ESL) ones. Plugin slots shows the full plugins in your load order now and, after Compile, how many the build leaves (compiled plugins go, the outputs and archive loaders come in), with the light ones beside them;
- **Needs your attention**: each item in one sentence with a button to the page that handles it (patch choices waiting, plugins kept out, validation errors, more than 254 full plugins now or after the build, missing masters, worldspaces whose large references were left as they are);
- your load order at a glance (how plugins are handled, kinds of conflicts) and, under **All numbers**, every count: mods, plugins by type, archives, loose files, records, asset conflicts, eligible plugins and outputs.

The navigation groups the pages: **Your mods** (Changes, Plugins, Conflicts, Assets, Dependencies), **Build** (Compilation, Validation, Reports) and **Tools** (Auto-Merger, Diagnostics, Settings). Counts beside a page say something there needs you: changes that affect the build, patch choices waiting, validation errors, plugins the Auto-Merger keeps out. Ctrl+1 to Ctrl+9 open the pages in order.

## 4. Analyse

**Analyse** walks every override chain and classifies conflicts, builds the record reference graph and evaluates compilation eligibility.

### Recommendations

After an analysis, the Dashboard says how many **recommendations** it has for your load order, with the most serious first; **Show** lists them all, each with what was found and what to do. They are rules applied to what the plugins change, not guesses about what a mod is for, so check a mod's page before switching it off:
- **Fix:** a master that loads after a plugin that needs it (sort the load order), or a master that is missing or switched off (the game closes at the start-up screen).
- **Check:** a plugin none of whose changed records reach the game (later plugins overwrite all of them), with what still needs it, or that it can be switched off; a plugin whose records are all copies of the original that loads after plugins that change them, so it undoes them; two patches made for the same mods that change the same records (usually only one is needed).
- **Note:** a plugin that changes nothing (every record identical to the one it overrides), and the plugins that lose the most changes to a later plugin not made for them.

The support bundle includes them as `recommendations.txt`. Command line: `fo4mx recommend <install>` (exit code 2 when something must be fixed).

### Plugins

The list shows the plugins your game loads. Switch on **Show inactive plugins** (top right) to list the others too; the **Disabled** chip, and opening a plugin by name, show them whatever the switch says. With the preview on (above), an inactive plugin's **Why** says *If enabled: likely compiles* or *likely stays*, with the records it would conflict on, and its details have an **If you enabled it (preview)** section.

Filter by ESM/ESP/ESL, conflicting, disabled, eligible, ineligible, or **Generated** (the compiled outputs).

**The summary above the table** counts every analysed plugin: **Total**, **Eligible** (will be compiled) and **Ineligible** (everything that will not be: plugins holding something the compiler cannot reproduce, retained ones such as the base game, Creation Club or your exclusions, inactive ones and unreadable ones; the card says how many of each). Eligible + Ineligible is always the total. Each is broken down by file type: ESL, ESL-flagged ESP, ESP and ESM (an ESM with the ESL flag counts as an ESM; its tooltip says how many). Click a card to filter the table to it; the **Ineligible** chip shows the same plugins as the card.

**Redundant** lists the plugins none of whose records reach the game (copies of the original, or replaced by later plugins) and how many slots switching them off would free. Select one to see why, and whether something still needs it: a plugin that stays and has it as a master, its own archives (`<name> - Main.ba2`) or `.ini`, or a script or settings file naming it. Plugins that add new records are never listed. Plugins that will compile give up their slot with your next build anyway, so the ones that stay gain you the most. It needs a Scan and Analyse in this session. No file shows everything a mod is for, so check its page first. On the command line, `fo4mx recommend` prints the same total.

**Switch Off…** (below the details) switches off the ones you tick. Close your mod manager first. One that another plugin needs takes that one along, and the window says how many slots this frees and whether your newest save was made with any of them: such a save loses nothing stored under them, but the game warns that content is missing, so keep it until a new one has loaded. Your newest saves and `plugins.txt` are backed up, and the plugins are kept out of later builds. Then **Scan** and run an **Update Build** before you Apply. **Switch Back On…** undoes it, for all or some of them. **Copy List** gives you the names instead, to switch them off in Vortex or Mod Organizer 2 yourself.

**Blocking Types** lists every record type the compiler does not support yet that appears in your load order:

- **Would Unlock:** plugins that become compilable if only this type were supported. This includes plugins currently kept because something depends on them.
- **Only Blocker In:** plugins where it is the only unsupported type.
- **Found In:** how many active plugins contain the type, and how many records.
- **Category** and **Support:** the type's group (Items, World, Quests and Dialogue, …) and how the compiler treats it: *Compiled*, *Preserved* (stays in its plugin, with the reason), or *Unknown record type*. An unknown type is not part of Fallout 4: the plugin may be for another game, or damaged. The plugin's reason says so too.

Select a type to see each plugin it blocks and everything else that plugin needs.

**Export…** (top right) saves a text file with every blocking type and the plugins it holds back, and every plugin's load order position, type, header flags, eligibility and reason, record types with counts, mod, masters and author. It is useful for planning which record types to support next.

![Blocking types](images/13-blocking-types.png)
 The detail panel shows masters, dependents, record types, archives and the **exact reason** a plugin can or cannot be compiled. Use **Exclude from compilation** to keep a plugin.

### Conflicts

- **Hard Conflicts** (type 3): two plugins changed the same field differently. Someone loses.
- **Compatible Merges** (type 2): plugins changed different things. Last-plugin-wins would lose edits; compilation merges them.
- **Simple Overrides** (type 1): nothing is lost.
- **Not Merged**: record types the app does not compile (today only the *Candidate* placed types PBAR, PBEA, PCON and PFLA; see **Plugins → Blocking Types**). They are never merged: the winning plugin's version is used as it is, and the **Handling** column says *Not merged*. They are compared record by record:
  - **Conflict (Not Merged)**: two plugins changed the record independently, so the winner drops the other's change. The summary names whose changes are dropped. Change the load order or make a patch in xEdit.
  - **Simple Override**: one plugin changed it, or each later plugin was made with the earlier one as a master and builds on its version.
  - **Winner only**: types that are compiled but not merged field by field (strategy *Winner*). Their conflicts are classified the same way, and compiling writes the winning plugin's version whole, references rewritten. Choosing another plugin under **Winner when compiling** is not available for them.
  - The field table, when shown, is a generic comparison for information only. Its last column is **Used in Game** (the winner's version), not a compiled result, and **Winner when compiling** is disabled.
- **Critical**: the winner deletes a record.

Every override is compared with the version it was made against (the last earlier version in its own masters, as xEdit does), not with the original record.

**Changes not in the winning version** (Conflict Report, and `changes` in its JSON). This table lists every change a plugin made that the winning version does not hold, with what the load order shows about it:
- **not made with it as a master:** the winning plugin never had the change. This is the usual "lost edit".
- **no longer contains it, holds another value, or holds the earlier value again:** a later plugin built on the change's plugin went on to differ.

Changes are traced through the whole chain, so an edit made and lost in the middle is listed even when the original record and the winner look the same. Elements of a list are matched by what they are, not their position. Reordering a keyword list is no change; reordering a form list is.

Notes on a row:
- another plugin's competing value;
- the same element added by another plugin;
- data the app does not understand.

**Compatibility patch plan** (Conflict Report, below the changes; CLI `fo4mx plan`). For each record with changes the winner lacks, it says what a compatibility patch would do with each change, starting from the winning version:
- Green changes are carried by default.
- Yellow ones wait for your decision; until then the winner's value is kept.
- Red and Unknown ones are never carried.

A record is **Ready**, **Needs decision**, **Blocked** (for example, you chose to carry two different values for the same field) or has **Nothing to carry**. The plan also lists the extra masters a patch would need.

To decide in the app: select a record in the **Conflict Centre** and open its **Your choices** tab (beside **Fields**; it opens by itself when a change waits for you). It lists each change the winner lacks:
- what the change was, which mod made it, and what became of it;
- its class and the rule that decided it;
- an **In the patch** choice: *Default*, *Carry forward* or *Keep the winner's value*. Red and Unknown rows show *Never carried*.

**Form lists (FLST)** keep their order: scripts and workshop menus read them by position, so every change to one is Yellow (your decision). An element a mod added shows where it went ("after 10mm Pistol", "first"). Carried, it goes in the same place: after the nearest element before it in that mod's list that the patched list also has (or before the nearest one after it, or at the end). A record whose list then holds the element somewhere else (for example, the winner already has it elsewhere) is not written from the plan.

A choice is saved at once. The tab shows the record's status, any problem (for example two different values chosen for the same field), and the masters a patch would need. The tab needs Analyse to have run in this session. Compile again to write the result.

To record a choice from the command line: `fo4mx plan <install options> carry|keep|default <Plugin.esp:OBJECTID> <change id>`. The ids are listed by `fo4mx plan` and in the Conflict Report's JSON. Choices are saved in `patch_plan_decisions.json` next to the database and kept across scans. **Apply the compatibility patch plan** (Compilation page, off by default; CLI `--apply-patch-plan`). With this on, compiling writes the plan:
- **What each record becomes:** every record the plan marks Ready is written as its winning version plus the changes the plan carries.
- **Where it goes:** to `Multiplexer_Patch.esp` when only mods that stay in the load order hold the record; to an output when a compiled mod does.
- **Checks:** each record must hold every planned change before it is written. If the mods changed since you made your choices, the record is written as it would be without the plan, and a warning says to analyse again and review.
- **Report:** the Validation Report lists each record written this way, with the changes carried and the mods they came from.
- **Verification:** after export, the written plugins are read back and compared with the plan.

After changing your choices, compile again.

Each row also has a class: whether carrying the change into a patch matches a documented rule. **Green** is low risk, though not guaranteed. **Yellow** needs your review (competing values, a later plugin that removed or replaced it, record flags, form lists, removals, a new master). **Red** is never carried automatically (scripts, conditions, object templates, quests, cells, deleted records, data the app does not understand). **Unknown** means there is no rule for that record type. The report counts each class. The table states facts, not intentions: it never says a plugin removed something on purpose. It is the first step of the compatibility patch work (`docs/COMPATIBILITY_PATCH_RESEARCH.md`); nothing is merged from it yet.

Finding conflicts:

- **Not Merged** shows only the conflicts in record types the app keeps as they are.
- **Click any column header** to sort by it (Winning Plugin, Editor ID, Severity, Written To, …). Click again to reverse.
- **Plugin** + **is involved / wins / loses** shows only the conflicts of one plugin. For example, "MyPatch.esp loses" lists every record where your patch is overridden. The list shows how many conflicts each plugin takes part in and how many it wins. The box is a search: type any part of a plugin's name (any case, anywhere in the name, so "perk" finds "True Damage - Perk Module.esp") and pick one of the suggestions; clear the text to show every plugin again.
- **Winner for Listed…** (with a plugin chosen in the filter) gives a whole list the per-record **Winner when compiling** choice: *Make the plugin win every listed record* uses that plugin's whole version of every listed record it takes part in, whatever the load order; *Back to automatic* undoes it. Both ask first. Use it when two mods rewrite the same records and you prefer one of them, for example "YAE + PBT Compatibility Patch.esp loses" to keep You Are Exceptional's perks over a perk mod that loads later. What the other plugins changed in those records is then lost, including changes the build would have merged or carried.
- **Double-click** a row to filter by its winning plugin.
- **Written To** shows which generated plugin (a `Dummy_Plugin_XX.esp` or `Multiplexer_Patch.esp`) carries the resolved record after compiling. It is empty when last-plugin-wins still applies.
- **Clear Filters** resets the type, search, plugin and sort.

Select a record to see the override chain and a grid of every field per plugin:

- green: the value that wins
- red: a value that is replaced
- yellow: a value merged in from a plugin that is not last
- blue column: what the compiler will write

**Winner when compiling** lets you force one plugin's version of the record. The choice is stored in the database and survives rescans.

**Choices…** saves your choices to a file or applies one: the winners when compiling and the compatibility patch plan's carry/keep choices (`Multiplexer_Decisions.json`). Use it to keep them safe before a reinstall, to move them to another PC or profile, or to share them with someone who uses the same mods. *Import choices (add to mine)* adds the file's choices to yours (a choice for the same record is replaced); *(replace mine)* clears yours first. Choices are matched by plugin name and the record's object ID (6 hexadecimal digits, without the load order index xEdit shows in front), not load order position, so a file applies to another load order with the same plugins; choices for plugins you do not have are kept and listed, and apply once those plugins are there. Patch plan choices apply at once, winners at the next Analyse. Every export writes the choices it was made with into its folder as `Multiplexer_Decisions.json` (with the plugins excluded from that build, for reference), so a build can be made again from them. The command line does the same: `fo4mx decisions <install> export <file>` and `fo4mx decisions <install> import <file> [--replace]`.

Reviewing what waits for you:

- **The card at the top** says how many records wait for your choice (changes by other mods that the app will not carry on its own) and how many have your choices saved. **Review Them** lists only the waiting records and opens the first; **Accept Automatic for All** accepts every one of them after asking.
- **The chips** (All, Waiting for you, Your choices, Hard Conflicts, ...) show how many records each holds. The **Review** column says *Waiting for you*, *Your choice*, or nothing.
- **Select a record** and the card under its name says in plain words what happens to it: who wins, whether edits are merged, and whether anything needs you.
- **Accept Automatic** keeps the automatic result for that record: each change that waits keeps the winning plugin's value, which is what the game uses today, and the record stops waiting. The next waiting record is selected, so a list can be worked through one button at a time. **Next Waiting** skips to it without deciding.
- A choice you make by hand (a winner, or a change under *Your choices*) is saved at once, the panel says so, and the record shows *Your choice*. Choosing *Automatic* or *Not decided* again undoes it. Accepting never changes choices you already made.
- Right-click a column header to show or hide columns (Origin and Summary are hidden at first). Drag the bar between the list and the panel to give either more room.

### Assets

**Conflicting** lists every path provided by more than one source. Select an asset to see the winning mod, the reason (loose beats archive; later archives beat earlier ones; higher mod priority wins) and every alternative. Select an alternative to preview it. Textures show resolution, format, mip levels and an image (BC1–BC5 and uncompressed formats). Meshes show their block structure and referenced materials. Materials show their texture slots.

### Dependencies

- **Plugins**: the master graph, coloured by eligibility. Double-click a plugin to show only its masters and dependents.
- **Records**: search an Editor ID or FormID to see what a record references (green) and what references it (yellow). Double-click to re-centre.
- **Details panel** (right of both graphs): click a plugin or record to see it in full, since the boxes in the graph shorten long names. For a record that means its type, FormID, the plugin that created it and the one that wins, and every reference in both directions with the field that holds it. The panel scrolls.

![Record details](images/15-record-details.png)
- **Missing Requirements & Breakages**: missing masters and references to records that do not exist. These are problems in the mods themselves, typically a patch made for a different version of the mod it patches, or a record a mod removed in an update. The game reads such a reference as "none". Compiling keeps that behaviour: the reference is written as none and listed under **Broken in Source** on the Validation page, and the plugin is compiled normally.
- **Cleaning**: the mod-cleaning checks described in the xEdit documentation (chapter 7), for every plugin in your load order. **The app only reports these; it never changes a plugin.** Choose a category at the top right; select a row for the likely cause and the usual fix.
  - **Identical to Master (undoes changes)** (Warning): a record saved unchanged from the plugin's masters that loads after plugins that did change it, so their changes are lost. Clean the plugin's ITMs in xEdit, or load it earlier.
  - **Identical to Master (summary)** (Info): how many unchanged records each plugin has, with examples. Usually harmless.
  - **Deleted Reference** (Warning): a placed object or NPC deleted from a master. A significant cause of crashes; xEdit fixes it with *Undelete and Disable References*.
  - **Deleted Navmesh** (Warning): can crash the game and needs manual cleaning.
  - **Deleted Record** (Info): another record type deleted from a master.
  - **Injected Record** (Info): a new record in another plugin's FormID range. Sometimes deliberate.
  - **Circular Leveled List** (Error): leveled lists that contain each other, directly or through others. The game can loop forever when it resolves them.
  - Findings in the base game, DLC and Creation Club files are always **Info**: the xEdit documentation says not to correct errors in official files.

  Identical-to-master records are measured against the plugin's own masters' version, as xEdit does. For record types that are not merged, the comparison is byte by byte. With field comparison on (Settings), an override whose bytes differ only because of master order or compression is still recognised as identical. Otherwise such a record is not counted as identical.

![Cleaning report](images/16-cleaning.png)

## 5. Compile

Open **Compilation**:

- **New quests, dialogue and NPCs** (Compile more plugins, on by default): plugins that add new quests, dialogue, scenes or NPCs compile like any other; their voice files and faces are copied under the new FormIDs, and start-game-enabled quests are listed in the outputs' `.seq` files. Turn it off (or pick **Safest**) to keep such plugins in the load order, for example in the middle of a playthrough: running quests are tied to their FormIDs, so a save made before compiling loses them. Overrides of quests, dialogue and NPCs still compile. CLI: `--no-new-quests-npcs`.
- **Plugins to compile** (after Scan and Analyse; used by the next Compile): every plugin that could be compiled, with a switch, its status and its record types.
  - **All eligible** (default): every plugin that can be compiled is, unless you switch it off (the same as excluding it on the Plugins page).
  - **Only the ones I choose**: nothing is compiled until you switch it on, so a mod you install later is never compiled by surprise. Use it to compile only some mods, such as weapons or armour. Switching to it starts from what compiles now.
  - **Filters**: search by name, show only plugins that will compile, are switched off, or cannot compile, and **Any record type** narrows the list to plugins with, for example, `WEAP` (weapons); **Switch on shown** / **Switch off shown** then set them all at once.
  - A plugin that stays in the load order keeps its masters there too: switching one off can stop a mod it needs from compiling, and the list shows that at once (hover a status for the full reason). Your choices are saved at once. A plugin an earlier build compiled that you switch off is your choice, so it returns to the load order without the Returning Plugins stop. On the command line: `--only <plugin>` (repeatable) compiles only those.
- **Output plugins**: the most output plugins the compiler may create (1 to 64), or **Automatic**: the fewest output plugins whose master lists all fit (each plugin can have at most 254 masters); the number used is shown after Compile. Each count tried is a whole allocation (seconds on a large load order), so a rebuild starts from the last build's count, and each validation round from the round before: two tries (one fewer does not fit, that count does) usually settle it. The first build tries 1, 2, 4, ... and then narrows down; the log line `Automatic output count: 21 output plugins (2 tries, starting from the previous build's 21)` says which. Fewer outputs take fewer load order slots, each being larger.
  With a fixed number: It fills them in order and starts a new one only when the current one holds its share of the records (at least 2 MB), so a small load order uses fewer; unused ones are not written. Every output that is not ESL-flagged takes one of Fallout 4's **254 full plugin slots**, shared with the plugins that stay enabled; validation stops the export if the total passes 254 (and warns above 240). Outputs master each other, so the worldspace output has 254 minus this number of masters left for the plugins it needs. There is no benefit in more outputs than the load order needs: raise it when outputs grow very large (100 MB and more) or the worldspace output runs out of masters.
- **Name prefix**: `Dummy_Plugin_` by default (outputs are `<prefix>01.esp`, `<prefix>02.esp`, …). Any other prefix works the same; **Default** puts `Dummy_Plugin_` back. After changing it, the earlier build's outputs keep their old names: remove them from the game once the new build is switched on (they are recognised as outputs, never read as sources).
- **Record allocation** decides how records are spread over the outputs; it does not change what the game sees. In every strategy a record goes into the same or a later output than the new records it references, cells, worldspaces and quests with dialogue go together into the last outputs, and a record keeps the output it had in the previous build when `Multiplexer_FormMap.tsv` is in the output folder (so saves keep working).

  | Strategy | What it does | Good for | Trade-off |
  |---|---|---|---|
  | **Balanced size** (default, recommended) | fills outputs one after another to about the same size, in dependency order | almost every load order | a record's output says nothing about its type |
  | **Grouped by record type** | gives each group of record types (the catalogue's allocation groups: items, actors, quests, world, …) its own outputs, sized by how much of it there is | browsing the result in xEdit | outputs reference each other more (more masters), uneven sizes |
  | **Balanced, with my rules** | balanced size, then rules such as `WEAP=3` (a record type) or `MyWeapons.esp=5` (the defining plugin, or a compiled plugin that changes the record) send records to that output | keeping a mod's records together in a known output | dependencies still win, so a rule is a preference, not a guarantee |

- **Merge compatible edits**: on by default. Turn it off for strict last-plugin-wins.
- **ESL-flag outputs**: an output with 2,048 or fewer new records is ESL-flagged and takes no full slot. Outputs with new cells or worldspaces never are.
- **Room to grow** (Output, under Light outputs; 200 by default): a new output is ESL-flagged only when it leaves this many of the 2,048 new-record places free. An output keeps its light or full state on rebuilds (switching gives its records other FormIDs), so an output made light while nearly full would have to become a full plugin, and break saves, when a mod update adds a few records. An output that fits but without the room stays full, with an Info note in Validation saying why; more outputs spread the records thinner. Outputs that are light already are not affected. CLI: `--light-headroom N`.
- **Undescribed data is never guessed at.** Record data is read field by field from layouts taken from xEdit, so every reference to another record (FormID) is known and moved to its new FormID. Bytes the layouts do not describe (a subrecord the definitions do not list, data past a known layout, a condition function xEdit does not know) are kept exactly as written, never rewritten. They are moved only when they provably mean the same in the output: every 4 bytes at any position are zero, or name the same plugin at the same position in the source's and the output's master lists. Otherwise the record's plugin is kept out (**Kept Out Automatically**, category *Undescribed Data*, naming the plugin, the record, the subrecord, the byte range and the value). There is no option to rewrite values because they look like FormIDs (an earlier "advanced" option was removed).
- **Conflict resolution patch**: also writes `Multiplexer_Patch.esp`, similar to Wrye Bash's Bashed Patch. Plugins that stay in the load order still lose edits to last-plugin-wins: two mods adding to the same leveled list, form list or keyword list, or changing different fields of the same record. The patch carries the merged record instead, and respects winners you forced in the Conflict Centre.
  - It only overrides existing records, so it adds no FormIDs, is always ESL-flagged and takes no full load order slot.
  - It must load last. The proposed `plugins.txt` puts it there.
  - It covers the same record types as compilation. NPCs, quests and world data are not merged.
  - A patch can have at most 254 masters. Larger load orders get `Multiplexer_Patch_2.esp`, `_3`, and so on. Every one is ESL-flagged, so they take no full slots.
  - **Patch only** writes just the patch and compiles nothing, so no FormIDs change and no plugins are disabled.

Press **Compile**. Everything happens in memory and is then validated. The **Validation** page lists every finding. Errors block export. [Reading the Validation page](#reading-the-validation-page) explains its checks.

## 6. Export and switch over

**Test Steps…** (beside Ready to Test?) is the testing guide as a checklist for the build you exported last: export, Ready to Test?, Apply to Game, play a session, read the Last Session Summary, then keep the build or Switch Back. The app ticks what it sees happen (Ready to Test? with nothing marked ✗, Apply, the game closing after Apply, the summary read after that, Switch Back); **Do Next Step** opens the next one, and any step can be ticked by hand. The list is kept until you export a newer build (applying an older one does not tick anything on it), and **Start Over** clears it. Once begun, the Dashboard shows where it is until you keep the build or switch back, and the support bundle includes it (`test steps.txt`).

**Ready to Test?** (beside Apply to Game) checks, before you switch over, what the [testing guide](TESTING_GUIDE.md) asks for:
- validation found no errors;
- the build is exported (or the latest export still fits);
- the plugin slots after switching over;
- whether your newest save would lose anything, and when it loses records, which plugins they come from (*Nora, level 45 uses 9 plugins that lose 12,400 records: TheSewers.esm (8,100), …*; only the outputs the save lists count);
- **memory**: RAM, how much commit (RAM plus page file) is already in use before the game starts, the page file setting (none, system managed, or fixed and how large) and the load order's textures (total, and how many are 4K and up). A note, never a failure: no page file, a fixed one under 16 GB, less than 16 GB free commit (close other programs first), less than 16 GB of RAM, or thousands of 4K textures with under 24 GB of RAM. A large load order can use over 20 GB, and when RAM and the page file run out the game crashes or hangs wherever it is. Windows only; nothing is changed;
- F4SE when the archive loader or the Diagnostic Recorder needs it;
- **F4SE plugins** the last game start did not load (from `f4se.log`), each with the cause: built for another game version, Address Library missing, a DLL it needs missing (error 126), and so on. A DLL that is not an F4SE plugin (a library) is left out. Nothing is said when there is no `f4se.log`;
- **F4SE plugins installed but not in f4se.log**: F4SE did not see them at the last start (installed since, not deployed then, or the game started without F4SE);
- **a mod without its DLL**: a mod whose plugin is on and whose scripts called functions no loaded F4SE plugin provides in the last session, while it installs no F4SE DLL (the DLL was removed and the plugin left on, as with Vertibird Combat);
- **Papyrus logging**: a note when `bEnableLogging` is off in Fallout4.ini / Fallout4Custom.ini, since the Papyrus checks then have nothing to read, with the lines to add for the test;
- **the Papyrus log**, when the last session's is 25 MB or more or has scripts calling functions no loaded F4SE plugin provides: the scripts behind it and their mods (a mod whose DLL was removed but whose plugin is still on);
- a crash logger (Buffout 4).

Each line is OK, NOTE or FAIL. FAIL means fix that first. Command line: `fo4mx ready <install> [--save save.fos]`, which exits with code 2 when not ready.

**The Compilation page.** Options on the left, results on the right, and the actions at the bottom in the order you use them (Compile, Export, Ready to Test?, Apply to Game, Test Steps), with the progress of compile, export and apply above them. **More** holds Open Folder, Build History and, when there are any, the plugins you allowed back; **Switch Back** appears after an Apply. Every option has a one-line description; the **?** beside it explains it in full. **Presets** at the top right set the switches in one click; they never change the number of outputs, their name, the folder or the allocation:
- **Safest** (start here): combine compatible changes only; plugins that add new quests, dialogue or NPCs stay in the load order.
- **Recommended** (once a Safest build works in game): also apply your patch choices, merge cell settings, translate previs files, build Multiplexer_Patch.esp, and compile new quests, dialogue and NPCs.
- **Advanced**: your own switches, including the risky ones (light outputs, placeholders, Master Redirection, broken references as null); shown when the switches match neither preset.

Neither preset turns on light outputs, placeholders or Master Redirection: choose those yourself once a first build works. A first run starts on **Safest**; settings you saved are kept. Until you dismiss it, a notice at the top of the page says the app is alpha software and how to try it safely.

The options come in cards, top to bottom, each answering one question:
- **Plugins to compile:** which plugins (all eligible, or only the ones you choose).
- **Output:** how many output plugins, their name, the folder, and **Light outputs**. Its **Room to grow** appears while Light outputs is on.
- **When mods change the same thing:** combining changes, your patch choices, cell settings, previs files.
  **Merge NPCs and other whole records** (experimental, off in both presets) extends *Combine compatible changes* to record types the game otherwise takes whole from the last plugin: NPCs, leveled spell lists, locations, encounter zones, classes and combat styles. When two plugins change different parts of the same NPC (one adds a faction, another renames it), both changes are kept; an NPC's appearance (race, head parts, face morphs, tints and the rest of what its FaceGen is made from) is always taken as one piece from the last plugin that changes it, so the face matches its FaceGen files. Records of compiled plugins are merged in the outputs; when every plugin that changes a record stays in the load order, the merged record goes in Multiplexer_Patch.esp (with the patch on). Quests, races, packages and cells are not merged this way. To go back, turn it off and run **Update Build**. Command line: `--merge-whole-types`.
- **Compile more plugins:** new quests, dialogue and NPCs; placeholders for unused masters; Master Redirection. Under each switch, a line from the last Analyse says what it changes on your load order, for example "3 plugins could be redirected, freeing 7 plugins they hold back". It also says plainly when a switch cannot work with your setup. The two marked **Mod Organizer 2** need the output folder inside MO2's mods folder.

![Compilation options](images/07b-compilation-options.png)

**Patch** (Multiplexer_Patch.esp, patch only), **Advanced** (record allocation and rules, broken references as null) and **How to install** (the steps for your mod manager) open with a click; closed, they show their current settings in one line. The page has two tabs. **Build** holds the options and the results: the last build (plugins compiled, outputs, records), each output's size, errors, warnings and plugins kept out (each with a link). **Output Details** has the whole width for the Output Plugins, Generated Records, FormID Mappings and Assets Used tables and the record trace (*Every record, FormID and asset: Output Details* on the Build tab opens it). Compile, Rebuild and Export show the Build tab, where their progress is.

**Export** builds one installable mod, the same for every mod manager, in a folder of its own. Every export gets a new folder; an earlier export is never moved, renamed, deleted or changed:

```
<output folder>\                         Settings / Compilation page: "Output folder" (default <game folder>\Multiplexer Output)
├── Multiplexer Latest.txt               names the latest finished export
├── Multiplexer Output 081126 154512\    an earlier export, left exactly as it was
└── Multiplexer Output 081126 163020\    this export
    ├── Data\                            everything the game loads (see below)
    ├── Multiplexer Output.zip           the Data folder, zipped (Data\ at its root): install this
    ├── Multiplexer_DisablePlugins.txt, Multiplexer_plugins.txt, Multiplexer_Archives.ini, Multiplexer_Instructions.txt
    └── Multiplexer Reports\           Multiplexer Report.html, .txt and .json (every report in each)
```

- **While it is written** the folder is called `Multiplexer Output DDMMYY HHMMSS.tmp`; it gets its final name only when everything is written, and only then does `Multiplexer Latest.txt` name it. An export that fails or is interrupted stays `.tmp` (with `MULTIPLEXER_BUILD_FAILED.txt` saying why when it failed): it is never taken for a finished export, and the latest export stays the latest.
- **Two exports in the same second** get ` (2)`, ` (3)`, …; an existing folder is never reused.
- **You can keep an earlier export open** in File Explorer, xEdit, Mod Organizer 2 or the game while exporting again: nothing in it is touched.
- **The next build** reads its history (the FormID map that keeps FormIDs the same from build to build, the lists of copied files) from the latest finished export, or, before the first export of this version, from the single output folder earlier versions used.
- **Old exports** stay until you remove them. When there are more than you keep (3 unless you change it), the Dashboard says how many older builds there are and how much space they use. **Manage builds** (on the Dashboard or the Reports page) lists every build with its date, size, whether it is the latest or the one the game uses, and whether it saved reports; choose how many of the newest to keep and **Delete older builds** (after a confirmation) deletes the rest and any unfinished `.tmp` ones. The latest build and the one Apply to Game last switched the game to are always kept. From the command line, `fo4mx clean-outputs [install options] --keep 5` deletes all but the newest 5 (never the latest or the one in use), with `--unfinished` also `.tmp` ones. Only Multiplexer's own export folders are touched (named like an export and holding its `Multiplexer_Run.txt`); one in use is skipped and left as it is. Your database, backups made by earlier versions and anything else in the output folder are never touched.
- **A folder inside Mod Organizer 2's mods folder** as the output folder makes every export a mod of its own in the mods folder (`Multiplexer Output DDMMYY HHMMSS`); Apply to Game enables the newest and switches the earlier export mods off (their folders stay).
- **The game's own `Data` folder** as the output folder writes the plugins there directly, as before (no export folders, no zip).
- Multiplexer's own results database and build cache, wherever they are, are never put in a zip.

After writing `Multiplexer Output.zip`, the export reads it back the way an extractor does (7-Zip, which Vortex uses): every file's header, data and CRC, several files at a time and each in pieces of 4 MB (an archive of several GB in the zip needs no more memory than a small file). A zip that fails is renamed `Multiplexer Output.zip.damaged`, the log says which files failed, and Apply to Game does not offer it. To check a zip yourself, for example one Vortex calls damaged: `fo4mx verify-zip "<path>\Multiplexer Output.zip"` (exit code 2 when damaged).

Install `Multiplexer Output.zip` like any other mod, and make it win over every other mod (install it last):
- **Vortex:** let **Apply to Game** copy it to Vortex's downloads folder (see below), or drag the zip onto the Mods page; install and enable it, and let it win every file conflict (load after all other mods).
- **Mod Organizer 2:** *Install a new mod from an archive*, enable it, and keep it at the bottom of the left pane.
- **Manual:** extract the zip into the game folder (its Data folder merges with the game's).

The package is identical for every mod manager; only these instructions differ. (Advanced: an output folder set to a mod inside Mod Organizer 2's mods folder is used as the mod directly, and the zip is still written inside it; then compiled plugins that have archives get archive loaders instead of loose copies and INI entries. That is the only case where the generated files differ, because only there can the app check that the output mod overrides the original plugins.)

Files the game reads (they mirror the `Data` folder layout because the game finds them by path):

| Files | Why they are there | Needed |
|---|---|---|
| `<prefix>XX.esp`, `Multiplexer_Patch.esp` | the compiled game state and the conflict patch | always |
| `seq\<output>.seq` | start-game-enabled quests of each output; the game reads a plugin's SEQ file by its name | when an output has such quests |
| `sound\voice\<output>\…` | voice files of compiled new dialogue lines, renamed to the line's new FormID (the game finds voice by plugin name and FormID) | when compiled mods have voiced lines |
| `meshes\actors\character\facegendata\facegeom\<output>\…`, `textures\actors\character\facecustomization\<output>\…` | FaceGen of compiled new NPCs, renamed the same way | when compiled mods have NPCs with FaceGen |
| loose copies of meshes, textures and other files | without archive loaders, compiled plugins' archives load earlier (from the INI list); each file such an archive wins today is written loose so it keeps winning | Vortex / plain installs |
| copies of scripts and configs | the Advanced Users Auto-Merger's relinked copies, which must override the originals | when the Auto-Merger is on |
| archive loaders (same file name as the compiled plugin) | empty ESL-flagged plugins that keep a compiled mod's archives loading in place | MO2 with the output in the mods folder |
| master placeholders (same file name as the compiled plugin) | the same empty ESL-flagged plugin, for a compiled master that plugins staying in the load order list but do not use (**Placeholders for unused masters**, Compilation page → Compile more plugins; off by default) | MO2 with the output in the mods folder |

Files for you and for the next build (the game does not read them; nothing needs F4SE or any other runtime component). The build's records (`Multiplexer_FormMap.tsv` and the copy lists) are in `Data`, so they are installed with the package and the next scan finds them even if the `Multiplexer Output` folder was deleted; the notes (lists, INI line, reports) are next to `Data` and are not installed:

| File | Purpose |
|---|---|
| `Multiplexer_FormMap.tsv` | every old → new FormID; read by the next compilation to keep the same FormIDs (save compatibility) |
| `Multiplexer_CompiledPlugins.txt` | the outputs and the plugins this build compiled; the next build reads those plugins as sources while they are switched off |
| `Multiplexer_Archives.ini` | a copy of the archive line **Apply to Game** writes into `Fallout4Custom.ini`; the game does not read this file itself |
| `Multiplexer_RegisteredArchives.txt` | archives Apply to Game added to the INI, so the next build compares with the load order as it was |
| `Multiplexer_ArchiveWinners.tsv`, `Multiplexer_Voices.tsv`, `Multiplexer_FaceGen.tsv`, `Multiplexer_Relinked.tsv`, `Multiplexer_Previs.tsv` | what each copy above is and where it came from (Pre-Check reads them to see whether the originals were updated); the next export removes copies no longer needed, and the next scan does not mistake them for mod files |

**Move precombined new cells** (Compilation page, *Compile more plugins*, off by default, experimental; CLI `--move-precombined-cells`): a plugin that adds a new cell with precombined meshes or previs data normally stays in the load order, because the game finds those files by the plugin's name and the cell's FormID, and compiling changes both. With this on, a new **interior** cell compiles when its files can move exactly: no "clean" precombines (`- Geometry.csg`, `.cdx`), every mesh its `XCRI` names installed and naming the cell in its string table, its own previs file, and not a light output. Each mesh is copied to `meshes\precombined\<output>\<new FormID>_<mesh>_OC.nif`, and the cell's one physics mesh (the collision of everything combined in it) to `<new FormID>_Physics.nif` beside them, with the cell's FormID renamed inside (same size, read back), and the previs file is translated into the output's numbering at `vis\<output>\<new FormID>.uvd`. A cell that names no precombined mesh and has no previs file has nothing to copy, and simply compiles. If a mesh changes between Compile and Export, the export stops and asks you to scan and compile again. The copies are written loose and listed in `Multiplexer_Precombined.tsv`; a later export removes those it no longer makes, and Switch back takes them away with the output. **More → Cells to Walk Through…** (also in Test Steps, once an export has moved a cell) lists each moved cell, the ones with the most meshes first, with its console command (`coc <cell>`), its mod and the place its door leads in from; **Looked Right** and **Had a Problem** keep what you saw for the build being tested, and the Support Bundle includes it (`moved cells.txt`). The export writes the list as `Multiplexer_MovedCells.tsv`. Validation lists the same cells under **Precombined Cell Moved**. Walk through them (no flicker, no missing walls, objects in place) before relying on it. Anything that cannot be done exactly keeps the plugin out, as before. It needs *Translate previs files*, so turning it on turns that on, and turning that off turns this off. Exterior cells are not moved (stage PC3).

**Translate previs files** (Compilation page, on by default; CLI `--no-previs-translation` turns it off): a cell written to an output wins in game, so its previs file (`vis\<plugin>\<cell>.uvd`) is read in the output's numbering, and the export writes a translated copy loose (`Multiplexer_Previs.tsv`). Turning it off writes no copies and uses the original files. It changes only what the export writes: the previs checks still run, a previs file that cannot be translated still keeps its cell's plugins out, and the same plugins compile. It is there to compare the two in game.

**Merge cell configuration** (Compilation page, off by default; CLI `--merge-cell-config`): when several mods change the same cell, the cell written to an output keeps the winning mod's precombine and previs data, and takes the last real change of each configuration field from the other versions: lighting (XCLL), lighting template, location, encounter zone, music, acoustic space, image space, god rays, sky/weather region, water, water height, exterior LOD, the cell's flags (Has Water, Public Area, Show Sky, Off Limits, Can't Wait...) and its regions (every version's regions together). A version that only repeats the base game's value is not a change. It never touches PCMB, XCRI, XPRI, VISI, RVIS or the No Pre Vis flag, and leaves partial cells as they are. Each field taken is listed in the Validation Report under "Cell Configuration", with the mod it came from. Like FO4CheckPrevisbines' "Fix only Cell Config Conflicts". Worldspaces are merged the same way for their climate, water, LOD water, water environment map, music, map image, max height data, encounter zone, lighting template and location; their parent worldspace settings are never changed. A cell or worldspace whose winning mod stays in the load order (no output would write it) is written, merged, to `Multiplexer_Patch.esp`, which loads last; an exterior cell goes with its worldspace, so the patch also holds that worldspace (the game's current version when nothing changes it), unless an output already holds the worldspace, in which case the cell goes into that output. One whose versions bring nothing forward is not written. When such a cell has its own previs file, the file is translated into the numbering of the plugin now holding the cell, as for compiled cells; a file that cannot be translated leaves the cell as it is. **Large references** (worldspace RNAM) are kept as the game uses them today: when compiling would change which list is in force (the plugin that supplied it is compiled, and the winner has none), the written worldspace carries today's list, translated, and the Validation Report lists it under "Large References". When today's list cannot be told exactly (it depends on whether the game takes the last plugin's list or each cell's last list), the worldspace is left as it is with a warning.

An ID in a previs file that points to no record today (a record its plugin does not contain, or a master index past the plugin's master list) finds nothing in the game now. The translated copy gives it an ID in the output's own range, above every record the output holds, that finds nothing there either, one per distinct ID, so the game behaves as it does today. The "Previs Numbering" line for the file counts them and names the first few. Only IDs of records that exist but cannot be expressed in the output still keep the cell's plugins out.

**Cell inheritance:** as the game reads each version of a cell in load order, a non-partial version's record flags, PCMB and VISI become current (even when blank), its previs (XPRI) and precombine (XCRI) lists only when present and not empty, and a partial version (flag 0x4000) changes none of these (PJM's previsbine guide). Compiling removes the compiled versions and loads the written one last, so the compiler works out the lists the game uses today from the whole chain and writes them into the cell ("Cell Inheritance", Info, names where each came from). A cell is also written when it would otherwise equal the version that stays but a compiled version supplies its lists. Only a partial version written over a compiled version it takes its fields from cannot be expressed: then the plugins compiling that cell stay in the load order ("Cell Inheritance", in the Kept Out list).
| `Multiplexer_ArchivePriority.txt` | only when loose copies are off: files whose winning archive would change |
| `Multiplexer_ArchiveLoaders.txt` | MO2: which compiled plugins have an archive loader |
| `Multiplexer_DisablePlugins.txt`, `Multiplexer_plugins.txt` | plugins to disable (and, under "Enable these", plugins an earlier build compiled that this one keeps), and a proposed `plugins.txt` (for Vortex and manual installs) |
| `Multiplexer Reports/` | every report in three files: `Multiplexer Report.html` (open this: a contents bar jumps to each report), `.txt` (the same as plain text, for sharing) and `.json` (every row, for tools; HTML and text stop at 5,000 rows per table). The Reports page still exports a single report in any format, and reads a past build's saved reports: choose the build under **Showing** (with no scan in this session, the latest build's is shown) |

Then:

1. Install and enable `Multiplexer Output.zip` as above (replace the previous version when you rebuild).
2. On the **Compilation** page, press **Apply to Game…**. It first shows what it will change and what it checked, and changes nothing until you confirm. It refuses (and explains why) when:
   - the build did not finish successfully;
   - more than 254 full plugins (or 4,096 light plugins) would be active after switching over: past 254, plugins take another plugin's load-order index, which crashes the game or loads the wrong records;
   - **manual install:** the output plugins are not in the game's `Data` folder yet, or differ from this build (install the zip first), because disabling the compiled plugins before their replacement is installed would remove their content from the game.
   - the scripts and MCM configs the Advanced Users Auto-Merger rewrote (`MCM\Config\<mod>\config.json` and `keybinds.json`, `Plugin.esp|FormID` pairs, scripts calling `GetFormFromFile`) are not the copies the game loads: another mod's original still wins the file conflict, and it names a compiled plugin, so the MCM menu would look for records that are no longer there (empty menu, settings that do nothing). Under Vortex, resolve the conflicts so the output mod loads after the mods it conflicts with, then deploy; under MO2, give the output mod the higher priority. `Multiplexer_Instructions.txt` lists the files.
   It also warns when compiled plugins are still enabled: the game would then load their records twice. Every change is made together or not at all: each file is backed up first (`<file>.multiplexer-backup-<date>-<time>`, with `-2`, `-3`, … added rather than ever replacing an earlier backup), written whole through a temporary file, and if any step fails the files already changed are restored. Files whose content would not change are left alone. It then:
   **Your saves are backed up first.** Before it switches the load order, Apply to Game copies your 5 newest saves (with their F4SE co-saves, `.f4se`, and medium plugin lists, `.fos.mm`) to `My Games\Fallout4\Multiplexer Save Backups\Before Apply <date time>`, keeping each save's date. The saves folder is the one the game uses: `My Games\Fallout4\Saves` (or the INI's `SLocalSavePath`), or the MO2 profile's own `saves` folder when the profile keeps its own saves. Only the newest 5 backups are kept; when your newest saves are already in the latest backup unchanged (pressing Apply again), nothing is copied. The preview says what will be copied; untick *Back up my newest saves first* to skip it. If the copy fails (for example, the disk is full), nothing is changed. To go back to a save, copy it (and its `.f4se`) into your saves folder and load it with the load order it was made with (Switch back).
   - adds the compiled plugins' archives to `SResourceArchiveList2` in `Fallout4Custom.ini`, in the folder the game reads its INIs from (the MO2 profile when it uses profile-local INIs), so their scripts, textures and meshes keep loading. Archives an earlier build added but this one no longer needs are taken out again. Fallout 4 reads at most 1,023 characters of that line (it reads INI values into a 1,024-byte buffer; X-Cell logs it as `"sResourceArchiveList2":"Archive" Buffer overflow`), and every archive past that point silently never loads: the compiled plugins' scripts go missing (`Cannot open store for class ... missing file?` in the Papyrus log) along with their meshes and textures. So the compiler keeps the list within that length: full plugins first, then light ones, each in load order, and a plugin whose archives no longer fit stays in the load order (*Kept Out Automatically: Archive list full*). Apply to Game refuses to write a longer line, unless the build uses the **F4SE archive loader** (Settings → Archives): then there is no such limit, the package ships `MultiplexerArchiveLoader.dll` with the full list, and the game must be started through F4SE ([Archive Loader](ARCHIVE_LOADER.md)). With more than 255 general or 255 texture archives in the list, the game also needs an archive limit raiser that copes with archives from the list: BSA Limit Expander works; Daytripper 4's `ExtendedArchiveLimit` froze the game at the main menu with such a list (turn it off when using BSA Limit Expander; use only one limit raiser). Apply to Game checks this: it refuses to switch over while Daytripper 4's `ExtendedArchiveLimit` is on with such a list, and warns when it finds no limit raiser it knows. Entries in that line whose archive is in no `Data` folder (left by an earlier build, or mods since removed) load nothing, so they are left out and do not use up the space; the game's own archives are always kept. Every other line of the INI is kept as it was.
   - **Mod Organizer 2:** also rewrites the profile's `plugins.txt`/`loadorder.txt` so compiled plugins are disabled and the generated ones enabled, keeping every other plugin's order and state. Only plugins are switched off: the mods stay enabled, because their meshes, textures, sounds and scripts are still used (the summary says which mods the compiled plugins come from). It works with MO2 **closed** (it writes the profile when it exits and would undo the change), and only once the game would see the outputs: in an enabled mod of the profile (checked in `modlist.txt` as it is now, the highest-priority copy deciding), in overwrite or in `Data`, identical to this build. Two ways to get there:
     - your output folder is a folder in MO2's mods folder: Apply to Game offers to enable that mod in the profile (a new entry goes to the top of the left pane, so it wins every conflict; a disabled one is switched on where it is; every other line is kept);
     - otherwise it offers to copy `Multiplexer Output.zip` into MO2's downloads folder (from `ModOrganizer.ini`; allowed while MO2 runs), to install from the Downloads tab.
     Ghosting is never used with MO2. Settings → *Find Instances* lists the global MO2 instances for Fallout 4 (in `%LOCALAPPDATA%\ModOrganizer`) and lets you pick one; a portable instance is the folder you installed MO2 in.
   - **Manual install:** also rewrites `plugins.txt` (and `loadorder.txt` when there is one) the same way.
   - **Vortex:** in two passes.
     1. With your Vortex downloads folder set (on the setup screen, *Mod downloads folder*, or Settings → Installation → *Vortex downloads folder*: Vortex's `downloads\fallout4` folder; *Use Vortex's Default* fills in `%APPDATA%\Vortex\downloads\fallout4` when it exists, *Check* tests it), Apply to Game offers to copy `Multiplexer Output.zip` there, so it appears on Vortex's Downloads page (restart Vortex if it does not). If an archive of that name is already there you choose **Replace** (the old one is backed up first), **Keep Both** (`Multiplexer Output (2).zip`) or **Cancel**. The message then lists the next steps in order. Pressed again before the package is installed, it does not copy the same zip twice. Without the setting, drag the zip onto Vortex's Mods page. Install and enable it in Vortex, let it win every file conflict, and Deploy.
     2. **Close Vortex** and press Apply to Game again. Once the outputs are deployed into `Data` and Vortex is not running, it rewrites `plugins.txt` (compiled plugins disabled, outputs enabled at the end) together with the INI. Vortex keeps its Plugins page in step with `plugins.txt` and reads it back when it starts; check that page afterwards. While Vortex is running, or before the outputs are deployed, the load order is not touched.
   - **Diagnostic Recorder:** when the export prepared it (Settings → Diagnostic Recorder), the dialog also offers *Also copy the Diagnostic Recorder … to the downloads folder* (ticked by default, Vortex and MO2 with a usable downloads folder). `Multiplexer Diagnostic Recorder.zip` then appears beside the package on the Downloads page; install and enable it as its own mod. One copy is kept: an older one of that name is replaced (backed up first). Without a downloads folder the dialog shows where the zip is.
   - writes `Multiplexer_Instructions.txt` beside the package (also written at every export): the steps for your mod manager, numbered in one sequence, a **Load order** section, the checks above, and how to undo everything.
   - records what it changed in `Multiplexer_Applied.json` (in the folder holding the exports), for **Switch back**.

**Switch back** (Compilation page, shown after an Apply to Game; command line: `fo4mx switch-back <install> --yes`) undoes the last Apply to Game in one step: `plugins.txt`, `loadorder.txt`, `modlist.txt` and `Fallout4Custom.ini` return to exactly what they held before, from the backups Apply made, and ghosted plugins are renamed back. It first shows what will change, and names any of those files changed since Apply (by your mod manager or by hand), because switching back replaces those changes too. Like Apply, it is all or nothing and backs up what it replaces, so it can be undone as well. It also backs up your 5 newest saves first (made with the build you are switching away from), to `Multiplexer Save Backups\Before Switch Back <date time>`, the same way Apply to Game does. Close your mod manager first. The output mod and its files are left where they are (switched off with the rest), and a copy of the package in a downloads folder stays. Scan again before the next build.
   - **Optional (manual installs, and plugins Vortex did not deploy):** ghosts the compiled plugins (renames `Example.esp` to `Example.esp.ghost`) when you tick the box. Only a plugin this build compiled successfully, directly in the game's `Data` folder, unchanged since the scan, not needed as a master by any plugin that stays, and without an existing `.ghost` file is ghosted; the dialog lists every other plugin with the reason. `.ghost` names are never written into `plugins.txt` or `loadorder.txt`. Undo by renaming the file back. Ghosting is not offered under Mod Organizer 2 (it keeps disabled plugins off) and is never done to plugins Vortex deployed (Vortex would restore them).
   - **Ghosted plugins** (`Example.esp.ghost`, the name some tools give a plugin to hide it from the game) are recognised: the app reads them as `Example.esp`, not loaded by the game. A plugin the last build compiled stays a source of the next build when it is ghosted, as when it is disabled.
   **Where the outputs go in the load order:** after every other plugin, in their own order, with `Multiplexer_Patch.esp` (and any `Multiplexer_Patch_2.esp`, …) last. The build decides which version of each record wins assuming the outputs load last, so a plugin that loads after them wins again and can undo a merge. Leave every other plugin where Vortex, MO2 or LOOT sorted it: Apply to Game moves only the outputs, to the end of `plugins.txt` (and `loadorder.txt`, where there is one; an output an earlier build put elsewhere is listed once, at the end), and keeps everything else in its order. It edits those files line by line rather than writing them anew: besides switching the compiled plugins off (and plugins an earlier build compiled that this one keeps back on) and moving the outputs, every line stays as it was, in its place: inactive plugins, entries whose plugin is not installed, the base game's, comments, and a ghosted plugin as Vortex lists it (`Example.esp.ghost`, read as `Example.esp`, inactive, in that place). If your load order changed after the scan (a plugin switched on or off, a re-sort), Apply to Game stops and lists what changed instead of writing the scanned one back: scan again (the build reopens) and apply then. Its own changes from an earlier Apply do not count.

   **Keep a compiled plugin switched off.** Apply switches compiled plugins off, so a plugin you switch off yourself afterwards looks the same, and a later build that no longer compiles it switches it back on. To keep one off, select it on the Plugins page and press **Keep switched off** (shown for plugins an earlier build compiled, and for switched-off plugins a build of all plugins reads; command line `--keep-off <plugin>`). It is then no longer read as a source and Apply leaves it off; it takes effect at the next Update Build (Apply to Game waits for it). **Allow switching back on** undoes it. A later sort (Vortex's *Sort Now*, MO2's *Sort*, LOOT) can move them again. The next check then warns ("N enabled plugin(s) load after Dummy_Plugin_01.esp", or "The outputs are not in their own order") in the Apply to Game summary and in `Multiplexer_Instructions.txt`; press Apply to Game again to put them back. Empty archive loaders are ignored by this check: they have no records.
3. **Keep the compiled mods installed.** Disable only their *plugins*, never the mods themselves: their textures, meshes, archives, voice files and FaceGen are still used.
4. Open the outputs in FO4Edit and spot-check a few records.

### Archive priority

With archive loaders (MO2) nothing changes: every archive keeps its position. Without them, archives listed in the INI load before every plugin's own archives. Once compiled plugins' archives move into that list, an archive of a plugin that stays could start winning a file it used to lose. The app does not let that happen: each file a compiled plugin's archive wins today is written loose into the output folder (a loose file wins over every archive), so the same version still wins (`Multiplexer_ArchiveWinners.tsv`). A plugin that would need more than 2,000 such copies, such as a LOD pack, stays in the load order instead (**Kept Out Automatically**, "Archive priority: N files…"), and the compilation runs again without it. With Mod Organizer 2 and the output inside the mods folder, archive loaders keep every archive in place, so nothing is kept out for this reason. With loose copies turned off, any remaining change is listed under **Archive Priority** (up to 50, with the full list in `Multiplexer_ArchivePriority.txt`).

The comparison is always with your load order **as it was before this app changed the INI**: archives an earlier **Apply to Game** added count as their plugin's own. The app knows them from `Multiplexer_RegisteredArchives.txt` in the output folder, from the last build in its database, and from the oldest `Fallout4Custom.ini.multiplexer-backup-*` next to your INI (the INI before the first change). If you delete generated files between builds, keep those backups, or restore the oldest one first.

### What plugins that stay hold back

A plugin that stays in the load order keeps its masters there too, and their masters in turn. **Plugins → Holding Back** lists the plugins that stay and keep others there, most first; **Would Also Compile** is how many would compile if that plugin did (for example once its record types are supported, or if you allowed it). A plugin's details show the list. They also say when another plugin that stays keeps it as a master ("Kept by"), so compiling it would need that one first. Plugins kept by several plugins that stay are counted as **Shared** in the Dependency Report's "What plugins that stay hold back", and in no plugin's own count.

The **Master Redirection** column says whether that switch would free them, before you turn it on. It reads "Would free them" when the plugin can be redirected. "Possible, but needs Mod Organizer 2" means the only obstacle is where the output goes. "Not possible" comes with the reason, for example data the app cannot place, precombines, or another plugin listing it as a master.

### Unused masters

A plugin that stays in the load order keeps its masters there too. Patches often list a master without using any of its records. The **Dependency Report** (and the Dependency Graph's *Missing Requirements & Breakages* tab) lists each one as **Unused Master**: "C.esp lists A.esp as a master but uses none of its records".

The Dependency Graph draws a whole load order of up to 200 plugins. Above that, a drawing of every plugin cannot be read, so it shows the plugin you type (press Enter) or click, with its masters and the plugins that need it.

A master counts as unused only when none of the plugin's records overrides one of its records, sits in one of its groups, or names it in a FormID the definitions locate. A byte equal to the master's index anywhere in data the definitions do not describe counts as using it, and a plugin that cannot be read uses all its masters.

With **Placeholders for unused masters** on (Compilation page → Compile more plugins, or `--master-placeholders`), such a master compiles anyway, and an empty light plugin with its name keeps the plugins that list it loading. It is written like an archive loader, so it needs the same setup: Mod Organizer 2 with the output folder inside the mods folder, the output mod at the bottom of the left pane, and the master kept enabled. Anywhere else the master stays in the load order, and its reasons on the Plugins page say why. You can also remove the master from the plugin in xEdit (Clean Masters).

### Master Redirection (advanced)

A plugin that stays in the load order keeps its masters there too, even when they could compile. Frameworks kept by one quest mod or patch are the usual case. With **Master Redirection** on (Compilation page → Compile more plugins, or `--redirect-masters`), such a plugin stays as a **copy in the output**, under the same name. The copy lists the output plugins instead of its compiled masters, and every FormID that names a compiled record is translated. Its masters then compile.

- **What the game shows does not change.** The copy loads after the outputs:
  - Its own records keep their FormIDs.
  - Overrides that the outputs or a later plugin also change are left to them, as today.
  - A cell holding its references is written as the game shows it today.
- **Only plugins the app can copy exactly:**
  - ESP files whose records all decode completely. Previs files of cells the copy holds are translated into its numbering and written loose, as for the outputs.
  - No other plugin lists them as a master.
  - Mod Organizer 2 with the output folder inside the mods folder (the copy must win over the original).

  The Plugins page says **Stays, redirected** for a copy. A master that stays because of a plugin that can't be redirected says why in its reasons. **Keep as it is (no redirection)** on the Plugins page leaves a plugin out of it.
- **Checks:** a copy that cannot be built faithfully is not written. Its masters stay and the build runs again. Each copy is read back before anything is written.
- **Undo:** the original file is never changed. Switching the output mod off restores it, and Apply's backups restore the load order. A rescan reads the original in its old place.

The Dependency Report's **Master Redirection** section lists each copy: masters replaced, FormIDs translated, records kept, cells written as today, and overrides left to others. [Master Redirection](MASTER_REDIRECTION_DESIGN.md) has the details.

### When some records cannot be compiled safely

If validation finds records that cannot be written safely, for example a FormID in data the app does not fully understand, the app does **not** block the whole export. It keeps those records' plugins in the load order (or leaves those records out of the patch) and compiles again. The **Validation** page lists every plugin it kept out under **Kept Out Automatically**, with the reason. The **Plugins** page shows them as *Retained*. Only errors that cannot be traced to a plugin or record still block export.

### Broken references

A reference the compiler cannot write faithfully (its master is not installed, or it names a record that its
compiled plugin does not contain, typically a patch made for another version of a mod) is never guessed. By
default the plugin that stores it is **kept out automatically** ("Broken reference: …", with the value the
plugin stores) and stays in your load order unchanged, so the game reads it exactly as before. To compile such
plugins anyway, turn on **Write broken references as null (lossy)** on the Compilation page: the references are
then written as null and listed under *Broken in Source*. How the game itself reads them is not verified, so
the compiled plugin can differ from the original; the better fix is a version of the plugin made for your
version of its masters.

### After restarting the app

The compiled build is held in memory, so after a restart there is nothing to export again; but **Apply to
Game** does not need it. Every export records what switching over needs in `Multiplexer_Build.json`: the
compiled plugins, the outputs with their size and content hash, the archive list, the settings and a snapshot
of the load order at export. After a **Scan**, the app reopens the latest finished export when:

- every output plugin (and the archive loader with its list, when used) is still in the export, byte for byte
  as written;
- every plugin it compiled is still found.

The Compilation page then says *Last build reopened: <export>*, and **Apply to Game**, **Ready to Test?** and
**More → Open Folder** work on it. They are available before a scan too: **Open Folder** opens the last export, and
**Ready to Test?** and **Apply to Game** offer to Scan first (they need your load order; nothing is compiled
again) and carry on when the scan finishes. **Export** still needs a compilation (the records are not in memory). When its files
or compiled plugins are gone, the page says why and you compile again.

The load order and the compilation settings are compared with the build too (the same comparison as Pre-Check;
changes that do not affect the build, such as an unrelated mod, are allowed). A re-sort (LOOT, Vortex sorting on
deploy) is checked record by record: plugins moving past plugins they share no record with change nothing the
build decided; two plugins that edit the same record swapping places do. When something that matters changed,
the build is still reopened, but the page says **Applying this compilation is not recommended: Pre-Check
recommends an Update Build**, with the first change (hover for the list). Ready to Test? marks it ✗ *Update Build
recommended*, and Apply to Game shows the changes at the top and asks you to **Apply Anyway**. A Pre-Check after
this replaces the verdict: when the change is undone, the warning goes. An Update Build is the safe choice; applying an
older build is for when you know the change does not matter (or to go back to it on purpose). Exports made by
earlier versions of the app have no `Multiplexer_Build.json` and are not reopened.

When the app is updated, its results are kept and checked against your mods (a new layout of the results
database clears them, except your conflict resolutions and the record of the last build), and each part of its
build cache is kept only if the code that produced it is unchanged (see
*Keeping the build up to date* below). The reopened build does not depend on them: it is checked against its own
`Multiplexer_Build.json`.

## Checking the record definitions

Every **Analyse** also checks the **Candidate** record types (described but not compiled yet) against your load order, and the Validation Report (Definitions category) says for each whether your files confirm it. Send that report to the developer: confirmed types are switched on in the next version. The full check below also covers the compiled types and the group layout.

The app needs the exact layout of every record type it compiles. This check confirms those layouts against **your** game files. Run it once after installing a new version of the app, and send the result to the developer if it shows warnings.

1. Start the app. On the **Setup** screen, check the folders and press **Save and Continue**.
2. In the left sidebar, click **Validation**.
3. At the top right, click **Check Record Definitions**.
   - The status bar at the bottom shows progress. A large load order takes a few minutes.
   - You do not need to Scan, Analyse or Compile first. The check scans by itself if needed.
4. When the status bar says **Check Definitions complete**, click the **Definitions** filter above the table.
5. Read the rows:
   - **Info:** one line per record type, for example "ARMA (Armor Addon): 2,310 records decoded, 9,120 FormIDs, 99.9% resolve". Close to 100% is good.
   - **Warning:** a layout that looks wrong (few FormIDs resolve, unexpected sizes) or a field the app does not describe yet. Records are still protected: a wrong layout can block an export, but it cannot produce a broken plugin.
   - **Candidates:** record types whose layout is described (from xEdit's definitions) but which are **not compiled yet**. They are checked too: "LAYR (Layer): candidate confirmed by your load order" means your files match the layout exactly. "candidate not confirmed: …" names what did not match, and the type stays out. Send the result to the developer: confirmed candidates are then switched to compile in the next version.
   - **Group Layout:** the check also rebuilds every plugin in your load order that has cells, worldspaces, quests or dialogue topics with the app's nested group writer and reads it back. Empty groups (the Creation Kit leaves some) are left out and only counted. A plugin that is itself faulty (the same FormID twice) is reported as such and not counted against the writer. Every record must come back with the same content in the same cell, block and sub-block, and the file must have the same groups. Plugins over 64 MB (Fallout4.esm, the DLCs) are checked by placement only: every cell must be in the block the writer would choose. One Info line sums it up; each plugin with a difference gets a Warning. Nothing is compiled from cells yet: this confirms the writer against the Creation Kit's own files first.
6. Click **Save…** to write the rows shown to a text file (default `DefinitionCheck.txt` in Documents), or **Copy** to put them on the clipboard.

![Definition check](images/14-definition-check.png)

The same **Copy** and **Save…** buttons work for any filter. For example, after a compile, click **Errors** and then **Save…** to send the errors that blocked an export.

Command line: `fo4mx check-definitions --mo2 "C:\Modding\MO2"` prints the same results (exit code 4 if there are warnings).

`fo4mx record-types` lists every Fallout 4 record type the app knows: name, category, where it lives in a plugin, its strategy (*Specialised*: compiled with fields merged; *Winner*: compiled, the winning version taken whole; *Candidate*: described and checked, not compiled yet; *Preserve*: stays in its plugin) and support level. The list comes from `resources/record_catalogue.csv`, built from xEdit's Fallout 4 record list.

## Cells, worldspaces and placed references

Mods change the world by **editing existing objects** (moving a vanilla rock, disabling a car, changing a cell's lighting, tweaking landscape), by **placing new objects in existing cells** (a new workbench in Sanctuary, clutter in a vanilla interior), or by **adding new places** (a player home interior, a new worldspace). The compiler includes all three (stages W2, W3 and W4):

- **What is compiled:** overrides of existing placed references (REFR, ACHR and the placed projectile types), landscape (LAND), cells (CELL) and worldspaces (WRLD); and **new placed references in existing cells**. New references get new FormIDs in the output, and every link to them from compiled records (linked references, enable parents and so on) is rewritten. A plugin that stays and refers to them keeps their plugin in the load order too (it is a master).
- **New references in precombines or previs:** a new reference listed in its cell's precombine (XCRI) or previs (XPRI) data keeps its plugin out: those meshes and files were generated for its FormID.
- **How it is written:** each edited reference is written inside its cell, and each exterior cell inside its worldspace, with the same nested groups the Creation Kit and xEdit use. They go into the last output plugin in use, kept together in clusters (an interior cell with everything in it, or a worldspace with all its cells); when a cluster's masters would not fit, the next output takes it.
- **Cells nobody compiled:** when a compiled plugin edits a reference in a cell whose current version comes from a plugin that stays in the load order, the output gets an exact copy of that cell as the game loads it now. The output loads last, so the copy changes nothing. The Compilation Report counts these as **Cells Copied**.
- **Precombined meshes and previs stay exactly as they are.** The game finds them by the plugin that *defines* the cell (`Precombined\<plugin>\<cell>_<mesh>_OC.nif`), and that plugin always stays.
- **New cells, worldspaces and landscape (W4)** get new FormIDs, with everything placed in them. Precombined meshes and previs files are found by the cell's defining plugin and FormID (`Precombined\<plugin>\<cell>_<mesh>_OC.nif`), which compiling changes, so a new cell with precombine or previs data (PCMB, VISI, XCRI, XPRI), or one whose previs file is such a cell, keeps its plugin out. Two new cells at the same grid position of one worldspace would collide in one plugin, so one of their plugins stays. An output holding new cells or worldspaces is never ESL-flagged: cells added by ESL-flagged plugins lose their changes across saves.
- **Precombined mesh and previs folders** (`Meshes\Precombined\<plugin>\`, `Vis\<plugin>\`) are read only for that plugin's own new cells that carry precombine or previs data, and such a cell keeps its plugin out by itself (above). So the folder alone never keeps a plugin out: when the plugin compiles, no cell uses those files, before or after. *Move precombined new cells* (experimental) copies an interior cell's files to the output's folder and translates them.
- **What keeps a plugin out:** plugin-named folders the game uses that cannot move (LooksMenu overlays, and LOD billboards that are not named after one of the plugin's own records: see *Filename references*); a new cell with precombine or previs data. The plugin's reason says which.
- **Saves:** new references, cells and worldspaces get new FormIDs, so a game saved with the original plugins loses them. Start a new game.

CELL, WRLD, REFR, ACHR, LAND and the placed hazards, projectiles, missiles and arrows were confirmed by a real load order (1,366 plugins rebuilt by the Group Layout check) and are compiled. PBAR, PBEA, PCON and PFLA did not occur in it (not even in the base game or DLC) and stay Candidates: a plugin that contains one stays in the load order, and the Definition Check says "candidate not present in your load order" for each that no plugin has. Why they are not promoted on xEdit's layout alone: [PLACED_RECORDS_PBAR_PBEA_PCON_PFLA.md](PLACED_RECORDS_PBAR_PBEA_PCON_PFLA.md). A Group Layout difference in a later definition check is reported, and keeps any world type that is still a Candidate out.

## Rebuilding after switching over

You do not need to switch back to the original load order to rebuild. Scans recognise the app's own files: Dummy plugins and patches are never read as sources, an archive loader is looked through to the original plugin underneath it, and plugins an earlier build compiled count as active sources in their original position even though they are disabled now. **Changes** and **Update Build** therefore work straight from the switched-over load order.

What an earlier build compiled is not only kept in the results database (which **Reset to Fresh State** deletes, as does a new version of the app that changes the layout of the database). Every output of an earlier build in the load order, enabled or not and under whatever name prefix it was built, is matched with a record of the plugins it compiled:

1. `Multiplexer_CompiledPlugins.txt`, installed with the outputs (it is in the package's `Data` folder);
2. the export folders in the Output folder (also exports written before that file existed: their `Multiplexer_DisablePlugins.txt` and the plugins in their `Data` folder);
3. the results database.

The plugins it compiled that are switched off are read as sources, and the Validation Report lists them under **Earlier Build**. When an earlier output is in the load order but nothing records what it compiled, while installed plugins are switched off, compiling stops with an **Earlier Build** error instead of leaving those plugins out: switch them back on (they are in that build's `Multiplexer_DisablePlugins.txt`), or remove the old output from the game if it is no longer used, then scan again.

A plugin an earlier build compiled that this build keeps in the load order must be switched on again: **Apply to Game** does it, `Multiplexer_DisablePlugins.txt` lists it under "Enable these", and the switch-over check warns while it is still off.

**FormIDs stay the same from build to build.** Saves refer to compiled records by the outputs' FormIDs, so a rebuild keeps every record where the build in use put it:
- records keep their output and object ID (from the previous build's `Multiplexer_FormMap.tsv`);
- when a mod leaves the build, its FormIDs stay reserved: a save can still hold them, so no other record gets them, and the mod gets its own back if it returns in a later build (`#kept` lines in that file);
- cells, worldspaces and their placed references stay in the output the previous build put them in while its master list has room, also when the output count grows (new ones go into the last output in use, as before);
- a new record that a record of the previous build now refers to goes into the same output or an earlier one, so the older record does not have to move to a later output (a light output takes it only while it stays within the light range);
- each output stays light (ESL) or full as it was in the previous build, whatever **Light outputs** says (that setting, and its room to grow, apply to new outputs), because switching changes the FormID of every record in it. It switches only when it must (more new records than a light plugin holds, or new cells or worldspaces).

When a record of the build in use would still get another FormID (it had to move, the output count went down, an output had to switch), compiling stops with a **FormID Stability** error while that build is in use. The warnings above it say which records and why. The Compilation page then opens a guide: how many records saves made with your current build would lose, split into moved to another output, renumbered and no longer in the build (with how many of those come from plugins you allowed back), the plugins most of them come from, what your newest save loses by plugin, and *Show Details* for the full comparison. It offers:
- **Review Allowed Back (N)…** (when plugins you allowed back cost records): keep your saves by no longer allowing the plugins that cost the most, then compile again;
- **Full Rebuild…**: every FormID assigned anew without comparing with the build in use (your saves can be backed up first): the better choice for a new game, or when many records are affected;
- **Accept for This Build** (or `--accept-formid-changes`): keep the build in use as the base and accept that saves made with it lose those records. Do that only if you will start a new game or do not mind.

**What changes since the previous build.** Each compile is compared with the previous build (its `Multiplexer_FormMap.tsv` and `Multiplexer_CompiledPlugins.txt`). The **Compilation Report** has a *Changes since the previous build* section with:
- how many records keep their FormID;
- which records are new;
- which move to another output plugin or are renumbered (new FormIDs);
- which are no longer in the build;
- which plugins compile for the first time, or are back in the load order;
- a summary: the records moved or renumbered, by output pair (for example `357571  Dummy_Plugin_18.esp -> Dummy_Plugin_20.esp`), and the records saves lose, by the plugin they come from (a plugin back in the load order is marked so), largest first.

Validation shows the same counts as one *Build Comparison* line. Saves made with the previous build lose the records that move, are renumbered or are gone. To compare two exports later from the command line, use `fo4mx compare-builds <earlier export> <later export>`.

**Compiled plugins never return unasked.** Saves made with a build hold a compiled plugin's records under the outputs' FormIDs. If the next build cannot compile that plugin (most often because a new or updated plugin that stays in the load order needs it as a master, or the mod was updated with record types not supported yet), it would return to the load order, and those saves would lose what they used of it. So compiling stops with a **Returning Plugins** error that names each such plugin and why. The Compilation page then asks which may return: tick them (or **Tick all**) and compile again (they are kept in the settings; save them with Save Settings). On the command line: `--allow-return <plugin>` (repeatable). Or remove or switch off what keeps it out and compile again. Each plugin in that question shows how many of its records saves made with your current build would lose. The plugins you allowed back stay allowed: the Compilation page's **Allowed Back (N)…** button lists them with the same counts, and unticking one (then **Save**) stops allowing it, so the next build stops on it again. The Dashboard reminds you how many are allowed back, with a **Review** button. A plugin you uninstall leaves the list at the next scan or build (the log names it). A plugin you exclude yourself (Plugins page) is your choice and is not stopped; neither is a patch-only build.

## Starting fresh

**Settings → Reset to Fresh State…** removes everything the app has stored: settings and folders, exclusions, conflict resolutions, the results database, the build cache and the logs. The Setup screen then opens as on a first start. Your mods, your load order and the generated plugins in the output folder are not touched. You do not need it after installing a new version of the app: what is still valid is kept and the rest is redone (see below). Use it to start over from the Setup screen; the next build then scans, analyses and compiles from scratch, which takes much longer on a large load order.

When you start a **new build** of the app for the first time, it keeps the previous build's results and checks them against your mods (only a new layout of the results database clears them; your settings, conflict resolutions and the record of your last build are always kept). The scan's tables (about a million rows on a large load order, minutes to write) come in four parts: records, archives, assets and name references. Each part is written again only when what it would hold changed: the scan hashes the rows it would write (a few seconds) and keeps a part when its hash, and the code that writes it, are the same. The log says which parts were written and why, for example `Wrote the scan results in 41.2s: assets (changed since the last scan); kept records, archives, name references`. The analysis results work the same way, in two parts: conflicts, and dependencies (one row per record reference, millions on a large load order). When neither changed, the log says `Analysis results unchanged since the last analysis: kept`. The **build cache** (the `.cache.sqlite` file next to the results database, which makes rescans and recompiles fast) is checked part by part instead of thrown away:

- **Kept**: each part the update did not touch. The plugin index (what is in each plugin), record references, conflict analyses and merges each have their own version, from the code that produces them (reading plugins and records, the record definitions, and that part's own code). An update that changes only the screens, the command line, the documents, the log, the version number, zip packages, writing plugins or how the cache is stored keeps all four; one that changes how records are merged recomputes the merges and keeps the rest. An update to the **record definitions** (a record type's layout or the names of its values, which updates often bring) recomputes only the records of the types it changed: each cached entry is keyed by its record type's own definition.
- **Recomputed**: any part whose code changed, any entry whose plugins, records, masters, load order, options or record definitions changed, and any entry that turns out damaged.
- **Asset contents**: what each mesh and material names inside it (the materials and textures the asset trace follows), kept by the file it was read from (the loose file, or the archive, by path, size and date). Reading meshes out of archives is most of the asset trace's time on a large load order; the log says `Asset trace: contents of N meshes and materials reused from the build cache, M read`. Its own version comes from the mesh and material readers only.
- **Never cached**: which output each record goes to, its new FormID, reference rewriting, validation and export run in full every time. Your FormID maps and exports are never part of the cache.

The asset trace's table in the results database (about 1.4 million rows on a large load order) is kept when its rows are unchanged, as the scan's tables are: the log says `Asset trace unchanged since the last compilation: its N rows kept`. When an update empties the references, conflicts and merges together (usually all of them, after an app update), the cache starts a new file holding only what it keeps, rather than deleting gigabytes of rows in place (48 seconds in one user's log; the log now says `Build cache: started a fresh file`). A Full Rebuild does the same.

The first build after a part was emptied computes that part in full and stores it, so it is the slowest; the builds after it reuse it. Every step of a scan, analysis, compile and export that takes a second or more writes a `Took N s: <step>` line to the log, so a slow build shows where its time went. Each line ends with the app's memory then (on Windows its commit, which the page file backs; elsewhere its resident memory), the most it has held so far, and how much that step raised it, so a build that runs short of memory shows which step needed it. The log says, when the cache opens, which parts were kept and which emptied (and why), and for each step how much was reused and roughly how much time that saved. To compare times yourself, `tools/cache-bench.sh` runs the same build with a given `fo4mx` and prints what was reused.

## Storage

**Settings → Storage** lists what the app keeps on disk, with the size of each: the results database, the build cache (and how much of it is unused space left by entries that were replaced or emptied), the exports, the save backups, the logs and the reports of a stopped build, and the total. **Manage Builds…** deletes older exports (as on the Compilation page), **Compact Build Cache** rewrites the cache without its unused space (everything it holds is kept; it needs about the cache's size free while it runs), and **Open Save Backups** opens the folder of the copies made before Apply to Game and Full Rebuild.

**Disk space.** Before a build or an export the app checks the free space on each drive it writes to: the results database and the build cache (a quarter of what the scan reads, at least 1 GB), and a new export (the size of the last one plus 256 MB, or 1 GB). When a drive is short it says how much is needed and free and asks before starting; the command line prints the same as a warning.

**Sleep.** While a task runs, the app (and the command line) keeps Windows from sleeping, so a long build left overnight is not cut short. The screen can still turn off.

## Keeping the build up to date

**How long it takes.** The build questions say how long the last Update Build or Full Rebuild took. While a task runs, the status bar shows the step, the time left (from this run's pace and the last run's steps) and, after a few minutes, the time in all. When a task of a minute or more finishes, or stops on a question, the taskbar button flashes; when the app is minimised or behind another window, a notification says what happened (click it to bring the app back). Settings → Scan → *Tell me when a long task finishes* turns that off.

**Build history.** Every compilation is recorded in `Multiplexer Build History.jsonl` beside the results database (the newest 500): when, what kind of build, exported or stopped (and on how many blocking errors), plugins read and compiled, outputs, records, and against the build before it the records kept, new, moved, renumbered and removed. **Compilation → Build History…** lists them newest first (moved, renumbered and removed are what saves lose, highlighted), with *Copy as Text*; the support bundle includes it as `build history.txt`. Select a build to see its plugins: those added, updated and removed since the build exported before it, those compiled for the first time, and those back in the load order (up to 40 names each, with the count of the rest). Command line: `fo4mx history [--db FILE] [--all]` (the names are listed under each build).

Pre-Check compares your mod space with the last exported build (file sizes and dates; a few seconds). It runs when you press **Pre-Check** (status bar, Dashboard or Changes page), never by itself unless you turn that on: when the app starts with earlier results, the status bar says *Pre-Check is recommended*, and the Last build card shows what the previous check found until you check again. While it is open it watches `plugins.txt`, Mod Organizer 2's mod list and load order, and the mods and Data folders. A few seconds after one of them changes, the status bar says *Pre-Check is recommended* with a **Pre-Check** button: nothing runs until you press it, so installing or sorting several mods in a row does not keep starting checks. What the app writes itself (Apply to Game, Switch Back, Export) does not count as a change. To have it check by itself at start-up and after each change (quietly: one line in the status bar), turn on Settings → Scan → *Pre-Check automatically when your mods change*. A mod updated inside its own folder is only noticed at the next start or **Pre-Check**. The Dashboard's status line shows:

- **Your game is up to date** (Up To Date): nothing that matters changed.
- **Some files changed** (Changes Detected): only assets changed that the build holds no copy of (new textures, an updated loose-file mod), or plugins were only re-sorted in ways that change nothing the build decided. The compiled plugins are still correct.
- **Your mods changed: Update Build needed** (Requires Rebuild): plugins were added, removed or updated, two plugins that edit the same record swapped places (the reasons name them), compilation settings changed, a generated plugin was deleted or edited, or a mod updated files the build copied from it.

**Files the build copied.** Voices, FaceGen, LOD billboards, previs files and archive files another mod would win are copied into the build, and the game uses those copies. When their mod updates them without changing its plugin, the old copies would keep winning, so Pre-Check asks for an Update Build and names the mod or archive. Loose files are compared by size, so a changed file of exactly the same size is not noticed. Builds exported before 0.6.0 do not say which archive a voice, face, billboard or previs copy came from, so those are checked from the next export on.

A **re-sort** (LOOT, Vortex's or MO2's sorting) moves plugins, but a move only matters when it changes which version of a record wins: two plugins that edit the same record swapping places. With the load order scanned and nothing else changed, Pre-Check, a scan and reopening the last build all check the moves record by record: moves between plugins that share no record leave the build as it is (each move is listed with "no effect on the build"), and a swap that changes a winner asks for a rebuild and names the pair. The rebuild reuses everything else from the build cache, and records keep their FormIDs.

**Changes** lists every added, removed and updated mod, plugin and archive, load order moves, and whether each one requires a rebuild. It also shows which record types the changed plugins contain and which compiled types are unaffected. **Pre-Check** re-runs the comparison at any time.

Once there is a build, two buttons build again (Dashboard; **Update Build** is on Mod Space Changes too):

- **Update Build** (the everyday one, for mods added or updated day after day): Scan → Analyse → Compile → Export in one step, reusing everything that did not change and keeping the build's FormIDs, so saves keep working. Details below.
- **Update and Apply** (Dashboard, when an Update Build is needed): an Update Build, then Apply to Game's review as soon as it finishes, in one click. It stops for the usual questions (which plugins to read, Returning Plugins, the memory check) and when the build stops; nothing is applied without the review.
- **Full Rebuild** (for a new playthrough, or when something looks wrong): the same from scratch. The build cache is emptied, every result is worked out and written again, and the previous build's FormID map is not used, so FormIDs are assigned anew: saves made with the current build may not load, or may lose items and quests. It asks for confirmation first, and takes as long as a first build. The confirmation names your newest save and says whether it was made with the current build (it lists the build's outputs); **Back Up Saves and Rebuild** first copies your newest saves to `My Games\Fallout4\Multiplexer Save Backups\Before Full Rebuild <date time>`, as Apply to Game does. The plugins the last build compiled are still read as sources (with *All plugins*), so a Full Rebuild does not need the original load order back.

Both ask **which plugins to read** first, with the counts for each choice (read from your load order and the plugin headers in under a second, before anything starts): how many plugins are enabled, how many your last build compiled, and how many are listed but switched off, naming those that were not in your last build. *Show Details* lists them all (Settings → Analysis and compilation → *Plugins an Update Build or Full Rebuild reads* can fix the answer; *Remember my choice* in the question does the same):

- **All plugins in the load order**: every plugin listed in `plugins.txt` (Vortex) or the profile's load order, enabled or not, and the plugins the last build compiled. Not the outputs of a build, ghosted plugins or those kept switched off. This is the choice when you add mods and enable them later: a plugin listed but switched off is built in, and **Apply to Game** switches it on if the build keeps it in the load order.
- **Enabled plugins only**: only what your mod manager has enabled now. The plugins the last build compiled were switched off by Apply to Game, so this leaves them out and what they hold disappears from the game. When a build is in use the app says so and offers **Use All Plugins**, **Full Rebuild Instead** (for an Update Build) or **Enabled Only Anyway**; the log names the plugins left out.

The choice counts as a build setting: changing it makes Pre-Check ask for a new build. From the command line: `--all-plugins`, `--enabled-only` (default without either: the enabled plugins and those the last build compiled) and `--full-rebuild`.

**Update Build** reuses everything that did not change:

- unchanged plugins are not re-parsed;
- unchanged override chains are not re-analysed or re-merged;
- output plugins whose content is identical are not rewritten;
- outputs the new build no longer needs are removed;
- records keep their FormIDs (`Multiplexer_FormMap.tsv`); a record that must move is reported as a *FormID Stability* warning;
- before any new build, Pre-Check warns (on Mod Space Changes, and as a note on the Dashboard) when a mod compiled into the build you are playing with was removed or updated since, with how many records the build gave it: saves made with that build lose them once it is rebuilt without the mod. It reads your newest save: made with that build, the warning names it; made without it, the warning says that save is not affected;
- before an Update Build, a Full Rebuild or a Compile on Windows, the app compares the memory the last build needed with what is free now, and when it may run short says so, with what to do about the page file, and asks whether to go ahead;
- new records of the build in use that the rebuild no longer writes get a *Save Impact* warning per plugin, saying why: the mod was removed, its plugin stays in the load order now (its records are back under their own FormIDs), or its update dropped the record. Saves made with the build in use lose those records; keep that build for them, or start a new game.

Compile into the same output folder each time.

## Assets

Compilation never copies, extracts or repacks assets. Compiled records keep their original mesh, texture and material paths, and the game loads those files from the mods that provide them. The only thing to do is merge `Multiplexer_Archives.ini`, so archives that belonged to compiled plugins keep loading from where they are.

On the Compilation page's **Output Details** tab, select a record under **Generated Records** to see its generated plugin, source plugin, winning override, and every mesh, material and texture it uses with the mod, archive and path each one is served from. **Assets Used** lists all of them. Missing assets are reported in the Validation Centre.

## Reading the Validation page

Every compile checks the outputs before anything is written. The **Validation** page lists what it found:
- **Error** blocks the export. When the app can keep the plugin behind an error in the load order, it does so and compiles again; it then reports a **Kept Out Automatically** warning instead.
- **Warning** is worth reading before you play.
- **Info** only explains something.

Above the list, the findings are grouped by what to do: **Fix before playing** (errors), **Check in game** (warnings, with what to look for for the most common checks, such as visiting a cell or loading your newest save) and **Nothing to do** (information). The panel under the list says the same for the row selected.

The chips filter by severity; the search box matches the check, plugin, FormID and message. Select a row to read all of it, with its likely cause, in the panel underneath. **Copy** and **Save…** take the rows shown.

The checks you are most likely to see:

| Check | Severity | What it means | What to do |
|---|---|---|---|
| **Kept Out Automatically** | Warning | A plugin stays in the load order because one of its records could not be written safely. The message names the record and why. | Usually nothing: the game shows that plugin as before. |
| **Save Impact** | Warning | New records of the build you play with are not in this build (a mod removed, a plugin now kept in the load order, a record a mod's update dropped), so saves made with it lose them. | Keep the build in use for those saves, or start a new game; put the mod back if it was removed by mistake. |
| **FormID Stability** | Error or Warning | Records of the build you play with would get other FormIDs, so saves made with it would lose them. | Compile anyway only for a new game (the Compilation page asks), or undo the change that moves them. |
| **Returning Plugins** | Error | A plugin the last build compiled would come back into the load order unasked. | Allow it back, exclude it, or remove what keeps it out. |
| **Build Comparison** | Info | One line comparing this build with the previous one. The **Compilation Report** has the full section *Changes since the previous build*. | Read it before you rebuild during a playthrough. |
| **Load Order** | Error or Warning | More than 254 full plugins after switching over (253 beside medium plugins) (Error), or more than 240 (Warning). Also plugins marked medium that load as full ones (Warning). | Compile more plugins, or use light outputs. |
| **Light Outputs** | Info | Why an output that would fit stays a full plugin (room to grow). | Nothing, or more outputs. |
| **Missing Assets** | Info | A compiled record names a file no installed mod provides. It was missing for the original plugin too. | Install what the mod needs, if anything looks wrong in game. |
| **Archive Loaders**, **Assets** | Info | How compiled plugins' archives keep loading. | Nothing. |
| **Precombined Reference** | Info | A new reference in a cell's precombine data compiles; its mesh is unchanged. | Nothing. |
| **Previs Numbering** | Error or Info | A cell's previs file was translated into the output's numbering (Info), or could not be, so its plugins stay (Error). | Nothing: the app keeps those plugins out. |
| **Previs Check** | Info | Read-only evidence for a cell kept out for its precombine or previs data: what its previs file and meshes hold. | Nothing; useful when reporting a problem. |
| **Precombined Cell Moved** | Info | A new interior cell compiled with its precombined meshes and previs file copied under the output's name (Move precombined new cells is on). | Walk through the cell in game: Compilation → More → *Cells to Walk Through*. |
| **Precombined Cell Check** | Info | For a new cell kept out for that data: whether *Move precombined new cells* could move its files to the output, or why not, with a summary count. Select a row and use *Show the cell's precombined meshes and previs file in Assets* to look at the files. | Nothing yet; send the summary row with a problem report. |
| **Precombine Dates** | Warning | Cells changed by ESM-flagged plugins that set no precombine date are written in a plain ESP output. The game then stops using their precombined meshes: nothing is missing, but the cells can run slower. | Visit the cells of the plugins named, or exclude those plugins. |
| **Leveled Sub-lists** | Info | The game can read 255 entries of a leveled list; with every mod's additions this one has more. It is written with sub-lists (`<list>_MXSub_…`), so nothing is left out and each item stays about as likely. | Nothing. Something that *removes* an item from the list while the game runs (a RobCo Patcher `removeFromLLs` line) does not find it if it is in a sub-list. |
| **Leveled List Limit** | Warning | The same, for a list that cannot be split: a spell list, one with more than 200 different levels, or a build of nothing but the conflict resolution patch. A longer list loads empty or nearly so, so the changes of the mods named were left out and the rest works. | Decide which mods matter in that list: exclude one, or choose a winner for the record. |
| **Definitions**, **Group Layout** | Warning | A record type that did not decode as expected. | Run **Check Record Definitions** (Validation page) and send the report. |
| **Missing References (summary)** | Warning | References from one plugin to a record that is not there. See *Likely causes* below. | Install matching versions of the mods. |

## Likely causes

Every finding on the **Validation** page and under **Dependencies → Missing Requirements & Breakages** has a **Likely Cause** column. Select a row to read the full message and cause in the panel underneath. For missing references the cause is worked out from the data:

| What the app sees | Likely cause it reports |
|---|---|
| Many missing references from one plugin to the same mod, or from a patch | The patch was made for a different version of that mod; install versions that match |
| A plugin referring to its own record that is not there | The record was removed or renumbered in an update (or by ESL compaction) |
| An object ID above FFF in an ESL-flagged plugin | The reference predates that plugin being compacted and ESL-flagged |
| A record missing from Fallout4.esm or a DLC | Made for a different game version (the Next-Gen update moved records) |
| A FormID with an FE/FF prefix | A load-order FormID saved into the file by a script or tool |
| A FormID from a plugin that is not a master | Added in xEdit without adding the master, or a master removed afterwards |

**Missing References (summary)** rows group all references from one plugin to another (for example *ImprovedAREnclaveNWBBEPatch.esp -> BlackBirdElitePA.esp: 173 references*). Other categories (missing assets, archive priority, kept out automatically, missing masters and so on) carry a general explanation. Likely causes are included in **Copy**, **Save…** and the HTML and JSON reports.

## Medium plugins

The optional mod [Medium Masters](https://www.nexusmods.com/fallout4/mods/113060) (`MediumMasters.dll`, for Fallout 4 1.10.163 with F4SE) adds a third size between full and light: up to 256 **medium** plugins share one full slot, each with up to 65,535 new records. The app uses these rules only when it finds the DLL in your mods:
- at most **253** full plugins (not 254) fit beside medium ones; *Plugin slots*, Validation and Apply to Game count it that way, and the Plugins page shows the type *Medium ESP* or *Medium ESM*;
- a medium plugin's FormIDs start with `FD`, and the full plugins after it have lower numbers. The crash and Papyrus log readings take the numbers from `MediumMasters.log`;
- a plugin with the medium flag that the game loads as a full one is named with the reason: the DLL is missing, the game is another version, the plugin's IDs go past `FFFF`, or there are more than 256.

What to do:
- **Convert only plugins that stay in your load order.** A plugin that compiles takes no slot of its own, so there is nothing to gain.
- **Convert first, then *Update Build*.** The mod's xEdit script renumbers records, and a build made before still names the old ones. Load every plugin that depends on the one you convert, except this app's outputs.
- **Do not convert this app's outputs.** The next build writes them again.
- **Keep `<save>.fos.mm` and `<save>.f4se` with their save.** They say which medium plugins it was made with. Apply to Game's save backup includes both.
- **Saves depend on the DLL.** Without it, medium plugins load as full ones and a save made with them loses their records.

## NPCs

NPC records compile: overrides of existing NPCs, and **new NPCs** with new FormIDs (start a new game). The game finds an NPC's face (FaceGen) as `facegeom\<plugin>\<FormID>.nif`, so the export copies the FaceGen meshes and face textures of every compiled new NPC into the output folder under the output's name and the NPC's new FormID (`Multiplexer_FaceGen.tsv` lists them). The face mesh still names its textures by their original path, so keep the original mod installed (its plugin disabled). New NPCs without FaceGen (creatures, robots, NPCs that take their face from a template) look the same compiled.

## Quests

Quests (QUST) and the story manager nodes that start them (SMQN, SMBN) are compiled (confirmed by a real load order: 11,474 quests, 99.9% of their FormIDs resolve):
- **Quests without dialogue compile** (setup, tracking and script quests, MCM quests). Stages, objectives and aliases are kept exactly in order, and every FormID in them, including the quest's scripts, fragments and alias scripts, is rewritten.
- **Start-game-enabled quests** are listed in `seq\<output>.seq` for each output, so the game starts them as before.
- **Dialogue compiles** (DIAL, INFO, SCEN, DLBR, confirmed by a real load order) in its quest and topic groups, with the quest in the same output. Voice files move with their lines: the game finds them by the plugin's name and the line's FormID (`Sound\Voice\<plugin>\<voice type>\<FormID>_1.fuz`), so the export copies the voice files of every compiled new line into the output folder under the output's name and the line's new FormID (`Multiplexer_Voices.tsv` lists them). A line can also name its voice file itself (`IOVR`); that file is copied the same way, and a **Voice File Names** row says how many lines of a plugin do.
- **Saves:** quests get new FormIDs; start a new game.

## Locations and game settings

Locations (LCTN) and game settings (GMST) compile (both confirmed by a real load order); a setting changed by two plugins keeps the last one's value, as in game.

## Navmeshes

Navmeshes (NAVM) compile with their cells (confirmed by a real load order: 28,516 of 28,517 decode). The navmesh info map (NAVI) is not taken from the last plugin: the game combines every plugin's map as it loads, so the outputs carry one map combining the entries of every compiled plugin, a later plugin's entry for the same navmesh replacing an earlier one. Retained plugins keep their own map. A plugin whose navmesh data does not decode stays in the load order; its Dependency Report entry names the record. Start a new game after compiling navmeshes.

## AI packages

AI packages (PACK) compile (confirmed by a real load order: 13,096 packages, 99.9% of their FormIDs resolve), including their data inputs, procedure tree and script fragments. New packages get new FormIDs: start a new game.

## Filename references

Some files find a plugin by its **file name** rather than by its records: a script calling `Game.GetFormFromFile(0x812, "MyMod.esp")`, an MCM menu that requires `MyMod.esp`, a RobCo Patcher line `MyMod.esp|812`, FaceGen meshes in a folder called `MyMod.esp`. If that plugin were compiled away, those files would point at a plugin that is no longer loaded.

Every place an active plugin's name appears is found and **classified by what it is and how it is used**. The most restrictive class decides; **the number of references never does** (forty comment lines are still safe, one DLL is not).

| Class | Meaning | Examples | Plugin |
|---|---|---|---|
| **Safe** | Unaffected by compiling | the folders the F4SE plugin Cell Offset Generator makes for each loaded plugin (`Data\CellOffsetCache\<plugin>\`), precombined mesh and previs folders (the cells themselves decide), FaceGen and voice folders (moved with their records), comment lines in INI/TOML/TXT, Papyrus sources (`.psc`), a name in a script's string table that its code never uses, RobCo Patcher INI files whose name only contains a plugin name (not exactly `<plugin>.ini`) | eligible |
| **Rewritable** | Can be changed exactly and checked | `GetFormFromFile` with a fixed FormID, `IsPluginInstalled`, `Plugin.esp\|FormID` and `0xFormID:Plugin.esp` pairs, MCM `pluginRequirements`, Transfer Settlements blueprint entries (a plugin name with its FormID; the settlement's workbench when its base object stays), per-plugin FormID INIs (`BCR\<plugin>.ini`, written again as `BCR\<output>.ini`), RobCo Patcher configs named exactly `<plugin>.ini` (RobCo applies them only while that plugin is loaded, so the copy is written as `Multiplexer - <plugin>\<output>.ini` beside the original, which RobCo then skips; when that path would pass Windows' 259 characters, the folder is `Multiplexer - <8 hex digits>` instead, and a copy whose path still does not fit keeps its plugin in the load order) | eligible only with the Advanced Users Auto-Merger on |
| **Compatibility Required** | A game convention that would need the plugin's files moved (not implemented) | LOD billboard folders named after the plugin when a file in them does not name one of the plugin's own records by FormID (those that all do are moved: see below); LooksMenu overlay folders (`F4SE\Plugins\F4EE\Overlays\<plugin>`); `seq\<plugin>.seq`; `<plugin> - Geometry.csg` and `<plugin>.cdx` in the Data folder ("clean" precombines: the precombined meshes take their geometry from that file, which the game loads only while the plugin is active, and they store a hash of its name, so a compiled, disabled plugin's precombined meshes would lose their geometry); a script property in a plugin's record holding a plugin's file name (Sim Settlements 2 add-on configs check `GetFormFromFile(their own FormID, that name)` and reject the add-on when it does not match), except the case below | kept |
| **Safe** (compiler) | `Data\<plugin>.ini` (the game reads a mod's own INI only while its plugin is active) | its settings are carried, in load order, into the last output's INI (`Data\<output>.ini`), read while the outputs are loaded. Outputs load after every plugin that stays, so a plugin whose setting would end with another value (a plugin that stays sets the same setting later today) stays in the load order (Kept Out Automatically: Plugin INI) | compiled |
| **Safe** (compiler) | A Sim Settlements 2 add-on config's `sAddonFilename` naming the plugin that adds the config | the compiler writes the output plugin's name there, where the config then is, so SS2's check passes; it is SS2's only use of the name besides its log (Validation: "Script Property", Info). Configs without `sAddonFilename` are not tied to their plugin at all | compiled |
| **Unsafe** | Cannot be preserved | F4SE DLLs (compiled code), `GetFormFromFile` with a FormID computed at run time, blueprint data written without a FormID | kept |
| **Unknown** | Its meaning cannot be established | the name assigned, compared or joined in a script; a config naming the plugin without a FormID; other files or folders named after it; a script that does not read back exactly | kept |

**LOD billboards move with their records.** The game finds a billboard in `textures\terrain\lodgen\<plugin>\` by its plugin and the record's FormID, for example `Tree_0001A2B3.dds` and `Tree_0001A2B3_n.dds`. A file there must name exactly one FormID, as an 8-digit word with load order byte 00, and that FormID must be one of the plugin's own records. When every file in the folder does, the folder is *Safe*. The export then copies each file into the output's folder, under the record's new FormID, and lists the copies in `Multiplexer_LODBillboards.tsv`. If any file does not, the plugin stays out as before.

Where they are found: script properties (VMAD) in the active plugins' own records, compiled scripts and Papyrus sources anywhere, configuration files under `F4SE\Plugins`, `MCM\Config` and `MCM\Settings`, F4SE DLLs (ASCII and UTF-16 strings), and every folder and file name, in loose files and archives. Names are matched whatever their letter case, as whole names (`MyModS.esp` is not `ModS.esp`); when a longer active plugin name ends at the same place (`Power Armor.esp`), it wins.

**Where to see them.** The **Dependency Report** (HTML, TXT, JSON) has a block per plugin: the number of references, each reference (up to 200 per plugin in HTML and TXT; JSON has all) with its type, use, location, classification and reason, then the overall classification, the reason and the recommended action. The **Asset Report** lists every reference, and the **Plugins** page shows them in the plugin's details.

## Advanced Users Auto-Merger

![Auto-Merger](images/18-auto-merger.png)

An optional, separate mode for experienced users (left sidebar, under Tools: **Auto-Merger**). It is off by default; the normal compiler never needs it.

**What it does.** With the Auto-Merger on, a plugin whose filename references are all **Safe** or **Rewritable** is compiled, and exactly its Rewritable references are changed, in copies written into the output folder:

- **Scripts (.pex):** `GetFormFromFile` gets the output plugin and the record's new FormID; `IsPluginInstalled` gets the output that holds most of the plugin's records. Each changed use points at its own string, so a string the script uses elsewhere is never renamed. A FormID the plugin does not define is left as it was (the game found nothing before either).
- **Configs:** `Plugin.esp|FormID` pairs get the output plugin and the new FormID, with the same number of digits; MCM `pluginRequirements` entries get the output plugin.

Nothing else in a file changes, and compiled files are never patched by blind byte replacement: every change is made at the exact place the scanner recorded.

**Plugin name and FormID pairs (report only).** Sim Settlements 2 keeps many plugin names in structs with `sPluginName` and `iFormID`; those still keep their plugins out. The Auto-Merger Report has a section that shows how every script uses those two members, a verdict (Clean or Not clean), and which plugins nothing but these pairs keeps out. It does not change what is compiled; it is the evidence needed before such pairs could be rewritten.

**Checks (fail closed).** During **Compile**, before anything is written, every copy is:
1. scanned again;
2. checked to contain exactly the expected changes;
3. checked that no reference to a compiled plugin remains that depends on its file name;
4. checked that every reference to other plugins, and every safe one, is unchanged;
5. compared byte for byte with the original outside the changed places (scripts must also read back exactly);
6. checked to name only outputs of this build.
7. for every rewritten `Plugin.esp|FormID` pair (MCM configs and other configs): checked to name the same record as before. The record the original pair named (its type and Editor ID in your load order) must be the one the build mapped to the new FormID and the one the output holds there. A pair read by an MCM control as a global (`"sourceType": "GlobalValue"`) whose record was not a global to begin with is noted in the report, not blocked: the mod shipped it that way.

A copy that fails any check keeps its plugins in the load order (**Kept Out Automatically**, with the reason) and the compilation runs again without them.

**Export is a transaction.** All copies are written beside their targets and read back; only then are they moved into place. If any step fails, nothing changes: earlier copies are restored and the error is shown. `Multiplexer_Relinked.tsv` in the output folder lists every change: file, written and original checksums, plugin, location, use, old value and new value.
- **Your mods are never changed.** A file already in the output folder that this app did not write is never replaced: its plugin is kept out instead (with Vortex or a manual install, where the output folder is Data, choose a separate output folder).
- Copies must override the originals: in Mod Organizer 2 keep the output mod below (after) the mods it relinks.
- **To undo**, turn the Auto-Merger off and export again, or delete the files listed in the manifest. Copies changed since they were written are left alone.
- The output folder's own copies are never read as originals when scanning.

The tab lists every plugin with filename references (**Kept Out**, **Kept Out by a Failed Check**, **Relinkable**, **Compiled and Relinked**), every file with its classification and result, and every change. The **HTML / JSON / TXT** buttons save its own report, also written by **Export All** as `AutoMergerReport`. On the command line: `--auto-merge`.

Start a new game when using it, and keep backups of your mod setup.

## Reports

**Reports** previews each report and exports it as HTML, JSON, TXT or PDF. **Export All** writes every report to a folder in all three file formats (HTML, JSON and TXT). The TXT reports are plain text with aligned columns, for reading in any text editor. The command line's `--reports DIR` writes them too.

## Diagnostics (optional Diagnostic Recorder)

![Diagnostics](images/17-diagnostics.png)

`MultiplexerDiagnosticRecorder.dll` is an optional F4SE plugin that records a small, fixed set of events while you play: the game, F4SE and recorder versions, F4SE's start-up, game data, new game, save loading and saving messages, the active plugins as the game reads them, which F4SE plugins loaded (with F4SE's own reasons for those that did not), and whether the game exited normally. It changes no plugin, save or game data, and it is not a crash logger (keep Buffout 4 for crash logs). To see which archives the game reads, it watches three of the game's own Windows calls (INI reads and file opens): each call is passed on unchanged to whatever handled it before, so nothing the game or other plugins do changes.

1. **Settings → Diagnostics:** turn on *Prepare the Diagnostic Recorder with each export*.
2. **Export.** `Multiplexer Output\Diagnostic Recorder\` holds the DLL, *Multiplexer Diagnostic Recorder.zip* and install notes, beside the package, never inside it. The F4SE archive loader stays part of the build.
3. Install the zip as a mod (Vortex or MO2), or copy the DLL into `<game>\Data\F4SE\Plugins` (F4SE loads plugins from that folder only, never from the game folder itself). Start the game through F4SE.
   The **Diagnostics** page shows whether it loaded (green *loaded*), read from F4SE's `f4se.log` of the last game start; **Check Installation** gives the details: the DLL found in a folder F4SE does not read, F4SE's own reason for refusing it, or the game not started through F4SE. The recorder also writes `Documents\My Games\Fallout4\F4SE\MultiplexerDiagnosticRecorder.log`, a short plain-text log beside the other F4SE plugin logs: loaded, recording to which file, main menu reached, game exited normally. `fo4mx diagnose --install` does the same check from the command line.
4. **Diagnostics → Open Newest Log.** The **Archive compatibility** section compares the archive list in your INI with what the game received when it read it and with the BA2 files it actually opened: requested, verified and missing archives, and the first missing one with its position in the list (a list the game cut short shows exactly where). Each finding gives a likely cause, its evidence and what to check: the game stopping while loading a save, while saving or while loading the plugins; F4SE plugins that did not load and why; compiled plugins still enabled, output plugins not enabled, or a load order that differs from the one Multiplexer built for.

**Faster Loose Files warnings.** With the recorder installed, `FasterLooseFiles.log` warns that *CreateFileW (and CreateFileA) now goes to MultiplexerDiagnosticRecorder.dll first … calls still reach it only if that plugin passes them on*. This is expected and harmless: the recorder hooks file opens after Faster Loose Files did and passes every call straight on to it. Its own summary line in the same log confirms it (`served=` counts files it still handled, `errors=0`). The warning goes away when you uninstall the recorder.

Logs are in `Documents\My Games\Fallout4\F4SE\MultiplexerDiagnosticRecorder` (the newest 10 sessions). Paths in your user folder are written as `%USERPROFILE%`, and saves by name only, so a log can be shared. `fo4mx diagnose` does the same from the command line. [Diagnostic Recorder](DIAGNOSTIC_RECORDER.md) has the details.

### After a test session: Last Session Summary

**Diagnostics → Last Session Summary** reads every log the last game session left and lists what they point at on one page, each with the Diagnostics button that reads that log in full: whether it crashed (and where), Dump Diver's findings, hangs and refused saves from the Load Monitor, F4SE plugins that did not load, scripts calling functions no loaded F4SE plugin provides or filling the Papyrus log, and the Diagnostic Recorder's warnings. The session starts when F4SE did (`f4se.log`; else the Papyrus log's first line, else the Load Monitor's *Started:* line); a crash log, Papyrus log, Load Monitor log or Recorder log written before that belongs to an earlier session and is listed under *Left out*. Dump Diver, the Load Monitor and the Diagnostic Recorder are optional: one that is not installed is simply not mentioned. With the load order scanned it also names installed F4SE DLLs that F4SE did not see, and mods whose plugin is on while their DLL is gone. Each summary's key facts are kept (`Multiplexer Session History.tsv` beside the app's data, the newest 30 sessions), and the next summary says what changed since: a crash or not, F4SE plugins loading again or no longer, scripts calling missing functions, Papyrus errors and log size, the time to the main menu, hangs and refused saves. While the app is open, it offers the summary 30 seconds after the game closes (this replaces the Load Monitor's own offer); untick *Offer this when the game closes* in the summary, or press *Don't Ask Again*, to stop it. The support bundle includes it as `last session.txt`. Command line: `fo4mx last-session [--load-monitor-log FILE] [--history FILE|none]` (no scan needed).

When a crash is in Windows, Direct3D or the graphics driver (`dxgi.dll`, `nvwgf2umx.dll`, ...) and Dump Diver is not installed, Read Crash Log, `fo4mx crash-log` and the summary suggest it: a crash logger names no mod there, and Dump Diver's every-thread stacks can. Only a suggestion; nothing else changes without it.

### The same crash keeps happening: Crash Search

**Diagnostics → Crash Search…** finds the plugin behind a crash you can repeat, by halves. It starts with the plugins your latest build brought in or changed (edit the list, one per line), says which half to switch off for the next session, and narrows it down from **It Crashed** or **No Crash** after each one: about five sessions find one plugin among thirty. A suspect is only named once a session crashed because of it or stopped crashing without it: when the search is down to one plugin that no session has tested on its own, it asks for one more session with that plugin off. If the game still crashes then, it says **None of the suspects** and lists what was ruled out, so you can start again with other plugins. Each step lists the plugins that need one being switched off, to switch off with it. The search is kept between app starts (`Multiplexer Crash Bisect.txt`) until **Finish**, and the Dashboard shows it while it runs. A suspect that needs one being switched off goes off with it and counts in that session, so the result holds for it too. From the command line: `fo4mx crash-search start [PLUGIN...]`, then `crashed` or `no-crash` after each session, `status`, and `stop` (the same file; the command line does not list the plugins that need them). Play these sessions on a test save or a new game, not your main save, and switch everything back on at the end.

### Load Monitor (slow loads and hangs)

The Load Monitor is an optional F4SE plugin, a separate mod on Nexus Mods, that watches the game start and load a save: which stage it is in, which file it was last seen reading, what the threads are doing when loading goes quiet, and the memory in use. It is not part of this app's download: install it with your mod manager like any other mod, and the app finds it and reads its log. **Diagnostics → Load Monitor** says whether your mods install it, names 0.7 editions left installed (**Remove Old Editions…**), and whether its overlay will be a window or drawn in the game's picture (exclusive full screen).

**Read Load Monitor Log** (or `fo4mx load-log`) reads its newest log in plain words: how the session ended (closed normally, hung, or likely crashed), the stages with their times, the longest silences with what was last observed and a plain reading of the threads, memory warnings, and the mods behind the output plugins it names. For Fallout 4 1.10.163 it adds what the game itself was doing in a silence or a hang, by the names of its functions (*In the game: GameVM::LoadGame*, for example, is the scripts' part of a save); the names come from the [f4_decomp](https://github.com/momusdigital/f4_decomp) project and some are its best guess. The reading also ranks the plugins the loading time went to. When a silence follows a loose precombined mesh or previs file, it names the cell (its plugin and FormID), and the reading lists the cells whose loose precombine or previs files were opened. Since 0.9 it also names the file inside an archive the game was last reading, lists missing assets (by folder) and loose files that replace an archive's copy (by mod), says when opening files is slow (antivirus) or a drive reads like a hard disk, gives the peak video memory against its budget, and times loading during play (Build History's *In play* column). The reading shows the session on a time line; **Save Report (HTML)…** (or `fo4mx load-log --html FILE`) saves both as one web page to share. Naming files needs the load order scanned. **Compare Sessions…** puts two sessions side by side (by default the one before the newest, and the newest). It keeps the logs of the last 5 sessions, and the **Build History** shows the typical start-up and save load time it recorded for each build; when the latest build made loading clearly slower, Build History and the Dashboard say so, naming the plugins it changed. While the app is open, a session that ended in a hang or a crash is offered for reading as soon as the game closes (with the crash log written at the same time). With each export, the overlay learns which mods are in each output plugin, so it shows them beside the file being read. The support bundle includes its logs and reading. [Load Monitor](LOAD_MONITOR.md) has the details.

### xEdit: a second check of the build

xEdit (FO4Edit) can check the output plugins on its own, as a second opinion beside Validation. **Diagnostics → xEdit** says which copy it found: the one set in Settings → Diagnostics, one in Mod Organizer 2's executables, or one in or beside the game folder or MO2's folder. **Start xEdit** starts it the way your mod manager needs: with Mod Organizer 2, through MO2 (by its title in MO2's executables) so it sees the output mod; started on its own it would not. A global MO2 instance cannot be started from here: start xEdit from MO2.

To check: export, install the output mod and switch it on, Start xEdit, keep every plugin ticked and press OK. When the Messages tab says *Background Loader: finished*, select the output plugins (`Dummy_Plugin_*.esp`, `Multiplexer_Patch.esp`), right-click, **Check for Errors**, wait for *All Done*, and close xEdit without saving. **Read xEdit Log** then reads `FO4Edit_log.txt` (xEdit writes it beside itself when it closes; a text file with the copied Messages works too): the errors counted by kind and by plugin, and for each error in an output record the mod and record it came from (from the build's FormID map). An error the original mod has as well (check its plugin the same way) is that mod's own, not the build's. The support bundle includes the reading as `xedit check.txt`. Command line: `fo4mx xedit-log [FO4Edit_log.txt] [--formmap Multiplexer_FormMap.tsv]` (exit code 2 when there are errors).

### Crash logs (Buffout 4, Addictol Crash Logger)

Once you play on compiled output, a crash log names the output plugins (`Dummy_Plugin_03.esp`) and their FormIDs, which say nothing about the mod behind them. **Diagnostics → Read Crash Log** reads the newest `Crash-*.log` from `Documents\My Games\Fallout4\F4SE` (or one you choose) against your latest build. Every FormID the log names is read with the log's own plugin list (the load order the game had). One that an output defines is translated through the build's FormID map to the original mod, object ID, Editor ID and type. A record of another plugin that the outputs change is marked, and so is a redirected copy. For Fallout 4 1.10.163, a place in the game's own program (`Fallout4.exe+0359E28`) is shown with the name of the function there; the names come from the [f4_decomp](https://github.com/momusdigital/f4_decomp) project and some are its best guess. "Save…" keeps the reading as text, ready to send. With [Dump Diver](https://www.nexusmods.com/fallout4/mods/112592) installed, its report of the same crash (`Documents\My Games\Fallout4\F4SE\DumpDiver`, captured within 5 minutes of the crash log) is read too, and a Dump Diver report can be opened on its own (also when there is no Buffout 4 log). Its `.json` holds every thread's call stack: when a mod's DLL was creating a Direct3D device on another thread at the time (for example from an F4SE message), the reading names that DLL and its mod. That can break the game's renderer, so the game crashes in `dxgi.dll` or the graphics driver with no mod on the crashing thread's stack, and a crash reporter names no mod. Dump Diver's `.txt` lists only some threads, so the `.json` is preferred. Command line: `fo4mx crash-log [Crash-*.log] --formmap <export>\Data\Multiplexer_FormMap.tsv`.

Logs from Buffout 4 and from Addictol Crash Logger are both read, with or without a Multiplexer build. The reading starts with the logger, the module the game crashed in and the first frames of the call stack (with function names where the logger gives them).

**The build before the crash.** The reading names the build exported last before the crash log was written (from the build history): its date, how long before the crash it was made, and the plugins it added, updated, compiled for the first time or returned to the load order. If the game ran well before that build, those are the first to look at. The command line does the same (`fo4mx crash-log [--db FILE]`), and the support bundle's crash reading includes it.

**Precombine crashes.** When the log names a cell's precombined mesh (Addictol shows it as a node such as `0000E4CD_135B94FB_OC`: the cell's object ID, then the mesh), and especially when the game was loading combined geometry (`BGSCombinedCellGeometryDB` on the stack), the reading says so. These crashes usually mean the cell's record and its mesh files come from different mods. With the load order scanned, it goes further:
- the cell whose winning record lists that mesh, and the plugin (and mod) that wins it;
- every plugin that changes the cell, in load order, and whether its record lists that mesh;
- the mod the mesh file comes from, and the copies it overwrites;
- what that points to: the mesh made by one previs mod while another plugin wins the cell, a mesh from a mod with no plugin for the cell replacing the winner's, or the same mod for both (then a damaged file, or a reference changed by another plugin);
- with Check Cells run, the cell's known problems.

**Diagnostics → Read Papyrus Log** does the same for `Documents\My Games\Fallout4\Logs\Script\Papyrus.0.log`, where script errors are written. It shows:
- the most frequent errors, counted once per message whatever object they name;
- the scripts in errors (from call stacks, "Cannot open store for class" lines and `.psc` names), each with the mod that provides it, and which ones the game could not load;
- every object the log names by FormID, with the original mod behind each compiled record. Records named in errors are listed first;
- scripts calling functions that no loaded F4SE plugin provides (`Unbound native function "X" called`): the mod's DLL is missing, did not load, or is for another game version. Each is listed with the functions, how many calls failed and how often (a script polling on a timer can fail many times a second), with what to do: reinstall the DLL, or, when you removed it on purpose, disable the mod's plugin too;
- scripts whose errors and call stacks fill at least a tenth of the log, with their share.

A crash or Papyrus log written before the build was exported was made with another build: its output FormIDs would be translated through the wrong map, so the reading starts with a warning. A Papyrus log has no plugin list of its own, so FormIDs are read with your current load order. Scan first, and read the log before you change the load order. Command line: `fo4mx papyrus-log <install> [Papyrus.0.log]`.

**Diagnostics → Check Startup** answers two questions after a session: did the start-up quests the build compiled run, and which MCM menus should appear? It reads the latest build's output plugins, the Papyrus log, `Documents\My Games\Fallout4\F4SE\MCM.log` and the load order the game had (the plugin list F4SE writes to `f4se.log` when a save is made or loaded, else your scanned one). It shows:
- the start-game quests in the outputs, how many the log shows running, and the ones whose script could not attach. Those never run, so nothing they would show ever appears. "Script file missing in the mod" means the mod names a script it does not ship: the same error appears without the build;
- the start-up quests that hold message boxes, with each message's text, so you know what to expect in the first minutes of a new game. Most are menus or prompts shown only when you use something;
- **missing scripts**: every script the Papyrus log says the game could not find (`Cannot open store for class X, missing file?`), looked up in the scanned install. Each one is either *not shipped by any mod* (no loose file and no archive in your load order has it: the mod names a script it does not ship, or it comes with a requirement, optional file or patch you have not installed; the same without the build), *in an archive the game did not open* that session, *in an archive the game opened* (with its number, and a note when it is past the 255th general archive, where Fallout 4 needs an archive limit raiser), or *loose*. The objects each script was to attach to are named by the plugin they come from. Scan first, so there is an install to look in; with the F4SE archive loader, its log (`Documents\My Games\Fallout4\F4SE\MultiplexerArchiveLoader.log`) says which archives the game opened. A script that is in an archive the game opened, yet reported missing, usually means the Papyrus log is from a session before the last Apply to Game;
- popups that found no message (`Show()` on a None property), with the plugin behind each. One in a plugin the build compiled is worth a look;
- the MCM menus whose required plugin the build compiled: their requirement now names the output. MCM hides a menu whose required plugin is not active, so each listed menu should appear in game; a missing one means the original config won the file conflict over the relinked copy. MCM.log's settings count and warnings are shown too.

A quest that starts without problems leaves no trace in a Papyrus log, so "no trace" is normal: the check reports what the log proves.

**Console quest check: asking the game which quests are running.** To confirm the start-up quests directly, Check Startup writes `Multiplexer_QuestCheck.txt` into the game folder: a console batch with `GetQuestRunning` and `GetStage` for each start-game quest in the build's outputs. In game, once you are past the start (out of Vault 111, or after loading a save):

1. Open the console (`~`).
2. Type `scof "Multiplexer_QuestCheck_Result.txt"` (saves the console's output to that file in the game folder).
3. Type `bat Multiplexer_QuestCheck` (runs the checks; it takes a moment).
4. Close the console, quit the game (it may hold the result file open until then), and run **Check Startup** again.

Check Startup takes the newest result it finds in the game folder, its `Data` folder, `Documents\My Games\Fallout4` (and its `F4SE` folder) and, with Mod Organizer 2, its `overwrite` folder; when there is none it lists where it looked. A console replacement mod can stop `scof` from writing the file: turn that mod off for one session, or save the console's text another way (the lines such as `GetQuestRunning >> 1.00`, from the start of the batch) and pick it with **Open Result File…** in the Startup check window. A file picked there is remembered, and a newer one found in those folders is used instead.

The "Console quest check" section then lists each quest as running, ran (not running, but past stage 0: it did its job and stopped), not running (with no stage set: it never started, or stopped without setting one), or unknown to the game (its plugin is not loaded), and lists the not-running ones by mod. A result file older than the build is ignored. Nothing is installed in the game for this: it is the game's own console. Quests are named by EditorID where the console takes one, else by FormID.

Command line: `fo4mx startup-check <install> [Papyrus.0.log] [--mcm-log MCM.log] [--build <export>] [--f4se-log f4se.log] [--console Multiplexer_QuestCheck_Result.txt] [--write-batch Multiplexer_QuestCheck.txt] [--archive-loader-log MultiplexerArchiveLoader.log]`; with `--build` and `--f4se-log` no scan is needed (use `none` for the install). With a scanned install, the batch and result default to the game folder. The support bundle includes this reading and MCM.log.

**Diagnostics → Check a Mod…** is for a mod that loads but doesn't seem to work. Pick its plugin; the check lists the later plugins whose versions of its records leave out its changes (and the changes of the plugins made for it, such as its patches), so in game those records work as the later plugin has them. Changes in records a build merges (lists such as form lists, leveled lists and keywords) are counted apart when the merged version a build writes holds them, and so are changes the last build carried with the Compatibility Patch option: those are lost only without a build. For each plugin in the lists it gives the number of changes and records, the record types, which patch still held the changes before it loaded ("Kept until it loads by"), and examples. Plugins made without the mod as a master are listed first: they never had its changes. Plugins made with it as a master (usually patches that adjust it on purpose) are listed separately. The check reads the conflict analysis of the scanned load order, so it needs a scan and analysis first. For the changes it lists, a Multiplexer build keeps the same winning versions, so the answer is the same with or without a build. The plugin picker is a search too: type any part of the name. To fix it, load the plugins in the first list before the mod and its patches (their own changes to those records are then lost instead), use a patch made for both, or turn one off. Command line: `fo4mx overwritten <install> <plugin> [--examples N]` (exit code 2 when changes are overwritten).

**Cells that crash or flicker.** **Diagnostics → Check Cells** (`fo4mx previs-check <install>`) reads every cell of your load order, with or without a build, for deleted navmeshes, deleted references that a precombine or previs list still names, precombined meshes and previs files that are not installed, and other deleted references. Each finding names the cell, the record and the plugin responsible, with the fix; filter by a cell's name or FormID (e.g. the one in a crash log) or show crash risks only. It also finds precombined meshes that do not match the cell record (another mod's copies winning over the cell's own mod's, or a winning record pairing an installed mesh with other references than the version it was made for: both crash risks, with Mod Organizer 2 or Vortex), previs read with another plugin's master list, precombines made stale by a later mod, dropped precombines and previs, broken exterior previs clusters, and light plugins whose own cells have precombines or previs (the game does not find a light plugin's files). The **By mod** tab sums it up per mod with what to do; Read Crash Log then lists the findings for the cells a crash names, and Ready to Test? shows the crash risks. See [WORLD_CHECK.md](WORLD_CHECK.md).

**Reference handles.** Fallout 4 holds every loaded reference in a fixed pool of 2,097,152 reference handles. Every placed reference of a plain ESP takes one at start-up; an ESM-flagged plugin's temporary references take one when their cell loads; spawned actors, projectiles and dropped items take one while they exist. When the pool is full, references stop loading: objects and NPCs are missing, scripts find no markers, a new game may never finish loading. The Compilation Report's **Startup References** row estimates how many a build creates at start-up. When there would be too many, records that need no plain ESP go to ESM-flagged outputs (**Load Tiers** in the report). A cell a plain mod changed without a precombine date is then also written in a plain ESP output, because only there does the game drop the cell's precombined meshes for the mod's changes to show.

The [Pointer Handle Limit Fix](https://www.nexusmods.com/fallout4/mods/108851) (`FalloutHandleCapRaise.dll`, an F4SE plugin for 1.10.163, 1.10.984, 1.11.221, 1.11.240 and VR) doubles the pool to 4,194,304. Multiplexer finds it in `Data\F4SE\Plugins`:
- the start-up warning uses the raised pool when it is installed;
- the readiness check recommends it when a build creates 1.5 million or more references at start-up, and says when it is installed but did not raise the limit (an older Addictol blocks it: update Addictol to 1.5.0 or newer);
- **Diagnostics → Reference Handles** reads its log (`Documents\My Games\Fallout4\F4SE\FalloutHandleCapRaise.log`): whether the pool was raised, and the handles in use in each five-minute report, with the most in use;
- support bundles include that log and its reading.

Multiplexer does not ship or install it.

**Diagnostics → Check a Save…** says whether a save would lose anything. It reads the plugins the save was made with and compares them with your load order. After Compile, it compares them with the load order the build would give instead. It lists:
- plugins the save holds that will no longer load;
- plugins the build compiles. Their records get new FormIDs in the outputs, so a save made while they were in the load order loses what it holds of them: start a new game, or leave them out of compiling;
- records of the build the save was made with that the next build moves, renumbers or drops (see *Changes since the previous build*);
- plugins new to the save (usually fine).

It also warns, first, when the save was **made with an earlier build** than the one the game loads now: it was saved before the output plugins in your load order were written (the save's own date, from its header, against theirs), or it names an output the current build does not have. Each build can renumber records and move them between outputs, so such a save holds them under FormIDs that now name other records, or none: quests, scenes and scripts can break (in `Papyrus.0.log`, "cannot be bound" errors for scenes and topics). Start a new game with the current build, or switch back to the build the save was made with. If you loaded such a save, restart the game before starting a new game. The readiness check before playing warns about your newest save the same way.

It compares plugin lists only and does not read what the save holds of each plugin. Command line: `fo4mx check-save <install> [save.fos] [--next]`. It exits with code 2 when the save would lose something.

**Diagnostics → Support Bundle…** saves one zip holding what it takes to look into a problem, ready to send:
- the latest export's notes (`Multiplexer_Instructions.txt`, `Multiplexer_Build.json`...), its reports and the build's own records (FormID map, redirected copies);
- this app's logs and your load order (`plugins.txt`, `loadorder.txt`, `modlist.txt`);
- the newest crash log with its reading against the build;
- the newest Diagnostic Recorder log;
- with [Dump Diver](https://www.nexusmods.com/fallout4/mods/112592) installed (it is optional), its newest report (`.json` and `.txt`) and its reading; never the `.dmp` memory dump;
- `Papyrus.0.log` and its reading, a check of your newest save against the build, this build compared with the previous one, and the Precombined Cell Check, Previs Check and Kept Out Automatically rows (the app only; the command line adds the Papyrus log itself);
- the settings.

It never includes plugins, archives or other mod files. In every text file, your home folder and user name are replaced with `<user>`. Its `README.txt` lists what is inside, and when each report was written. A build that stops on blocking errors is not exported, so it writes its reports to `Stopped Build Reports` beside the results database (the stop message says where); the bundle includes them as `reports/stopped build/`, and a later build that passes removes them. The reports come from the latest **export**: when you compiled since (a build that stopped on errors is not exported), the README and the top of the text report say the report describes an earlier build, and the app says so when the bundle is saved; the log, `validation highlights.tsv` and `build comparison.txt` describe the latest compilation. A long log keeps its end; a long report keeps its start, where its summary is. Command line: `fo4mx support-bundle <install> [--out FILE.zip]`.

## Command line

Everything is also available through `fo4mx` (run `fo4mx help`), for example:

```text
fo4mx compile --mo2 "C:\Modding\MO2" --profile "Test" --outputs 16 --strategy type --dry-run
```

`--dry-run` stops after validation. `fo4mx status …` prints the build status and every change since the last build (exit code 3 when an Update Build is needed, handy for scripts). `--no-cache` forces a full rebuild. `fo4mx scan … --scan-scope preview-inactive` also lists what each inactive plugin would bring if enabled.

## Troubleshooting

| Symptom | What to do |
|---|---|
| A mod you expected to compile is ineligible | The Plugins page shows the reason, and **Blocking Types** shows which unsupported types hold back the most plugins. Most often a script or config names it by file name, or a plugin that stays needs it as a master: **Holding Back** shows which plugins that stay keep the most others out. |
| You want to be sure the record layouts match your game | **Validation → Check Record Definitions** decodes every supported record in your load order and lists any layout that looks wrong under **Definitions**. Findings never block export, and compiled records are always protected by validation. |
| Validation: "Undescribed Data … bytes the record definitions do not describe" | The record holds bytes no layout describes, and they cannot be shown to mean the same in the output. The bytes are preserved, but not safe to move, so the plugin stays in the load order. Describing that subrecord (from xEdit) lets it compile; please report the record type and subrecord. |
| `MULTIPLEXER_BUILD_FAILED.txt` in the package folder | The last export failed (a plugin could not be written, the written files did not match what was compiled, or a relink failed). Its plugins and zip were removed; do not install the folder. Fix what the note names and build again. |
| Validation: "Only N% of FormIDs in X Y resolve" | The field layout for this runtime looks wrong. Please report it with the plugin name. |
| A mod loads but doesn't seem to work (its perks, items or changes don't show) | **Diagnostics → Check a Mod…** names the later plugins that overwrite its changes. Load those before it and its patches, or use a patch made for both. |
| Missing textures in game after switching | Merge `Multiplexer_Archives.ini` into `Fallout4Custom.ini`. |
| `FasterLooseFiles.log` warns that CreateFileW/CreateFileA "now goes to MultiplexerDiagnosticRecorder.dll first" | Harmless: the Diagnostic Recorder watches file opens and passes every call on to Faster Loose Files. Its summary line (`served=`, `errors=0`) shows it still works. Uninstall the recorder when you no longer need it and the warning goes away. |
| "The results database was damaged … set aside" at start-up, or after a task failed with "database disk image is malformed" | A crash or power cut while the app was writing its results left `multiplexer.sqlite` unreadable. The app moved it aside as `multiplexer.sqlite.unreadable` (keep it if you report the problem), made a new one, and put back your conflict winner choices: from the damaged file where they could still be read, else from `multiplexer_decisions.backup.json`, which the app writes beside it after every change to your choices. Damage deep in the file is only found when a task reads that part, so that task fails once; the next one works. Scan and Analyse again to fill the new database; patch plan choices are in their own file and were not affected. |
| A localised mod shows empty names | Its `Strings\<plugin>_<lang>.STRINGS` files were not found, in the game's language (`sLanguage` in its INIs) or in English. Check that the mod is installed completely. |

Logs are written to `%LOCALAPPDATA%\Fallout4MultiplexerRenewed\logs`. The **Log** button in the status bar shows them live.
