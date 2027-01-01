# Architecture

This document explains how Fallout 4 Multiplexer Renewed turns a load order into compiled output plugins, and the decisions behind each stage. The code lives in `src/core`; the GUI (`src/gui`) and CLI (`src/cli`) are thin front ends over the same `Pipeline`.

## Pipeline

```
Install resolution ─► Virtual File System ─► Plugin Scanner ─► Asset Scanner
        │                                                        │
        ▼                                                        ▼
   Database Engine ◄── Conflict Engine ◄── Dependency Engine (eligibility)
        ▲
        │        ┌───────────── Compilation Engine ──────────────┐
        └─────── │ Resolve ► Merge ► Rewrite ► Compile (allocate, │ ─► Validation ─► Export ─► Reports
                 │ FormID translation, materialise records)      │
                 └───────────────────────────────────────────────┘
```

| Stage | Module | Output |
|---|---|---|
| Scan | `vfs/GameInstall`, `vfs/VirtualFileSystem`, `engine/PluginScanner`, `assets/AssetScanner` | `Session`: plugins, load order, record index, asset index |
| Analyse | `engine/ConflictEngine`, `engine/DependencyEngine` | `ConflictReport`, record reference graph, eligibility |
| Resolve / Merge / Rewrite / Compile | `engine/CompilationEngine` (+ `MergeEngine`, `FieldModel`, `Normalizer`) | `CompiledOutput`: output plugins with materialised records |
| Validate | `engine/ValidationEngine` | `ValidationReport` (blocks export on errors) |
| Export | `engine/Exporter`, `report/ReportGenerator` | plugin files, FormID map, INI snippet, reports |

Every stage persists its results to SQLite (`db/DatabaseWriter`) so the UI is data driven. The UI queries the database, and results survive restarts.

## Identity: FormKey

A FormID in a plugin file is relative to that file's master list. `01000800` in one plugin and `02000800` in another can be the same record. The engine therefore never compares raw FormIDs. Every FormID is resolved to a **FormKey**:

```
FormKey = (origin plugin, 24-bit object id)
```

The origin is the plugin that owns the namespace: the master the index points at, or the plugin itself. Plugins are numbered in the application's own table (`PluginIndex`, 32-bit), so there is no 254/4096 limit inside the tool. Light plugins need no special case, because their file FormIDs use the same master-index scheme.

The scanner indexes every record of every active plugin as a compact `RecordInstance`: key, plugin, signature, flags, file offset and a content hash. It then sorts the index by `(FormKey, load order)`. Each run of equal keys is an **override chain** (`FormGroup`). Record bodies are loaded on demand from disk through a bounded file-handle cache, so memory scales with record count, not plugin size.

## Record catalogue

`resources/record_catalogue.csv` lists every Fallout 4 record type: the xEdit Fallout 4 record list plus the eight placed projectile reference types from xEdit's `wbDefinitionsFO4.pas`. It is embedded at build time (`cmake/EmbedText.cmake`) and read by `esp/RecordCatalogue`. Per type it holds:

- **Name** and **Category** (display grouping only);
- **Placement:** header, top-level group, cell, cell child or dialogue topic child;
- **Strategy:**
  - *Specialised*: compiled, fields merged;
  - *Winner*: compiled, the last version of each chain taken whole: `MergeEngine` with that entry forced, never in the patch, and nothing written when a retained plugin wins;
  - *Candidate*: layout described and covered by the definition check, not compiled;
  - *Preserve*: never written; its plugin stays as it is;
