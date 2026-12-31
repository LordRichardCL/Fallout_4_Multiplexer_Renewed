# Previs and precombine check (cells)

**Diagnostics → Check Cells** (or `fo4mx previs-check <install>`) reads every cell of the load order as it
stands, with or without a build applied, and reports what can crash the game in a cell or break it. It only
reads: nothing in the load order or the build changes. Every finding names the cell, the record, the plugin
responsible, what is wrong and what to do about it.

## Step 1

| Finding | Risk | What it means |
|---|---|---|
| **Deleted navmesh** | Crash risk | A plugin deletes another plugin's navmesh (`NAVM`) instead of leaving it. The game can crash when the area loads or an actor paths through it. Restore it from the plugin that defines it, or use a patch that does. |
| **Deleted reference in a precombine** | Crash risk | A plugin deletes another plugin's placed reference, and the cell's precombine (`XCRI`) or previs (`XPRI`) list still names it. The game can crash when the cell loads. In xEdit, *Undelete and Disable References* on that plugin keeps the reference, disabled. |
| **Missing precombined mesh** | Crash risk | The cell's winning record names precombined meshes (`meshes\precombined\<cell's plugin>\<cell>_<mesh>_oc.nif`; no plugin folder for `Fallout4.esm` cells) that no loaded archive or loose file provides. Install the mod that provides them (usually the precombine or previs mod the cell record comes from), or load a plugin after it whose cell record matches the meshes you have. |
| **Missing previs file** | Visual | The cell's winning record has previs data (`XPRI`, its own previs file: no `RVIS` to another cell), but `vis\<cell's plugin>\<cell>.uvd` is not installed: objects can vanish or show through walls. |
| **Deleted reference** | Note | A plugin deletes another plugin's placed reference instead of disabling it. Anything still pointing at it (a script, a linked reference, an enable parent) can crash the game. *Undelete and Disable References* in xEdit fixes it. |

Only the winning version of each record counts (what the game loads). Deletions by the base game's own plugins (the official DLCs) are left out: they delete some of `Fallout4.esm`'s records by design. When the deleting plugin is an output of a build, the finding says so: the deletion comes from one of the mods it compiled, and checking again after **Switch back** names which.

Missing meshes and previs files are looked for only when the scan read the assets (archives and loose files); the summary says when it did not.

The results: a table on the Diagnostics page (filter by cell, record or plugin; crash risks only), `fo4mx previs-check` (a summary on screen, every finding in `Multiplexer_CellCheck.tsv`, exit code 2 when there is a crash risk), and `cell check.txt` / `cell check.tsv` in a support bundle made after the check ran.

## Step 2

| Finding | Risk | What it means |
|---|---|---|
| **Previs read with another master list** | Visual | The game reads a previs file's FormIDs in the numbering of the plugin whose cell record wins. When the file was made for another plugin with a different master list, its FormIDs name other records or none: objects vanish or pop in depending on where you stand (`tpc` in the console makes them reappear). The plugin it was made for is the one among the cell's versions with previs data whose master list resolves the most of the file's FormIDs to records that exist (ties: the plugin from the mod providing the file). The finding names both plugins, how many FormIDs read wrong, and an example. Fix: load the maker after the winner (when the winner's cell record is not needed), use a patch made for both, or regenerate the previs. |
| **Precombines made stale** | Visual | A plugin loading after the one the cell's precombined meshes were made with (the first version with the winner's mesh list) changes a reference baked into them: moved or rotated (`DATA`), base object replaced (`NAME`), rescaled (`XSCL`) or disabled/enabled. The meshes still show it as it was: objects float, double up or do not go away. One finding per cell and plugin, with the count and an example; other changes (a script, ownership, a name) are not counted. |
| **Precombines dropped** / **Previs dropped** | Note | The winning cell record (not a partial one) has no precombines or previs data, though an earlier plugin gave the cell some: the cell draws each object on its own, or works out visibility as it goes (slower). |

On the owner's load order this is the case behind Sanctuary's vanishing roads: `ZPs Lootable Containers.esp` loads after `prp.esp` and wins the cell, and its master list puts DLCworkshop03 where PRP's puts DLCCoast.

## Step 3: summary, crash logs, readiness, clusters, navmesh links

