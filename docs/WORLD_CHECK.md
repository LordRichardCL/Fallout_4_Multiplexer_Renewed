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

## Not yet

- Exterior previs clusters: a cell whose previs lives in another cell's file (`RVIS`) is checked through that cell only.
- References a later plugin adds to a precombined cell (not baked in, so no stale mesh; they are drawn on their own).