- **Group Order:** the top-level group order of a written plugin (xEdit's `AddGroupOrder`), used by `PluginWriter`;
- **Allocation Order:** how the compiler groups types across outputs;
- **Notes.**

A type compiles only when the catalogue says *Specialised* or *Winner* **and** `RecordDefinitions` has a layout for it (`RecordDef::layout`: every subrecord that can hold a FormID is described). Setting *Preserve* turns a type off without touching code. Any other strategy without a layout does nothing and is reported (`strategyWithoutLayout`, checked by a test). The definition check covers every type with a layout and gives each *Candidate* a verdict: confirmed only with no size problems, no FormID-like values outside the described fields, and at least 99% of its FormIDs resolving. Promotion from *Candidate* to *Winner* is a catalogue change made after such a result. Signatures missing from the catalogue are reported as unknown record types: such a plugin is not compiled and its reason says it may be for another game or damaged. Asset path subrecords (`AssetRole`: mesh, texture, material, sound, icon) are part of the field definitions.

## Writing plugins: nested groups

`esp/PluginWriter` writes the TES4 header and one top-level group per signature, in the catalogue's group order. Each record is added with a `Placement` (`esp/GroupLayout`): top-level, interior cell, worldspace cell, cell child (persistent or temporary) or topic child. The writer builds the nested groups as xEdit writes them:

```text
CELL group -> interior block (last decimal digit of the object ID) -> sub-block (second-to-last) -> CELL, cell children
WRLD group -> WRLD, world children -> persistent CELL and its children,
                                      exterior block (floor(sub-block / 4)) -> sub-block (floor(grid / 8)) -> CELL, cell children
cell children -> persistent (8), temporary (9)          DIAL group -> DIAL, topic children (INFO, in the order added)
QUST group -> QUST, quest children (10; Fallout 4: the quest's DIAL with its topic children, DLBR, SCEN)
```

A worldspace's persistent cell, and any worldspace cell without a grid position, sits directly in the worldspace's children group. Empty groups are not written.

Exterior labels hold Y in the low word and X in the high word. Inside a group, records are ordered ROAD/LAND, then CELL/PGRD/NAVM, then the rest, by FormID; groups follow records, and blocks are ordered by X then Y. A record whose cell, worldspace or topic is not in the plugin, an exterior cell without a grid position, or a cell-child type placed at the top level stops the build. `RecordLocation` reports each record's placement when reading, so a plugin can be rebuilt exactly. `esp/LayoutCheck` rebuilds a plugin and compares records, placements and groups; the definition check runs it on every active plugin with cells, worldspaces or topics (`ValidationEngine::checkGroupLayouts`), and world Candidates count as confirmed only when it finds no difference.

### World overrides (stage W2)

- **Placement in the session.** `RecordInstance` keeps each record's placement and parent (as stored in its plugin; also in the plugin-index cache).
- **New and overridden world records.** CELL, WRLD, LAND and the placed reference types compile as overrides (W2), new references in existing cells (W3) and new cells and worldspaces (W4), all with new FormIDs when new. `CatalogueEntry::writable()` lets cells, worldspaces and cell children compile; dialogue never does.
- **New cells.** A new cell with PCMB, VISI, XCRI or XPRI, or whose RVIS names a new cell, is an error ("Precombined Cell") that isolates its plugin; so are two emitted exterior cells at one grid of one worldspace. An output with a new CELL or WRLD is never light.
- **Precombines and previs.** A new reference listed in an emitted cell's XCRI or XPRI is an error ("Precombined Reference") that isolates its plugin.
- **Emitted records keep the chosen version's placement** (`EmittedRecord::placement`, `parent`). After merging, the compiler closes over parents: a cell or worldspace no compiled plugin provides is copied from the last instance in the load order (`container`), which is exactly what the game loads, so the output changes nothing about it. A parent defined by a compiled plugin is an error ("World Layout").
- **World outputs.** World records go to the highest output in use, so anything they reference comes before, in clusters that are never split (an interior cell and its contents, or a worldspace and all its cells), so a reference always shares its plugin with its cell. A cluster whose masters do not fit moves to the next output; one that fits nowhere is an error that isolates its plugins. After the dependency constraint, a cluster takes the highest output any member needs (a reference linking to a new reference in a later output), until nothing moves. Patches never hold world records.
- **Writing.** `OutputPlugin::placements` (parallel to `built`) is passed to `PluginWriter`. Materialising checks each placed record's parent is in the same output; `validateWrittenFiles` checks every written record's placement against the plan.

## Record definitions and the FormID decoder

Rewriting references requires knowing exactly which bytes are FormIDs. `esp/RecordDefinitions.cpp` describes every Fallout 4 record type for the 1.10.163 runtime profile (layouts from xEdit, confirmed against real load orders; `resources/record_catalogue.csv` lists each with its strategy):

- simple kinds: `FormId`, `FormIdArray`, `Struct` (FormIDs at offsets), `StructArray`;
- strings: `ZString`, and `LString`/`DLString`/`ILString` (localised);
- structured decoders (`esp/FieldDecoder.cpp`) for **VMAD** script properties (objects, arrays, structs), **CTDA** conditions (global comparison values, parameters of known functions, run-on references), **OBTS** object templates, **OMOD DATA**, **PERK** effect data (context-dependent on the preceding `PRKE`/`EPFT`), and **FACT PLVD**;
- **regions**: runs of subrecords compared and merged as a unit (model data, conditions, effects, object templates, armature lists, perk effects, message buttons).

Every structured decoder checks that the layout consumes exactly the subrecord's size. If it doesn't, the subrecord is reported and treated as **undescribed**: it is copied verbatim and scanned heuristically, never trusted. Undescribed bytes are scanned for 4-byte values that resolve to existing records ("soft references"). Soft references are used for comparison and validation. A soft reference to a compiled record is a validation **error**, because the bytes could not be rewritten safely. A soft reference to a retained record is an error too when the output's master list would give its master index a different plugin, because the copied bytes would silently name the wrong record. Leaving a subrecord undescribed is therefore always safe: the worst case is a blocked export, never a broken plugin.

### Self-validation against real data

The Validation Engine counts, per `(record type, subrecord)`, how many decoded FormIDs resolve to an existing record. If fewer than 80 % resolve, the definition is reported as suspect. A wrong offset therefore shows up as a warning against your actual load order instead of silently damaging data.

`ValidationEngine::checkDefinitions` (Validation → Check Record Definitions, `fo4mx check-definitions`) runs the same measurement over every record of every supported type in the load order, compiled or not, with the base game as the reference. It also reports unexpected sizes and undescribed subrecords that keep looking like FormIDs, which means a field the definitions should describe.

### Eligibility blockers

`DependencyEngine` records, for every unsupported record type, how many plugins contain it, how many it alone blocks, and how many would become eligible if it were supported. That last number re-runs the full eligibility rule, including the rule that plugins staying in the load order keep their masters. The Plugins page shows it as **Blocking Types**, and it decides which record types to support next.

## Normalisation and the field model

`engine/Normalizer` turns a record instance into a load-order-independent form:

1. decode the layout;
2. replace every described FormID with its FormKey (bytes zeroed, keys kept beside them);
3. resolve localised strings through the plugin's `.STRINGS`/`.DLSTRINGS`/`.ILSTRINGS` (read through the VFS, so string tables inside BA2s work; in the game's `sLanguage`, English for a table the plugin lacks in it; their hash is part of the cache key), turning them into inline text. Output plugins are therefore not localised and need no string tables.

