# Previs and precombine check (cells)

**Diagnostics → Check Cells** (or `fo4mx previs-check <install>`) reads every cell of the load order as it
stands, with or without a build applied, and reports what can crash the game in a cell or break it. It only
reads: nothing in the load order or the build changes. Every finding names the cell, the record, the plugin
responsible, what is wrong and what to do about it.

## Step 1 (this version)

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

## Next steps

- **Previs read with another plugin's master list.** The plugin that wins a cell is not the one its previs and precombines were generated with, and their master lists differ, so the game reads the previs file's FormIDs wrong (objects vanish or pop in). Read the file in both numberings and name the plugin to load after.
- **Precombines made stale by a later plugin.** A plugin loading after the precombine generator moves, replaces or removes a reference baked into a precombined mesh (floating, doubled or missing objects).
- **Precombines or previs switched off** by a later cell record (performance).