- **By mod.** Every finding has the plugin responsible (the one deleting a record, or winning a cell it breaks) and, where it breaks another plugin's data, that plugin (the previs or precombine maker). The **By mod** tab (and the text summary, `cell check by mod.tsv` in support bundles, `Multiplexer_CellCheck_ByMod.tsv` from the command) lists each responsible plugin with its crash risks, visual problems and notes, how many cells, and what to do (for example *load prp.esp, StoryWealth-PreVis.esp after it*). Double-click a mod to see its findings.
- **Crash logs.** Diagnostics → Read Crash Log lists the cells the crash names (a `TESObjectCELL` in its registers or stack) with their findings, when Check Cells ran in the session ("no known problem" otherwise), or says to run it.
- **Ready to Test?** has a *Cells* item: the crash risks of the session's last Check Cells and the plugin behind most of them, or a reminder to run it. It does not run the check itself (it reads every cell).
- **Exterior previs clusters.** An exterior cell keeps its visibility in its 3x3 block's file (`RVIS` names the block's cell). **Previs cluster link changed** (visual): the winning record (not a partial one) removes or changes the link an earlier plugin set. A block file that is not installed is reported once, with the cells that need it.
- **What still names a deleted navmesh.** The winning navmesh index (`NAVI`), navmeshes (their edge links) and references in the same cell (door links, `XNDP`) are read for the deleted navmeshes; the finding lists them ("Still named by ...").

## Step 4: precombined meshes that do not match the cell record

Prompted by a crash in `BGSCombinedCellGeometryDB` on a load order with many previs mods (an Addictol crash log naming the mesh `0000E4CD_135B94FB_OC`), which turned out to be a previs conflict. The game loads the precombined meshes the winning cell record lists by name (`<cell>_<mesh>_OC.nif`), so meshes made for another version of the cell load without complaint, and can crash the game as the cell loads.

| Finding | Risk | What it means |
|---|---|---|
| **Precombined mesh from another mod** | Crash | The mod of the plugin that wins the cell ships the meshes its record lists, but another mod's copies of those files win (the mod manager's order). The finding names both mods and how many meshes. Fix: let the cell's mod's meshes win, hide the other mod's copies for this cell, or use a previs patch made for both. When the winner is the base game or Creation Club content it is a note (a mod replacing the game's own meshes without changing the cell is fine when they are optimised copies). |
| **Precombine list differs from its meshes** | Crash | For a mesh the winning record lists, the installed file comes from another mod, made for that mod's version of the cell (the last version from that mod listing the mesh), and the two records pair the mesh with different references. The game loads that mod's mesh with the winner's list. The finding names both plugins, how many meshes differ, and an example. Fix: load the maker after the winner, or use a patch made for both. |

Both need the mods told apart (Mod Organizer 2, Vortex): a plain Data folder names every file's mod "Data", so neither is reported there. A cell with the first finding is not also given the second.

Read Crash Log uses the same reading for the precombined mesh a crash log names: the cell whose winning record lists it, every plugin that changes the cell and whether it lists the mesh, the mod the mesh comes from and the copies it overwrites, and these findings when Check Cells ran.

## Tuned on the owner's load order (first real run)

- **Reordering advice only where the load order allows it.** "Load X after Y" is given only when X can load after Y: never when X is the base game or Creation Club content (they load first), an ESM-flagged plugin while Y is a plain one (ESMs load before plain plugins), or one of Y's masters. Otherwise the fix is a patch made for both, a previs/precombine pack that covers Y (such as PRP), or regenerating the data with Y loaded. The summary lists such plugins separately ("which load before it by design").
- **The base game as shipped is left out**: findings whose responsible plugin is `Fallout4.esm` or an official DLC (a DLC's edits of the game's precombines, test cells whose meshes were never shipped) are not reported.
- **Duplicated test cells** (`...DUPLICATE000`) with missing files are notes, not crash risks: they are usually never visited.
- **Creation Club content** is treated like the base game: what it deletes or ships is Bethesda's and is not reported.
- **Missing 3x3 block previs files** are not reported when the cell links there as the base game made it; when a mod's own cells link to a block it ships no file for, it is a note (the block may have nothing to precompute). A later plugin changing the link to a missing file stays a visual risk.
- **Deleted references are grouped**: one finding per plugin and cell, with the count and examples (one mod's 5,592 rows became 15).
- **Precombined meshes rebuilt by a previs pack** under the same names (PRP's) count as made by the pack's plugin: the maker is the last version from the mod providing the mesh files with the winner's mesh list, when the mods can be told apart (Mod Organizer 2, Vortex), else the first version with the winner's mesh list. Without this, PRP's own fixes to vanilla references were reported as stale.

## Light plugins

| Finding | Risk | What it means |
|---|---|---|
| **Precombines or previs in a light plugin** | Visual | The cell belongs to a light plugin (ESL-flagged) and has precombine or previs data. The game looks for its files under a name that holds the plugin's light slot, so it does not find the ones the mod ships, except for the first light plugin in the load order. Objects can be missing or show through walls, and the cell runs slower. Fix: a version of the mod that is not ESL-flagged, or compile it with *Move precombined new cells* on (interior cells), which gives the files the name the game looks for. |

Such a cell gets this finding instead of *Missing precombined mesh* or *Missing previs file*. Read in the decompiled game (1.10.163); not tried in game.

## Not yet

- References a later plugin adds to a precombined cell (not baked in, so no stale mesh; they are drawn on their own).
- What still names a deleted reference (other than a precombine or previs list): finding every record that names one would read the whole load order.