`engine/FieldModel` splits the normalised record into **fields**, the unit of comparison and merging:

| Shape | Examples | Merge semantics |
|---|---|---|
| Scalar | `FULL`, `DNAM`, `DATA` | last plugin that changed it wins |
| Region | Model, Conditions, Effects, Object Template | atomic, last changer wins |
| Packed array | `KWDA`, `APPR`, `FVPA`, `CVPA`, `DAMA` | Set or Keyed list merge |
| Repeated list | `LNAM` (FLST), `LVLO`+`COED` (LVLI), `XNAM` (FACT) | Set / Multiset / Keyed list merge |
| Record flags | header flags | scalar |

Count subrecords (`KSIZ`, `LLCT`) are dropped during splitting and regenerated from the merged list, so counts always match.

## Conflict classification

For each override chain, `MergeEngine::merge` compares every plugin's fields with the version it was made against, as xEdit does: the last earlier override among the plugin's own (direct or indirect) masters, or the defining record (the base) when there is none (`Session::overrideParents`). So a patch that removes or reverts its master's edit counts as a change, and a plugin that only repeats its master's edit does not. A later plugin made against an earlier one's version supersedes it instead of conflicting with it.

- **Type 1, Simple Override**: at most one plugin changed anything, and it is the winner.
- **Type 2, Compatible Merge**: several plugins changed different fields (or lists), or the winner silently reverts someone else's edit. Last-plugin-wins loses edits here; merging recovers them.
- **Type 3, Hard Conflict**: two plugins, neither made against the other, changed the same scalar field to different values (or the same keyed list entry).
- **Conflict (Not Merged)**, record types without a layout (not compilable): classified record by record, never merged. An override changed the record when its bytes differ from the version it was made against (and, with field comparison on, the generic comparison does not find them identical: master order and compression change the bytes). The chain is a conflict when a changer's version differs from the winner's and the winner was not made against it; otherwise it is a Simple Override. Field differences, if shown, come from `MergeEngine` with merging off, so the last column is the winner's value.
- **Critical** severity: the winner deletes a record the base did not delete.

Chains whose overrides are all byte-identical to the base are reported as ITMs, not conflicts; with field analysis, an override identical to its own masters' version is an ITM. Every field carries per-plugin cell status (Base, Same, Winning, Merged, Replaced) and the compiled result. The Conflict Centre renders exactly this.

### Change provenance

`traceProvenance` (`engine/Provenance`) runs on the same chain and parent versions. It follows each change through to the winner (`docs/COMPATIBILITY_PATCH_RESEARCH.md`, milestone 1). Each version's changes are what it differs from its parent version: A struct field whose value layer is xEdit's complete layout is traced member by member (phase 10), so changes to different members are separate changes.
- **Whole fields:** set, added or removed.
- **List elements:** added, removed, or changed under the same key. Elements are matched by identity, not position: keyed lists by key, others by value with a repeat number (A, A is A#0, A#1, as xEdit numbers leveled list entries).
- **Order:** only for lists whose order is data (FLST). Lists xEdit sorts (keywords, attach slots, components, leveled entries, factions, perks) have no order change.

Each change ends in one of five states, judged against the winner:
- **Survives:** the winner holds it.
- **Replaced:** a version made against the change's plugin holds another value.
- **Reverted:** a version made against the change's plugin holds the earlier value again.
- **Removed later:** a version made against the change's plugin no longer contains the element.
- **Omitted later:** the winner was not made with the change's plugin as a master, so it never had the change.

The trace also records:
- the later versions that kept a change;
- the first version on the winner's line without it;
- versions not made against each other that changed the same value differently (competing);
- the same element added by unrelated versions (duplicate);
- fields with undescribed bytes (not understood).

A separate layer, `classifyChange` (`engine/Compatibility`), judges each change: Green (a documented low-risk rule, every check passed), Yellow (review), Red (never carried automatically) or Unknown (no rule). It also lists the masters a patch carrying the change would need. The rules are in `docs/COMPATIBILITY_PATCH_RESEARCH.md`, phase 6. Detection only: nothing is merged or written from either layer, and no intent is claimed. On top, `buildPatchPlan` (`engine/PatchPlan`) turns the classified lost changes into a reviewable plan, built in `Pipeline::analyse`:
- **Defaults:** Green carried, Yellow waiting, Red/Unknown never carried.
- **The user's saved choices** (`PlanDecisions`, JSON next to the database, keyed by stable record and change ids).
- **Pre-write validation:** contradicting carried changes, and the master limit.

Shown in the Conflict Report and the CLI's `plan` command.

With `applyPatchPlan` on, the compiler writes the plan. Records the plan marks Ready become candidates: patch candidates when only plugins that stay hold them, ordinary ones otherwise. Their fields are the winner's plus the planned changes:
- the chain is traced again;
- changes are matched by `tracedChangeId`;
- `applyChanges` applies them and checks they are held;
- a record whose plan no longer matches falls back to its normal result with a Warning.

The written-content check then verifies the exported files against these fields. Conflict entries carry the trace (`TracedChange`), and it is kept in the build cache. The Conflict Report has a "Changes not in the winning version" table, and the JSON report a `changes` list per conflict.

## Cleaning report

`engine/CleaningEngine` runs after conflict and dependency analysis and adds findings to the dependency report (marked `cleaning`, stored with `DependencyIssues.cleaning = 1`):

- **ITMs** come from the conflict analysis: overrides identical to the version they were made against (`ConflictReport::itms`). An ITM that is the winner of a chain other plugins changed *undoes changes* (Warning); the rest are summarised per plugin (Info).
- **Deleted overrides** (the master's version is not deleted) are classified by the catalogue as Deleted Reference (Placed References category), Deleted Navmesh (`NAVM`) or Deleted Record.
- **Injected records**: the first version of a record is not in the plugin its FormID names.
- **Circular leveled lists**: strongly connected components (Tarjan) of the `LVLO` references between winning `LVLI`/`LVLN` records (`Session::recordEdges`). `LVSP` is not described yet, so it is not checked.

Findings in official files (base game, DLC, Creation Club) are Info. Likely causes come from `diagnosis::forCleaning`. The app never edits a plugin.

## Eligibility

A plugin is compiled only if disabling it and loading the outputs reproduces it exactly (`DependencyEngine::evaluateEligibility`):

1. active, readable, no missing masters;
2. not base game / DLC / Creation Club / user-excluded;
3. every record is a compilable type (not a *Candidate*), and every field of it is decoded;
4. every reference to it by file name (scripts, F4SE/MCM and tool configs, plugin INIs, plugin-named folders) is classified by `ReferenceScanner`: Safe (carried: FaceGen, voices, archives, INIs), Rewritable (Auto-Merger), or a reason to stay (Compatibility Required, Unsafe, Unknown); the most restrictive one decides;
5. new quests, dialogue and NPCs only with their switch on, and only plugins the user chose when compiling chosen ones;
6. **propagation**: any plugin that stays in the load order keeps all its masters in the load order too (iterated to a fixed point), unless it provably uses none of a master's records (placeholders, MO2 only).

## Compilation

### Resolve

For every FormKey with at least one instance in a compiled plugin:

- **Origin compiled** (a new record from a compiled plugin): always emitted with a new FormID. Every record of a compiled plugin must be accounted for, and the validator checks this.
- **Origin retained** (an override of a base-game or retained record): emitted as an override that keeps its FormID. If a retained plugin wins the chain, the record is emitted only when merging produces something different from that winner. Outputs load last, so an emitted override becomes the final state.

### Merge

The chain (all instances, retained and compiled, in load order) goes through `MergeEngine::merge`:

- scalar and region fields: the last plugin that changed the field wins;
- lists: start from the base items, then replay every changer's additions and removals in load order (sets ignore duplicates; multisets keep them for leveled lists; keyed lists merge per key and report contested keys);
- leveled item and NPC lists past the game's 255 entries: split into sub-lists when written (`LeveledLists.hpp`; see *Long leveled lists* in `RECORD_HANDLING_AUDIT.md`);
- user resolutions (the Conflict Centre "Force" option) replace the merge with one plugin's record verbatim;
- *Merge compatible edits* off: last plugin wins.

### Rewrite: dependency graph and allocation

References from each emitted record to other **new** records form a graph. Tarjan's algorithm groups records into strongly connected components (mutual references must share a plugin) in dependency order. Allocation then assigns each component to an output:

- **Strategy A, by record type**: keywords, messages and factions first; ammunition, misc items and mods; weapons and armour; consumables and books; spells and perks; leveled lists and form lists; constructible objects last. Output slots are shared between types in proportion to their size.
- **Strategy B, balanced**: walk components in dependency order and fill outputs to an even size, with a minimum fill so small load orders use few plugins.
- **Strategy C, user defined**: `PATTERN=N` rules match a signature or plugin name; everything else is balanced.

Then one constraint is enforced in dependency order: **a record may only live in an output at or after every output it references**. Output plugins can only reference their masters, and masters must load first. This makes the output master graph acyclic by construction. When a previous `Multiplexer_FormMap.tsv` exists, each record prefers its previous output and object id. A move forced by new dependencies is reported as a FormID-stability warning.

An object ID an earlier build gave out is not given to another record, because a save can still name it. The map carries the ones not in use as `#kept` lines (and the sub-lists of leveled lists as `#sublist` lines); every other reader skips them as comments. In each output, records of the previous build take their IDs first, then records that return take theirs, then new ones take IDs never used before. Only a light output with none of those left reuses old ones, with a *FormID Stability* info line.

### FormID translation and materialisation

Each output gets:

- object ids from `0x800` (reusing previous ids where possible; `0x800–0xFFF` when ESL-flagged);
- a master list: the base game ESMs first (keeping master index 00 = `Fallout4.esm`, which also keeps undescribed vanilla references valid), then every retained plugin it references, in load order, then the earlier outputs it references.

`CompiledOutput::translate(FormKey, output)` produces the raw FormID for any key in any output's context. Records are rebuilt from the merged fields (`joinFields`), with every described FormID written through `translate`, and stored uncompressed. Undescribed bytes (`NormSub::opaque`, with the plugin whose master list they use, `NormSub::origin`) are written exactly as their source wrote them; values in them that look like FormIDs (`softRefs`) are diagnostics only and are never rewritten. Validation proves each undescribed span safe to move (every 4-byte window at any offset is zero, or its load order index names the same non-compiled plugin in the source's and the output's master lists) or reports an *Undescribed Data* error, which keeps the record's plugin out.

## Validation

Pre-export checks (each counted as a check):

| Check | What it proves |
|---|---|
| Orphaned Records | every record from a compiled plugin was emitted (or intentionally dropped as deleted) |
| Missing Masters | outputs only depend on plugins that stay active, and need ≤ 254 masters |
| Circular Dependencies | outputs only reference earlier, non-empty outputs |
| Duplicate IDs | no FormID is used twice; no override is emitted twice |
| Broken FormIDs | header and reference FormIDs use valid master indices; light ranges respected |
| Missing References | every reference can be expressed and targets an existing record; soft references to compiled records are errors |
| Record Decoding | issues from decoders (unexpected sizes, unparsed script data, missing strings) |
| Definitions | per-field resolution rate against the real load order |

Post-export, every written plugin is re-read: the master list must match the plan, every record must parse, and the record set must match. Errors block export, and the GUI disables it.

## Assets

`AssetScanner` replicates engine priority:

1. archives from the INI lists (`sResourceIndexFileList`, `sResourceStartUpArchiveList`, `SResourceArchiveList`, `SResourceArchiveList2`), defaulting to the 1.10.163 values;
2. per active plugin in load order: `<name> - Main.ba2`, `<name> - Textures.ba2`, `<name> - Voices_<lang>.ba2` (`<lang>` is the game's `sLanguage`; `Voices_en` when the plugin has no archive in it);
3. loose files, which override all archives, by mod priority (the MO2 overwrite folder highest).

Every source of every path is recorded, so the Asset Conflict Viewer shows the winner, the reason and every alternative.

## Medium plugins

`markMediumPlugins` (`engine/MediumPlugins.hpp`, called by `PluginScanner` once the load order is known) finds `MediumMasters.dll` in the virtual Data folder and sets `PluginInfo::medium` for the plugins it makes medium: header flags `& 0x600 == 0x400`, not an `.esl`, next object ID up to `010000`, the first 256, on game 1.10.163. Everything else treats `medium` as a third size: `SlotUsage` (253 full plugins beside them), `Session::loadOrderFormId` (`FDxxyyyy`), `RuntimeLoadOrder` for logs (the DLL's own `MediumMasters.log` first, since F4SE's list does not have them), and the plugin kinds *Medium ESP* and *Medium ESM*. Plugins with the flag that load as full ones are in `Session::mediumAsFull` with the reason. Without the DLL none of this applies. The outputs never have the flag.

## Filename references

```text
ReferenceScanner ──> detectors ──> PluginReference ──> classifier ──> ReferenceDecision ──> AutoMerger::plan ──> check ──> AutoMerger::relink
 (AssetScanner      PEX uses,       (kind, use,         (one table:     (most restrictive      (exact edits at      (rescan,      (transaction,
  step 4)           PSC, config     location, exact      fact -> class    class per plugin;      recorded offsets)    fail closed)  manifest)
                    lines, DLL,     offsets)             and reason)      DependencyEngine)
                    folders, names
```

- `engine/ReferenceScanner` finds every place an active plugin's file name appears (scripts, Papyrus sources, F4SE/MCM configs, F4SE DLLs, folder and file names; loose files and archives) and records **facts**: a `GetFormFromFile` call with a constant FormID, a comment line, a `Plugin|FormID` pair, a DLL string, an engine folder. One table (`rule()`) turns each fact into a `ReferenceKind`, a `ReferenceClass` (Safe, Rewritable, Compatibility Required, Unsafe, Unknown) and a reason; nothing else decides.
- `papyrus/Pex` walks the whole script and records every use of every string constant with its context (the `GetFormFromFile` file argument and its FormID, an `IsPluginInstalled` argument, other call arguments, assignments, comparisons, concatenations, defaults).
- `DependencyEngine` groups references per plugin (`ReferenceScanner::decide`): only Safe is eligible; Rewritable is eligible when the Auto-Merger is on; anything else keeps the plugin. The count never decides.
- `AutoMerger::plan` runs inside the compile isolation loop: it rewrites exactly the Rewritable references of compiled plugins, checks the copy (rescan, expected changes, protected references, identical bytes elsewhere) and returns plugins to keep out on failure, so the loop compiles again without them. `AutoMerger::relink` writes the planned copies at export as one transaction with `Multiplexer_Relinked.tsv` (old and new values, checksums). `Session::relinkedCopies` keeps the scanner from reading those copies as originals.

## Mod managers

- **Mod Organizer 2**: `ModOrganizer.ini` (`gamePath`, `selected_profile`, `base_directory`, `mod_directory`, `profiles_directory`, `overwrite_directory`, `%BASE_DIR%`), `modlist.txt` (highest priority first; `+` enabled, `-` disabled, `*` unmanaged, separators skipped), `plugins.txt`/`loadorder.txt`, and profile-local INIs when `LocalSettings=true`. The VFS layers Data, then enabled mods by priority, then overwrite, as USVFS presents them to the game.
- **Vortex**: deploys into Data, so the Data folder is the truth; `vortex.deployment.json` attributes files to mods.
- **Standalone**: Data plus `%LOCALAPPDATA%\Fallout4\plugins.txt`.

A ghosted plugin (`<name>.ghost` in Data) is discovered as `<name>` with `PluginInfo::ghosted`, never active in the game; when the last build compiled it, it is reactivated as a source like a disabled one. When both the plain file and the ghost exist, the plain file wins.

### Export lifecycle

Every export writes into a folder of its own (`engine/OutputRuns.hpp`). `output::locate` turns the
Output folder setting into a root (Package layout; a folder named `Data` means its parent, the earlier
package setting), Mod Organizer 2's mods folder (ModFolder: each export is a mod) or the game's Data
folder (GameData: written in place as before). `Pipeline::exportOutputs` calls `output::beginRun`
(creates `Multiplexer Output DDMMYY HHMMSS.tmp`, never an existing name, with a `Multiplexer_Run.txt`
marker), writes everything into it (plugins, relinked copies, zip, recorder, instructions, reports),
then `output::finishRun` renames it to its final name (a new name if that exists; retried briefly for
virus scanners) and `output::setLatest` writes `Multiplexer Latest.txt` atomically. Paths in the
`ExportResult` are rebased onto the final folder before anything records them (`exported_`, the
database's build snapshot). A failure at any step leaves the `.tmp` folder (with the build-failed note)
and does not change `exported_` or the pointer. `output::latestRun` reads the pointer and falls back to
the newest finished export by the date in its name. `Pipeline::previousBuildDirectory` gives the scan
and the compiler the latest export's Data folder (FormID map, copy lists), else the single folder of
earlier versions (read only); the compiler's checks use `pendingOutputDirectory`, which never exists.
Apply to Game never writes into an export: the record of archives added to the INI lives in the root
(`ExportResult::outputRoot`). `output::cleanupRuns` (CLI `clean-outputs`) is separate from exporting:
it only touches folders named like an export that hold the marker, renames each before deleting it
(skipping one in use) and never removes the latest.

### After compilation

Everything that changes the user's setup after an export goes through `FileTransaction` (`util/FileTransaction.hpp`): a plan of writes, renames and copies that is checked before anything changes (sources present, destinations free), then applied in order with a backup of each replaced file (`uniqueBackupPath`: `.multiplexer-backup-<stamp>`, then `-2`, `-3`, … never overwriting) and atomic writes (temporary file, then rename). A failure undoes the completed steps in reverse order; `rollback()` undoes a whole applied transaction. **Apply to Game** builds one transaction from `Exporter::planProfile` (MO2) and `Exporter::planArchiveIni`.

`PostCompilation` (`engine/PostCompilation.hpp`) plans **Apply to Game**: `check()` works out the load order after switching over (full and light plugin counts against 254 / 4,096, outputs installed in `Data` for installs without MO2, compiled plugins still enabled in `plugins.txt`) and lists blockers; `planApply()` plans nothing when there is one, otherwise the load order (MO2 profile, or `plugins.txt` for a Standalone install; never Vortex's), the archive INI, `Multiplexer_Instructions.txt` and, when asked, ghosting. `ghostChecks()` gives every compiled plugin a verdict (compiled successfully, in `Data`, unchanged since the scan, not a master of a plugin that stays or of an output, no existing `.ghost`, not Vortex-deployed, never under MO2).

`ApplyOptions` adds the mod manager's part: `zipTo` copies the package (Vortex downloads folder; `vortex::uniqueName` for Keep Both, `replaceZip` backs the old one up), planned even when switching over is blocked because installing the package is what unblocks it; `managerRunning` (from `platform::isProcessRunning("Vortex.exe")`) blocks rewriting `plugins.txt` under Vortex, which otherwise is switched like a Standalone install once the outputs are deployed (Vortex reads `plugins.txt` back when it starts). `vortex::checkDownloadsFolder` validates the stored folder (exists, writable, named `fallout4`).

Mod Organizer 2 (`engine/Mo2Support.hpp`): `outputsNotVisible` reads the profile's `modlist.txt` fresh and looks for each output in overwrite, the enabled mods by priority and `Data` (the first copy found must be identical); `check()` takes a mod to treat as enabled because `ApplyOptions::enableOutputMod` (the output folder is a folder in the mods folder, `outputModName`) enables it in the same transaction through `planEnableMod`, which keeps every other line. `managerRunning` (`ModOrganizer.exe`) blocks every profile change; the zip copy to `ResolvedInstall::downloadsPath` (`download_directory`) does not. `ownership` lists which mod provides each compiled plugin; mods are never disabled. `findMo2Instances` lists global instances for the user to choose from.

`Exporter::writePackageZip` always writes `Multiplexer Output.zip`: for a hand-picked output folder not named `Data` (notes and reports live in the same folder) it skips the notes, `Multiplexer Reports\`, `Diagnostic Recorder\` and any zip.

`CompilationResult` (`engine/CompilationResult.hpp`) is the build as later steps see it: success, the output plugins, package, zip and disable list, and every in-scope plugin in exactly one list (included, excluded by decision, failed/kept out automatically) plus the inactive ones (skipped). `compiledSuccessfully(name)` is the test every step that touches a source plugin must pass.

The implicit plugins (Fallout4.esm, the DLC masters and `Fallout4.ccc` entries) load first, then masters, then everything else, each group in recorded order.

## Asset layer and traceability

The compiler never writes assets. Generated plugins are record containers. Every path a compiled record holds (`MODL`, `MOD2`/`MOD4`, `ICON`, ammunition casing models, …) is copied verbatim, so the game resolves it through its normal priority rules at runtime: loose files, then archives in load order.

Disabling a compiled plugin has one runtime consequence: the engine no longer auto-loads archives named after it. `Multiplexer_Archives.ini` registers exactly those archives, in place, through `SResourceArchiveList2`.

`engine/AssetTracer` resolves, for every emitted record:

1. the direct asset paths (meshes under `meshes\`, icons under `textures\`);
2. the materials a mesh names (NIF string table → `.bgsm`/`.bgem`);
3. the textures each material names.

Each path is resolved through the asset index to the winning mod, loose file or archive, the plugin that owns that archive, and the physical file. Assets served by an archive of a compiled plugin are flagged as depending on the archive registration. Direct references that no installed mod provides are validation warnings. Results go to the `RecordAssets` table and the Compilation page's traceability panel.

## Change detection

`engine/ChangeDetector` fingerprints the mod space into an `InstallSnapshot`:

| Item | Fingerprint |
|---|---|
| Mods (MO2 mods, Vortex mods, Data) | enabled, priority, file count, bytes, order-independent hash of every file's path, size and date (plugins excluded: they have their own hash) |
| Plugins | size, date, full-content hash, active flag, load order index, record types |
| Archives | size, date, sampled content hash (first and last 64 KiB) |
| Load order | active plugins in order |
| Build | compiled plugins, participating plugins, output folder, output plugin hashes, settings hash (options, rules, exclusions, user resolutions by name) |

A **scan** snapshot is stored after every scan, and a **build** snapshot after every successful export. `checkForChanges` takes a quick snapshot (install resolution, virtual Data walk, plugin headers, content hashes only for files whose size or date changed) and compares it with the build:

- **Requires Rebuild**: active plugin added, removed, updated, enabled, disabled or moved; archive of a compiled plugin added or removed; settings changed; generated plugin missing or modified.
- **Changes Detected**: only the asset layer changed.
- **Up To Date**: nothing changed.

The report lists every change, the record types the changed plugins contain (affected) and the compiled types they do not touch (unaffected). The GUI runs this check on startup.

## Build cache and incremental recompilation

`engine/BuildCache` is a separate SQLite file next to the results database. Every entry is keyed by content, so invalidation is automatic:

| Cached work | Key | Effect |
|---|---|---|
| Plugin record index | path + size + date + sampled hash | unchanged plugins are not read or parsed |
| Conflict analysis | override-chain signature (each instance's plugin, master list and record bytes hash) + options | unchanged chains are not re-normalised or re-diffed |
| Record references | winning instance signature | dependency graph built without decoding unchanged records |
| Merge result | chain signature + merge options + forced winner | unchanged chains are not re-merged |

Cached values store FormKeys by plugin **name**, so they survive load order changes and new plugin numbering. Conflict cell text stores form references as tokens, rendered against the current load order (so labels show current FormIDs). Allocation, FormID translation and validation always run in full: they are fast, and they guarantee a consistent output. The exporter compares each output image with the file on disk and leaves identical files untouched. It removes generated plugins that the new build no longer produces.

### Component versions: what survives an app update

The keys above cover the inputs (files, records, masters, load order, options, record definitions). They do
not cover the code that computed the result, so each component also has a **version**, stored in the cache's
`Info` table (`component:<table>`) and checked when the cache opens (`engine/CacheVersions`):

| Component (table) | Its version changes when |
|---|---|
| Plugin index (`PluginIndex`) | `engine/PluginScanner`, or anything all components share, changes |
| References (`edges`) | `engine/DependencyEngine`, `Normalizer` or `FieldModel` changes, or anything shared |
| Conflicts (`conflicts`) | `engine/ConflictEngine`, `Normalizer`, `FieldModel`, `MergeEngine`, `Compatibility` or `Provenance` changes, or anything shared |
| Merges (`merges`) | `engine/CompilationEngine` (all of it), `Normalizer`, `FieldModel` or `MergeEngine` changes, or anything shared |

Shared by all: `esp/` (reading plugins, record definitions), `util/`, `engine/Session`, `engine/BuildCache`,
`engine/CacheVersions`, `engine/ParallelFor`, `db/Database` and `resources/record_catalogue.csv`; and the
compiler (name, version, build type), zlib and SQLite versions.

A version is `f<format>-<code fingerprint>-z<zlib>-s<sqlite>`:
- **format**: a number per component in `CacheVersions.cpp`, raised when a stored layout or its meaning changes
  in a way the fingerprint would not show;
- **code fingerprint**: the SHA-256 of the component's files, computed at build time by
  `cmake/CacheFingerprint.cmake` from the lists in `cmake/CacheComponents.cmake`. Any edit to one of those files
  (a comment included) gives the component a new version. The script also **stops the build** when a listed file
  includes a project file that is neither listed nor a named boundary (headers whose code cannot change the
  result, each with its reason), so a new dependency cannot be missed silently.

Opening the cache compares each stored version with the build's: a component that differs is emptied and
stamped with the new version in **one transaction**, the others are kept. The app version plays no part: an
update that changes none of a component's files keeps it, and a rebuild that changes them invalidates it even
under the same version number. A cache written before components had versions (one `version` number) is
emptied once, whole.

**Safety.**
- A stored entry that cannot be decoded (truncated, damaged, foreign) is counted as unreadable and computed
  again; it is never reused.
- A cache file SQLite cannot open is renamed `<name>.unreadable` and created anew; the build goes on.
- Stores run in transactions (each stage's entries in one), so an interrupted run leaves either all of a
  stage's new entries or none.
- The log reports, per component: kept or emptied (and why) when the cache opens; then for each stage the
  entries reused, computed and unreadable, the time restoring took and an estimate of the time saved.

**Never cache data.** These are part of save compatibility and are kept apart from the cache:
- the FormID maps (`Multiplexer_FormMap.tsv` in each export) and the export folders themselves;
- the build manifests (`Multiplexer_Build.json`, the compiled-plugins lists, the `build` snapshot in the
  results database);
- the user's conflict resolutions (`UserResolutions`) and patch plan decisions (`patch_plan_decisions.json`).

**Always recomputed.** Allocation to outputs, FormID assignment and translation, reference rewriting,
validation and export are never cached: they depend on the whole build, and are checked in full every time.

**Scan tables.** The results database's scan rows (records, assets, references...) are written again when the
mod space, the record definitions or the **core's** code fingerprint changes (`scanTablesVersion()`: all of
`src/core`, since many parts write those rows); an update that changes only the GUI, the CLI or the docs keeps
them.

**The GUI on the first start of a new build** empties the results database's derived tables (they are shown
until the next Scan, and come from the old code) but keeps `UserResolutions` and `Snapshots`, and leaves the
build cache to the checks above. **Settings → Reset to Fresh State** still removes everything, the cache included.

**Measuring.** `tools/cache-bench.sh` times a scan, analysis and compilation (no export) with a given `fo4mx`
and prints what each component reused.

## Record access

`docs/RECORD_ACCESS.md` compares what the backend sees with xEdit. In short: `PluginFile::tree()` gives the
whole group/record tree, `decodeValues` names a record's values where the definitions describe them
(`FieldDef::values`, added by `buildValues` after the fingerprint), and `refs::referencedBy` finds every
version of every record that refers to a given one, decoding only records whose bytes contain the
target's object id.

## FormID reference

`reference/FormIdReference` reads `Fallout4_reference_editorids.bin` (Editor IDs of the base-game
masters from an independent export, see `docs/FORMID_REFERENCE.md`). The file is built into the programs
(`FO4MX_EMBED_REFERENCE`, `cmake/EmbedText.cmake`); a copy beside the program, if any, is read instead. It is
loaded whole (1.4 MB compressed,
about 5 MB in memory) only when asked, looked up by binary search on a sorted 32-bit key (plugin << 24 |
object id). `compareWithReference` walks one plugin's rows against the records the scan found defined by
that plugin; `Pipeline::checkDefinitions` adds the result as Reference Check findings. Nothing in the
scan, compiler, validation or cache depends on it.

## Technology choices

- **C++20, Qt 6 Widgets, SQLite, zlib, spdlog**, as specified.
- **CommonLibF4 is not used.** It is a library for F4SE runtime plugins (DLLs injected into the game process). The Multiplexer is an offline tool that never runs inside the game, so it reads and writes the file formats directly.
- The core has no Qt dependency and builds on Linux, so the engine is tested in CI on every push. The GUI uses Qt's SQLite driver read-only; all writes go through the core's writer.

## Runtime profiles

`RecordDefinitions::get(RuntimeProfile)` selects the field layouts. Old Gen (1.10.163) is the primary target. The Next Gen profile currently reuses the Old Gen layouts and relies on size validation and the definition self-check to catch differences. Adding a profile means describing the changed subrecords. Nothing else in the engine changes.
