# Fallout 4 Record Handling: Audit and Plan

An audit of how the application recognises, parses, analyses and merges Fallout 4 record types, and a staged plan for widening coverage without risking incorrect merges.

**Sources:**
- **The codebase**, as of commit `f3438fb`.
- **The record list from the current xEdit Fallout 4 definitions** (`resources/fallout4_xedit_record_types.csv`, 138 record types plus the `TES4` header). This is the primary reference for which record types exist.
- **The xEdit documentation** (<https://tes5edit.github.io/docs/>), as a secondary reference for conflict and cleaning concepts. Read from its source (`github.com/TES5Edit/docs`): chapters 5 (Conflict Detection and Resolution), 6 (The Method), 7 (Mod Cleaning and Error Checking), 8 (Managing Mod Files) and 13 (Scripting Functions). See [xEdit documentation check](#xedit-documentation-check).

## Summary

- **Recognition** is effectively universal already. The plugin reader indexes every record of every signature, and conflict analysis runs on every type. Nothing is ever discarded.
- **Support** is all-or-nothing per type. A type is either *compilable* (fully described: compiled, merged, patched; 61 of the 138) or not. If a plugin contains even one record of a non-compilable type, the whole plugin is kept in the load order untouched.
- **"Preserve / pass-through" is already the behaviour for unsupported types**, at plugin level: such a plugin and all its records stay exactly as they are. No unsupported record is ever written into a generated plugin, and none is merged into the patch.
- **The display overstates.** Field-level conflict analysis runs on types the app does not describe. It can label them **Compatible Merge** and show a **Compiled Result** column, as if the app knew how to merge them. For undescribed types the field comparison is generic: each repeated subrecord is matched by position, which misaligns lists. The classification can be wrong, and it never reflects real merge semantics. **Nothing incorrect is written because of this**, but it misleads.
- **Record-type knowledge is in one place (`RecordDefinitions.cpp`) for layouts**, but six other places hard-code signatures, and they drift: the group writer order, allocation ranking, asset path fields, PERK/VMAD decoder context, the scanner's editor ID extraction, and a list of names for not-yet-supported types.
- **The plugin writer only writes flat top-level groups.** Records that live in nested groups (cells, placed references, navmeshes, dialogue responses) cannot be emitted at all today. This is a structural prerequisite for any world, quest or dialogue support, independent of record layouts.

## 1. Where record recognition lives

| Layer | Location | What it does |
|---|---|---|
| Reading | `esp/PluginFile.cpp` `forEachRecord` | Walks every group and record of a plugin regardless of signature. Group nesting (`topGroup`, `depth`) is computed but the parent group is not kept. |
| Indexing | `engine/PluginScanner.cpp` `indexRecords` | Indexes **every** record: signature, flags, FormID, offset, content hash, editor ID. Counts per type (`PluginInfo::typeCounts`). |
| Definitions | `esp/RecordDefinitions.cpp` | The only catalogue: `records_` (signature → name, *compilable* flag, field layouts, regions) plus `common_` field layouts. Built in code. |
| Eligibility | `engine/DependencyEngine.cpp` `evaluateEligibility` | A plugin is eligible only if every type it contains is compilable (plus script, FaceGen/voice and master rules). |
| Names | `RecordDefinitions::recordName` | The name for display; falls back to the bare signature. |

## 2. Signatures explicitly supported today

**Compilable (61):** described, merged field by field, compiled, included in the patch, and checked by the definition check.

`WEAP ARMO AMMO OMOD COBJ KYWD LVLI FLST INGR ALCH MISC BOOK NOTE KEYM FACT PERK SPEL MESG ARMA OTFT LVLN CONT CMPO GLOB TXST MSWP INNR ENCH MGEF IPDS AORU STAT SCOL MSTT ACTI FURN DOOR LIGH TERM PROJ EXPL IPCT HAZD SNDR SOUN AVIF EQUP LSCR DMGT ZOOM AMDL ARTO EFSH MATO FLOR KSSM LCRT RFCT TRNS DFOB CLFM`

**Named only (37 in the xEdit list):** no layout. They are analysed generically and keep their plugin out.

**Unknown (40 in the xEdit list):** the app has no name for them and shows the bare signature: `AACT AECH ASTP BNDS CAMS CLMT CPTH CSTY DLBR DLVW DOBJ DUAL EYES FSTP FSTS GDRY GRAS HDPT IDLM LAYR LENS LTEX LVSP MATT MOVT MUST NAVI NOCM PLYR RELA REVB RFGP SCSN SMBN SMEN SMQN SPGD STAG TACT TREE`.

Also found:
- `PGRE`/`PHZD` are named in the app but not in the xEdit list.
- `SLGM` (a Skyrim type) is in the writer's group order.

Both are harmless, but the catalogue should be the single authority on such names.

The full per-signature table is at the end of this document.

## 3. Signatures hard-coded outside the catalogue

| Location | Hard-coded knowledge | Risk |
|---|---|---|
| `esp/PluginWriter.cpp` `topLevelOrder` | The order of top-level groups in a written plugin (~130 signatures) | Separate from the catalogue. It has `SLGM` and lacks `DIAL`, `INFO`, `NAVM`, `REFR`, `ACHR`, `LAND`, `DUAL`. |
| `engine/CompilationEngine.cpp` `typeRank` | The grouping order for allocation Strategy A (18 Phase One types) | The 43 newer types all fall into one "other" bucket. |
| `engine/AssetTracer.cpp` `rootFor` | Which subrecords hold asset paths, per record (`ARMO`/`ARMA` `MODL` are FormIDs; `TXST TX00-07`; `MSWP SNAM`; `SNDR ANAM`; `EFSH NAM7-9`; `LIGH NAM0`; `PROJ NAM1`) | Belongs in the field definitions (a field kind "asset path" with its root folder). |
| `esp/FieldDecoder.cpp` | PERK effect context (`PRKE`, `EPFT`, `PRKF`) and VMAD fragment handling by record type | Legitimate structural decoding, but keyed on signatures in code. |
| `engine/PluginScanner.cpp` `quickEditorId` | Editor IDs of **compressed** records are only read for compilable types | Compressed records of other types show no Editor ID in the UI. |
| `engine/DependencyEngine.cpp` | FaceGen and voice folder prefixes (plugin-level eligibility) | Correct as a plugin-level rule; not a record-type rule. |
| `esp/Signature.hpp` | Constants for 22 record types used by name in code | Convenience only. |

## 4. What happens when an unknown or unsupported record appears

1. **Scan:** it is indexed like any record. Nothing is skipped.
2. **Eligibility:** the plugin becomes *Ineligible* with the reason "Contains record types not yet compiled: XXXX (n)". It is listed under **Plugins → Blocking Types**.
3. **Conflict analysis:** field-level by default (`analyseAllRecordTypes = true`). Undescribed subrecords are compared as opaque values matched by position, and each is scanned for values that look like FormIDs. The result is classified Simple Override, Compatible Merge or Hard Conflict *as if* it could be merged (see the Summary).
4. **Compilation:** never written. A chain made only of plugins that stay in the load order is excluded from the patch unless its type is compilable. A plugin that stays in the load order also keeps its masters in the load order.
5. **Dependencies:** references from it are collected generically, so missing-reference findings are best-effort for undescribed types.
6. **Validation and definition check:** not applicable; it is never compiled.

Net effect: **unknown and unsupported records are preserved by preserving their whole plugin.** That is safe, but coarse: one unsupported record keeps a whole mod out (the weapon mod you tested has 33 types, 10 of them unsupported).

## 5. Merge-engine assumptions about record types

- `MergeEngine` itself is **type-agnostic**. It merges a `FieldSet`.
- **All record semantics come from `RecordDefinitions`:**
  - field kinds (FormID, struct, array, string, special decoders);
  - merge modes (Scalar, Set, Multiset, Keyed);
  - count subrecords, companions (`COED` after `LVLO`/`CNTO`) and regions (subrecords merged as a unit).
- **Undescribed subrecords** fall back to *Scalar, matched by occurrence*. For a record type that has never been described, the merge result is therefore only a mechanical guess. That is exactly the "generic merge" the brief warns against, and it is why such types are never written.
- **Special decoders** exist for VMAD (scripts and fragments), CTDA (conditions), OBTS (object templates), OMOD DATA, PERK data and entry points, and FACT vendor locations. They are shared by every type that uses those subrecords.

## 6. Integrating the xEdit-derived record list

The list becomes the **catalogue**: a data file shipped with the app (`resources/fallout4_xedit_record_types.csv`, extended with more columns), loaded once into `RecordDefinitions`.

| Column | Meaning | Who fills it |
|---|---|---|
| Signature, Name | From the xEdit list | Supplied list |
| Category | Grouping for reports (Items, Placeable objects, Magic, Audio, Visual effects, Actors, Quests & dialogue, World, Game settings, …) | Proposed by the app, reviewed by you |
| Placement | Top-level group, cell child, worldspace child, dialogue topic child, header | From the plugin format; drives the reader and writer |
| Parse support | **Raw** (bytes preserved, generic scan) or **Layout** (described fields) | From `RecordDefinitions` |
| Conflict analysis | **Record level** (identical / override / conflict only) or **Field level** (field differences shown) | Derived: Field level only with a layout |
| Merge strategy | **Specialised** (described, list/region semantics), **Winner only** (the last override is taken whole), **Preserve** (never written; its plugin stays), **Investigate** (seen in real data, no layout yet) | Set per type; never inferred |
| Evidence | Definition-check result on real load orders (FormIDs found and resolve rate), tests | Recorded per release |
| Notes | Why a type is preserved, and what blocks it | Free text |

Rules:
- A type is **recognised** when it is in the catalogue.
- A type gets **Field level** analysis only with a layout.
- A type gets a **merge strategy other than Preserve** only with a layout, a passing definition check on a real load order, and tests.
- Unknown signatures (not in the catalogue) are reported as such. They may mean a plugin for another game, or a corrupt file.

## 7. Changes needed to widen coverage safely

1. **One catalogue** loaded from the data file, replacing the names list, the writer's group order, `typeRank` and the asset path table. One source of truth.
2. **Honest conflict analysis per support level.** Types without a layout get record-level classification:
   - Identical to master *(ITM: identical to the version in the plugin's own masters)*;
   - Override (one changer);
   - Conflict (several plugins change it).

   There is no "Compatible Merge" and no "Compiled Result" for them, and the Conflict Centre says *"Not merged: this record type is preserved as is"*.
3. **Cleaning and error checks as reports** (terms as defined in xEdit docs chapter 7):
   - ITMs per plugin (the data exists);
   - deleted references (UDR candidates: deleted `REFR`/`ACHR`/`PGRE`/`PHZD`);
   - deleted navmeshes;
   - records whose FormID claims a master that does not define them (injected records, already counted per plugin).

   These are **reported** with a likely cause; the app does not clean plugins.
4. **Group-structure support** in the reader index and the writer: keep each record's parent (cell, worldspace block, dialogue topic, persistent or temporary children), and write nested groups. This is required before any placed, world or dialogue record could ever be emitted. Until then those types stay **Preserve**.
5. **Editor IDs for all types:** decompress for any type when extracting the Editor ID.
6. **Evidence-gated promotion:** a type moves from Investigate to Specialised only after:
   - its layout is written;
   - the definition check on a real load order resolves at least ~99% of its FormIDs and shows no undescribed fields that look like FormIDs;
   - an end-to-end test compiles and checks its references.

   This is the process already used for tier 1.

## Update: NPC_ overrides (stage 7a), WTHR and 44 more layouts

**Infrastructure**
- **Compile scope** (catalogue column *Scope*): `overrides` compiles only overrides of a type. A plugin that adds new records of the type keeps its plugin out, with the reason.
- **Nested groups (W1):** the plugin writer now writes cells, worldspaces and dialogue topics with their nested groups, and the definition check rebuilds the load order's own plugins to confirm it (see ARCHITECTURE, *Writing plugins: nested groups*).
- **World overrides (W2):** CELL (layout from xEdit, including the counted XCRI list), WRLD, LAND and the placed reference types compile as overrides only, with their cells and worldspaces. CELL, WRLD, REFR, ACHR, LAND, PHZD, PGRE, PMIS and PARW were confirmed by a real load order (definition check plus the group layout check on 1,366 plugins) and promoted to Winner; PBAR, PBEA, PCON and PFLA (not in that load order) stay Candidates. New references in existing cells compile since W3 (new FormIDs; not when listed in precombine or previs data), new cells, worldspaces and landscape since W4 (not with precombine or previs data, never in an ESL-flagged output). NAVM and dialogue stay out.
- **Placement guard:** only types in their own top-level group can compile; until the world stages land, the guard still applies. Anything stored inside cells, worldspaces or dialogue topics stays analysis-only, whatever the catalogue says. DIAL and WRLD are now `top with children`.
- **Arrays with a header** (`FieldDef::arrayStart`), for WRLD's large-reference list.

**New layouts.** All are transcribed from xEdit's `wbDefinitionsFO4.pas` and its shared definitions, and all start as **Candidate**: described for conflict analysis and the definition check, compiled only after a real load order confirms them. Cell, worldspace and topic children never compile.

| Group | Types | Notes |
|---|---|---|
| Stage 7a | `NPC_` | Scope `overrides`. New NPCs are tied to their plugin by FaceGen data stored under its name. On the reference load order, 154 of the 207 plugins blocked only by NPC_ contain overrides only. |
| Weather | `WTHR` | Includes its 32 cloud texture layers (`00TX`–`O0TX`). |
| Top-level | `RACE`, `LCTN`, `CSTY`, `SCEN`, `RFGP`, `VTYP`, `ECZN`, `IDLE`, `PKIN`, `MUSC`, `MUST`, `WATR`, `DLBR`, `REGN`, `RELA`, `IDLM`, `CLAS`, `CLMT`, `TACT`, `SCCO`, `FSTS`, `CAMS`, `CPTH`, `FSTP`, `MATT`, `SCSN`, `SPGD`, `BNDS`, `SMEN`, `DEBR` | |
| Never compiled (stored inside cells, worldspaces or topics) | `REFR`, `ACHR`, `PGRE`, `PHZD`, `PARW`, `PMIS`, `PBAR`, `PBEA`, `PCON`, `PFLA`, `LAND`, `INFO`, `WRLD`, `DIAL` | Analysed and checked only. |

**Position-dependent subrecords.** A subrecord whose meaning changes with its position is described by everything it can hold:
- RACE `NAM2` is an empty marker or the collar texture set.
- RACE `ZNAM` is a string there, not the common FormID.

Where size cannot tell the cases apart, the subrecord stays undescribed (scanned) and the definition check decides:
- SCEN `HTID`: actor ID array, empty marker or sound.
- Placed reference `PDTO`: topic or 4-character subtype.

**String tables** follow xEdit's localization rules:
- INFO strings come from ILSTRINGS, except `RNAM` (STRINGS).
- **Fix:** `LSCR DESC` is read from STRINGS, not DLSTRINGS. Load-screen text from localized plugins could previously come out wrong in compiled output.

**Not included:**
- `QUST`, `GMST`, `SMQN`, `SMBN`, `PACK`, `NAVM`, `NAVI`, `CELL` and the remaining types stay Preserve.
- The definition check now covers every described type, including millions of placed references, so it takes longer on large load orders. `--types` limits it.

**Reports** are also written as plain text (`.txt`).

## Promotion: 23 candidates confirmed

A definition check on a real load order confirmed all 23 candidates from stages 4 and 5:
- no size problems;
- no FormID-like values outside the described fields;
- 100% of FormIDs resolve (over 55,000 FormIDs in the 14 types that have them; the other 9 have none);
- no other definition warnings for any of the types.

Their strategy is now **Winner**: compiled, every FormID rewritten, the winning version of each chain taken whole.

| Type | Records checked |
|---|---|
| `LAYR` | 15,758 |
| `HDPT` | 5,737 |
| `ADDN` | 1,092 |
| `LTEX` | 587 |
| `IMAD` | 541 |
| `SOPM` | 515 |
| `IMGS` | 487 |
| `GRAS` | 469 |
| `ANIO` | 341 |
| `BPTD` | 294 |
| `LGTM` | 206 |
| `AACT` | 191 |
| `ASPC` | 148 |
| `MOVT` | 131 |
| `STAG` | 113 |
| `GDRY` | 101 |
| `SNCT` | 97 |
| `REVB` | 77 |
| `LENS` | 68 |
| `COLL` | 64 |
| `AECH` | 43 |
| `DOBJ` | 2 |
| `OVIS` | 1 |

On that load order about 29 more plugins become compilable directly, among them grass, god-ray and lighting mods, headlamp patches, hair mods and dismemberment patches.

Note for `HDPT`: as with every compiled record, saves and LooksMenu presets that use a compiled head part refer to its old FormID, so a new game is recommended (as for all compiled records).

## Stage 5 result: layouts by evidence (first batch)

**Evidence.** The `DependencyReport.json` of a real load order (2,302 plugins):
- 1,504 plugins are held back by record types.
- 961 of those have no other reason and at most 6 types.

Plugins those 961 would gain, by type:

| Type | Plugins where it is the only blocker | Extra plugins unlocked (after the stage 4 candidates) |
|---|---|---|
| `NPC_` | 203 | (tier 2) |
| `QUST` | 177 | (not planned) |
| `ADDN` | 8 | 8 |
| `HDPT` | 6 | 6 |
| `GMST` | 6 | 6 |
| `IMAD` | 4 | 4 |
| `WTHR` | 4 | 4 |
| `LTEX` | 2 | 2 |
| `BPTD`, `IMGS` | 1 each | 1 each |

- The stage 4 candidates alone unlock 4 more.
- Every remaining base-object type together adds about 35.
- The large lever is `NPC_` overrides and `QUST`: tier 2 and *Not planned*.

**Batch (Candidate, from xEdit's `wbDefinitionsFO4.pas`):**

| Type | Notes |
|---|---|
| `ADDN` Addon Node | |
| `HDPT` Head Part | |
| `IMAD` Image Space Adapter | Its indexed subrecords have binary signatures (`\x00IAD`–`\x14IAD`, `@IAD`–`TIAD`), confirmed in xEdit's `wbDefinitionsSignatures.pas`. `YNAM` is an interpolator there, not the common FormID. |
| `LTEX` Landscape Texture | |
| `GRAS` Grass | |
| `IMGS` Image Space | |
| `BPTD` Body Part Data | Node data has FormIDs at unaligned offsets 67, 79, 83, 87 and 91 of a 101-byte struct. |

Like stage 4, none compiles before a definition check on a real load order confirms it.

**Left out:**
- `GMST`: string settings hold localized string IDs depending on the Editor ID prefix, which the field model cannot express safely.
- `WTHR`: its layout lives in xEdit's shared multi-game definitions with per-game branches. It will be transcribed separately after this batch is confirmed.

## Stage 4 result: winner-only strategy

Done, in two parts.

**The strategy.** The catalogue's strategies are now *Specialised*, *Winner*, *Candidate* and *Preserve*.
- *Winner* types compile with every FormID rewritten, but the winning version of each chain is taken whole: no field merging, no patch records, and nothing written when a retained plugin wins.
- Their conflicts are classified record by record (Conflict Centre: **Winner only**).
- *Candidate* types have a layout and are covered by the definition check, but are not compiled.

**The evidence gate.** A candidate is confirmed only by a definition check on a real load order with:
- no size problems;
- no FormID-like values outside its described fields;
- at least 99% of its FormIDs resolving.

Promotion to *Winner* is then a one-word catalogue change.

**First candidates** (16), transcribed from xEdit's `wbDefinitionsFO4.pas`:

| Group | Types |
|---|---|
| Animation | `AACT` Action, `STAG` Animation Sound Tag Set, `ANIO` Animated Object |
| Audio | `ASPC` Acoustic Space, `SNCT` Sound Category, `SOPM` Sound Output Model, `REVB` Reverb Parameters, `AECH` Audio Effect Chain |
| Visual effects | `LGTM` Lighting Template, `GDRY` God Rays, `LENS` Lens Flare |
| Game data | `COLL` Collision Layer, `OVIS` Object Visibility Manager, `DOBJ` Default Object Manager |
| Other | `LAYR` Layer, `MOVT` Movement Type |

None compiles yet: each needs a definition check on a real load order first.

**Not included yet:**
- `PKIN`: refers to its own cell, which keeps its plugin anyway.
- `NOCM`: undecoded data.
- `BPTD`, `IMAD`, `IMGS`: large layouts, better done one at a time.
- `DEBR`: model list with per-model data.

## Stage 3 result: cleaning reports

Done. **Dependencies → Cleaning** (also in the dependency report and the CLI) lists:
- identical-to-master records (per-plugin summaries, plus each one that undoes other plugins' changes);
- deleted references, deleted navmeshes and other deleted records;
- injected records;
- circular leveled lists (`LVLI`/`LVLN`).

Each finding has a likely cause and the fix the xEdit documentation gives. Official files are informational only. Nothing is cleaned automatically. Not covered: wild edits (they need the mod's intent, ch. 7.5.5), and `LVSP` loops until `LVSP` has a layout.

## Stage 2 result: honest analysis

Done. Record types without a layout (everything not compiled) are no longer shown as merged:
- **Classification**: they are compared record by record against the version each override was made against: identical to master, Simple Override, or the new **Conflict (Not Merged)** class when the winner drops another plugin's change. They are never Compatible Merge or Hard Conflict.
- **Conflict Centre**:
  - a **Handling** column (Merged / Not merged) and a **Not Merged** filter;
  - for these records the field table's last column is **Used in Game** (the winner's version), not *Compiled Result*;
  - the generic field comparison is labelled as such;
  - the resolution selector is disabled with an explanation.
- **Reports and counts**: the HTML and JSON conflict reports, dashboard bar, CLI summary and analysis message count the new class. The HTML report has a Handling column; the JSON report has `merged` per conflict.
- **Plugins**: a **Support** column on the Plugins page and in **Export…**: *All types merged*, *Partly: N of M records not merged*, *Not merged (all records)* or *Unknown record types*.
- **Setting**: *Show field differences for record types that are not merged* (was *Field-level analysis for every record type*). It changes only what is displayed, never the classification.

Byte comparison can over-report a change (different master order or compression) but never hides one; with field comparison on, such false changes are filtered out.

## Stage 1 result: the catalogue

Done. `resources/record_catalogue.csv` (147 types: the supplied list plus `PARW`, `PBAR`, `PBEA`, `PCON`, `PFLA`, `PGRE`, `PHZD`, `PMIS`, which xEdit's `wbDefinitionsFO4.pas` defines as placed references but the supplied list omits) is now the single source for:

- record names (the xEdit names) everywhere in the app;
- the top-level group order of written plugins, now taken from xEdit's own Fallout 4 group order. The only differences from the old hard-coded list: `SLGM` (not a Fallout 4 group) is gone and `DUAL` is included. Neither is ever written, so outputs do not change;
- the allocation grouping (same 18 ranked types, so outputs do not change);
- the merge strategy, which must agree with the layouts.

Also:
- Asset path subrecords moved from `AssetTracer` into the definitions (`AssetRole`).
- The future-names list is gone.
- Editor IDs are read for compressed records of every type (only the start of the stream is inflated).
- Signatures not in the catalogue are reported as unknown record types.
- **Plugins → Blocking Types**, its export and the CLI dashboard show category and support level.
- `fo4mx record-types` prints the whole catalogue.

Still hard-coded and left for later stages: PERK/VMAD decoding context in `FieldDecoder` (structural, not a list) and the condition function table.

## xEdit documentation check

What the xEdit documentation confirms or changes in this audit.

| Concept | xEdit documentation | Effect here |
|---|---|---|
| **Override vs conflict** | An override changes a master's record and is normal. A *conflict* needs a master and at least two overrides that change different things, so the last one loaded discards the other's change (ch. 5.2). Ten plugins can override one record without a conflict if the last one carries all the changes. | Matches the existing Simple Override / Compatible Merge / Hard Conflict split. |
| **What an override changed** | The conflict algorithm (ch. 5.10) compares each override with the version in **its own masters**: the last of its masters that overrides the record ("CurrentMaster"), not the original record. List entries present only in the override are additions; entries present only in that master version are removals. | **Fixed in this change** (see below). |
| **ITM** | Identical to Master: the plugin repeats its master's version without a change (ch. 7.5.2, glossary). A record identical to its master that is also the conflict winner ("ITM but conflict winner") is not cleaned. ITMs are only meaningful with the plugin's masters loaded and nothing else (ch. 7.4.1). | ITMs are now measured against the plugin's own masters. The stage 3 report lists ITMs per plugin and never suggests removing one that wins a conflict. |
| **Deleted references (UDRs)** | Deleted references are "a significant cause of crashes". xEdit's fix is to undelete, set Initially Disabled and move to Z = -30,000 (ch. 7.5.3). | Stage 3 reports them; the app does not edit plugins, so the report names the xEdit fix. |
| **Deleted navmeshes** | Can cause crashes and cannot be fixed automatically: manual cleaning only (ch. 7.5.4). | Reported as a warning with that explanation. |
| **Wild edits** | Unintended edits; need the mod's intent to detect, so manual only (ch. 7.5.5). | Not detectable automatically. Not planned. |
| **Unresolved references** | "Very serious"; must be fixed by the mod author, not the user (ch. 7.4.13). | Matches the existing **Broken in Source** handling and likely-cause text. |
| **Official DLC errors** | "There are errors in the official DLCs. Do not attempt to correct them." (ch. 7.4.13). | Findings in base-game and DLC masters are shown as informational, never as errors. |
| **Injected records** | Only described through the scripting API (`IsInjected`, ch. 13), without a definition. | Stage 3 uses the established meaning (a new FormID claiming a master that does not define it) and labels it as such. |
| **Circular leveled lists** | Can hang or crash the game; xEdit can detect them (ch. 7.4.14). | Added to stage 3: a cycle check over `LVLI`/`LVLN` (and `LVSP` when described) entries. |
| **Merged patch** | xEdit's own merged patch is obsolete and unsupported; it merged `LVLI`, `LVLN`, `LVSP`, `CONT`, `FACT`, `RACE`, `FLST`, `NPC_` (ch. 5.9). | Our patch covers the described types among these. `RACE`, `NPC_` and `LVSP` stay tier 2. |

### Fixed: overrides are compared with their own masters' version

Until now every override was compared with the **original record** (the first definition). A plugin made with another override as its master was misread:
- A compatibility patch that **removes** an item its master added (a keyword, a leveled list entry, a form list entry) was treated as making no change for that item, so the merge put the item back.
- A plugin that deliberately **reverts** a value its master changed was treated as identical to the base, so the master's change won in the merged result.
- A plugin that only repeats its master's change was counted as a separate changer, which could report a false conflict.

Merging now follows the xEdit algorithm: each override's changes are what differs from the last earlier override among its own (direct or indirect) masters, or the original record when there is none. A later plugin made against an earlier one's version supersedes it rather than conflicting with it. Chains in which no override has another override as master merge exactly as before. The build cache format version was raised so no merge computed the old way is reused.

## Staged plan

Each stage ships separately, keeps every existing test passing, and changes no merge behaviour for the 61 supported types unless stated.

| Stage | Work | Risk | Outcome |
|---|---|---|---|
| **1. Catalogue** *(done)* | Load the xEdit list into `RecordDefinitions` with name, category, placement and support columns. Replace the names list, the writer group order, `typeRank` and the asset table with catalogue data. Report unknown signatures separately. Read Editor IDs for compressed records of every type. | Low: data and display only | Every one of the 138 types is recognised and named. Blocking Types and reports show categories. |
| **2. Honest analysis** *(done)* | Conflict classification by support level (record level without a layout). Conflict Centre and reports say "preserved, not merged" for those types. A **support level** column on the Plugins page and in exports. | Low: display and classification only | No more implied merges for types the app does not understand. |
| **0. Merge against own masters** *(done)* | See [the fix above](#fixed-overrides-are-compared-with-their-own-masters-version). | Corrects merges where patches remove or revert their master's edits | Merge results match what each plugin's author intended. |
| **3. Cleaning reports** *(done)* | ITM, UDR-candidate, deleted-navmesh, injected-record and circular leveled list findings per plugin, with likely causes (terms as in xEdit docs chapter 7). Findings in official master files are informational only. | Low: reporting only | Error-checking parity with the usual pre-merge checks. |
| **4. Winner-only strategy** *(done: strategy and 16 candidates)* | For types confirmed to be single-value records, a merge strategy that takes the winning override whole: no field merging, still compiled. Candidates must still pass the definition check and have every FormID located. | Medium: only for types with full FormID coverage | More plugins compile without field-level merge risk. |
| **5. Next layouts by evidence** *(first batch done)* | Describe further types in the order **Plugins → Blocking Types** ranks them across real load orders. Each needs a definition check on your data and tests. Likely early candidates (check against the xEdit Fallout 4 definitions, not assumed): `AACT`, `DOBJ`, `COLL`, `SNCT`, `SOPM`, `ASPC`, `REVB`, `AECH`, `ANIO`, `BPTD`, `DEBR`, `IMGS`, `IMAD`, `LGTM`, `GDRY`, `LENS`, `MOVT`, `STAG`, `NOCM`, `LAYR`, `OVIS`, `PKIN`. | Medium per type, controlled by evidence | Fewer plugins blocked by base-object types. |
| **6. Group structure** | Parent context in the index; nested-group writing; tests that round-trip cells and dialogue topics byte-for-byte. Still no compiling of these types. | Medium: core reader and writer | Foundation for any future world or quest work. |
| **7. Tier 2 (analysis first)** *(started: NPC_ overrides, RACE and CLAS as Candidates)* | `NPC_` overrides, `RACE`, `CLAS`, `PACK`, `LVSP`, … Layouts, field-level analysis and definition checks first; compiling only for overrides of existing records (no new FormIDs, no FaceGen impact), each separately justified. | High | Gated individually. |
| **Superseded** | This row once said new NPCs, quests, dialogue, scenes, cells, worldspaces, navmeshes and placed references would not be compiled. They are: quests Q1–Q3, NPCs N1–N2, dialogue D1–D3, world W1–W4, navmeshes M1–M3 (below). What still ties a plugin to its file (precombine and previs data, filename references) keeps that plugin out case by case. New quests, dialogue and NPCs have an advanced switch (20 Nov 2026). | — | — |

### What this means for the weapon mod you tested

It contains `CELL`, `REFR`, `ACHR`, `WRLD`, `QUST`, `NPC_`, `RACE`, `LCTN`, `SMQN` and `SMBN` alongside its 23 supported types.
- **Stages 1 to 3** make that visible and accurate: every type named and categorised, and its conflicts classified honestly.
- **It will still not be compilable as a whole.** It places objects in the world and adds a quest and NPCs, so it stays in the load order (Preserve).
- **Its item records are still merged** into the patch wherever other plugins conflict with them, which already works today.

## Per-signature status

Placement for types not in the writer's group order, and categories, are to be confirmed against the xEdit Fallout 4 definitions in stage 1.

| Signature | Name (xEdit list) | Today in the app | Placement |
|---|---|---|---|
| `AACT` | Action | unknown name, analysed generically, keeps its plugin out | top-level group |
| `ACHR` | Placed NPC | named, analysed generically, keeps its plugin out | cell child |
| `ACTI` | Activator | **described, compiled, merged** | top-level group |
| `ADDN` | Addon Node | named, analysed generically, keeps its plugin out | top-level group |
| `AECH` | Audio Effect Chain | unknown name, analysed generically, keeps its plugin out | top-level group |
| `ALCH` | Ingestible | **described, compiled, merged** | top-level group |
| `AMDL` | Aim Model | **described, compiled, merged** | top-level group |
| `AMMO` | Ammunition | **described, compiled, merged** | top-level group |
| `ANIO` | Animated Object | named, analysed generically, keeps its plugin out | top-level group |
| `AORU` | Attraction Rule | **described, compiled, merged** | top-level group |
| `ARMA` | Armor Addon | **described, compiled, merged** | top-level group |
| `ARMO` | Armor | **described, compiled, merged** | top-level group |
| `ARTO` | Art Object | **described, compiled, merged** | top-level group |
| `ASPC` | Acoustic Space | named, analysed generically, keeps its plugin out | top-level group |
| `ASTP` | Association Type | unknown name, analysed generically, keeps its plugin out | top-level group |
| `AVIF` | Actor Value Information | **described, compiled, merged** | top-level group |
| `BNDS` | Bendable Spline | unknown name, analysed generically, keeps its plugin out | top-level group |
| `BOOK` | Book | **described, compiled, merged** | top-level group |
| `BPTD` | Body Part Data | named, analysed generically, keeps its plugin out | top-level group |
| `CAMS` | Camera Shot | unknown name, analysed generically, keeps its plugin out | top-level group |
| `CELL` | Cell | named, analysed generically, keeps its plugin out | interior: block/sub-block groups in the CELL group; exterior: inside WRLD |
| `CLAS` | Class | named, analysed generically, keeps its plugin out | top-level group |
| `CLFM` | Color | **described, compiled, merged** | top-level group |
| `CLMT` | Climate | unknown name, analysed generically, keeps its plugin out | top-level group |
| `CMPO` | Component | **described, compiled, merged** | top-level group |
| `COBJ` | Constructible Object | **described, compiled, merged** | top-level group |
| `COLL` | Collision Layer | named, analysed generically, keeps its plugin out | top-level group |
| `CONT` | Container | **described, compiled, merged** | top-level group |
| `CPTH` | Camera Path | unknown name, analysed generically, keeps its plugin out | top-level group |
| `CSTY` | Combat Style | unknown name, analysed generically, keeps its plugin out | top-level group |
| `DEBR` | Debris | named, analysed generically, keeps its plugin out | top-level group |
| `DFOB` | Default Object | **described, compiled, merged** | top-level group |
| `DIAL` | Dialog Topic | named, analysed generically, keeps its plugin out | top-level group with a child group per topic (INFO); not in the writer's group order |
| `DLBR` | Dialog Branch | unknown name, analysed generically, keeps its plugin out | top-level group |
| `DLVW` | Dialog View | unknown name, analysed generically, keeps its plugin out | top-level group |
| `DMGT` | Damage Type | **described, compiled, merged** | top-level group |
| `DOBJ` | Default Object Manager | unknown name, analysed generically, keeps its plugin out | top-level group |
| `DOOR` | Door | **described, compiled, merged** | top-level group |
| `DUAL` | Dual Cast Data | unknown name, analysed generically, keeps its plugin out | top-level group (not in the writer's group order) |
| `ECZN` | Encounter Zone | named, analysed generically, keeps its plugin out | top-level group |
| `EFSH` | Effect Shader | **described, compiled, merged** | top-level group |
| `ENCH` | Enchantment | **described, compiled, merged** | top-level group |
| `EQUP` | Equip Type | **described, compiled, merged** | top-level group |
| `EXPL` | Explosion | **described, compiled, merged** | top-level group |
| `EYES` | Eyes | unknown name, analysed generically, keeps its plugin out | top-level group |
| `FACT` | Faction | **described, compiled, merged** | top-level group |
| `FLOR` | Flora | **described, compiled, merged** | top-level group |
| `FLST` | FormID List | **described, compiled, merged** | top-level group |
| `FSTP` | Footstep | unknown name, analysed generically, keeps its plugin out | top-level group |
| `FSTS` | Footstep Set | unknown name, analysed generically, keeps its plugin out | top-level group |
| `FURN` | Furniture | **described, compiled, merged** | top-level group |
| `GDRY` | God Rays | unknown name, analysed generically, keeps its plugin out | top-level group |
| `GLOB` | Global | **described, compiled, merged** | top-level group |
| `GMST` | Game Setting | named, analysed generically, keeps its plugin out | top-level group |
| `GRAS` | Grass | unknown name, analysed generically, keeps its plugin out | top-level group |
| `HAZD` | Hazard | **described, compiled, merged** | top-level group |
| `HDPT` | Head Part | unknown name, analysed generically, keeps its plugin out | top-level group |
| `IDLE` | Idle Animation | named, analysed generically, keeps its plugin out | top-level group |
| `IDLM` | Idle Marker | unknown name, analysed generically, keeps its plugin out | top-level group |
| `IMAD` | Image Space Adapter | named, analysed generically, keeps its plugin out | top-level group |
| `IMGS` | Image Space | named, analysed generically, keeps its plugin out | top-level group |
| `INFO` | Dialog response | named, analysed generically, keeps its plugin out | dialogue topic child |
| `INGR` | Ingredient | **described, compiled, merged** | top-level group |
| `INNR` | Instance Naming Rules | **described, compiled, merged** | top-level group |
| `IPCT` | Impact | **described, compiled, merged** | top-level group |
| `IPDS` | Impact Data Set | **described, compiled, merged** | top-level group |
| `KEYM` | Key | **described, compiled, merged** | top-level group |
| `KSSM` | Sound Keyword Mapping | **described, compiled, merged** | top-level group |
| `KYWD` | Keyword | **described, compiled, merged** | top-level group |
| `LAND` | Landscape | named, analysed generically, keeps its plugin out | cell child |
| `LAYR` | Layer | unknown name, analysed generically, keeps its plugin out | top-level group |
| `LCRT` | Location Reference Type | **described, compiled, merged** | top-level group |
| `LCTN` | Location | named, analysed generically, keeps its plugin out | top-level group |
| `LENS` | Lens Flare | unknown name, analysed generically, keeps its plugin out | top-level group |
| `LGTM` | Lighting Template | named, analysed generically, keeps its plugin out | top-level group |
| `LIGH` | Light | **described, compiled, merged** | top-level group |
| `LSCR` | Load Screen | **described, compiled, merged** | top-level group |
| `LTEX` | Landscape Texture | unknown name, analysed generically, keeps its plugin out | top-level group |
| `LVLI` | Leveled Item | **described, compiled, merged** | top-level group |
| `LVLN` | Leveled NPC | **described, compiled, merged** | top-level group |
| `LVSP` | Leveled Spell | unknown name, analysed generically, keeps its plugin out | top-level group |
| `MATO` | Material Object | **described, compiled, merged** | top-level group |
| `MATT` | Material Type | unknown name, analysed generically, keeps its plugin out | top-level group |
| `MESG` | Message | **described, compiled, merged** | top-level group |
| `MGEF` | Magic Effect | **described, compiled, merged** | top-level group |
| `MISC` | Misc. Item | **described, compiled, merged** | top-level group |
| `MOVT` | Movement Type | unknown name, analysed generically, keeps its plugin out | top-level group |
| `MSTT` | Moveable Static | **described, compiled, merged** | top-level group |
| `MSWP` | Material Swap | **described, compiled, merged** | top-level group |
| `MUSC` | Music Type | named, analysed generically, keeps its plugin out | top-level group |
| `MUST` | Music Track | unknown name, analysed generically, keeps its plugin out | top-level group |
| `NAVI` | Navmesh Info Map | unknown name, analysed generically, keeps its plugin out | top-level group |
| `NAVM` | Navmesh | named, analysed generically, keeps its plugin out | cell child |
| `NOCM` | Navmesh Obstacle Manager | unknown name, analysed generically, keeps its plugin out | top-level group |
| `NOTE` | Note | **described, compiled, merged** | top-level group |
| `NPC_` | Non-Player Character | named, analysed generically, keeps its plugin out | top-level group |
| `OMOD` | Object Modification | **described, compiled, merged** | top-level group |
| `OTFT` | Outfit | **described, compiled, merged** | top-level group |
| `OVIS` | Object Visibility Manager | named, analysed generically, keeps its plugin out | top-level group |
| `PACK` | Package | named, analysed generically, keeps its plugin out | top-level group |
| `PERK` | Perk | **described, compiled, merged** | top-level group |
| `PKIN` | Pack-In | named, analysed generically, keeps its plugin out | top-level group |
| `PLYR` | Player Reference | unknown name, analysed generically, keeps its plugin out | top-level group |
| `PROJ` | Projectile | **described, compiled, merged** | top-level group |
| `QUST` | Quest | named, analysed generically, keeps its plugin out | top-level group |
| `RACE` | Race | named, analysed generically, keeps its plugin out | top-level group |
| `REFR` | Placed Object | named, analysed generically, keeps its plugin out | cell child |
| `REGN` | Region | named, analysed generically, keeps its plugin out | top-level group |
| `RELA` | Relationship | unknown name, analysed generically, keeps its plugin out | top-level group |
| `REVB` | Reverb Parameters | unknown name, analysed generically, keeps its plugin out | top-level group |
| `RFCT` | Visual Effect | **described, compiled, merged** | top-level group |
| `RFGP` | Reference Group | unknown name, analysed generically, keeps its plugin out | top-level group |
| `SCCO` | Scene Collection | named, analysed generically, keeps its plugin out | top-level group |
| `SCEN` | Scene | named, analysed generically, keeps its plugin out | top-level group |
| `SCOL` | Static Collection | **described, compiled, merged** | top-level group |
| `SCSN` | Audio Category Snapshot | unknown name, analysed generically, keeps its plugin out | top-level group |
| `SMBN` | Story Manager Branch Node | unknown name, analysed generically, keeps its plugin out | top-level group |
| `SMEN` | Story Manager Event Node | unknown name, analysed generically, keeps its plugin out | top-level group |
| `SMQN` | Story Manager Quest Node | unknown name, analysed generically, keeps its plugin out | top-level group |
| `SNCT` | Sound Category | named, analysed generically, keeps its plugin out | top-level group |
| `SNDR` | Sound Descriptor | **described, compiled, merged** | top-level group |
| `SOPM` | Sound Output Model | named, analysed generically, keeps its plugin out | top-level group |
| `SOUN` | Sound Marker | **described, compiled, merged** | top-level group |
| `SPEL` | Spell | **described, compiled, merged** | top-level group |
| `SPGD` | Shader Particle Geometry | unknown name, analysed generically, keeps its plugin out | top-level group |
| `STAG` | Animation Sound Tag Set | unknown name, analysed generically, keeps its plugin out | top-level group |
| `STAT` | Static | **described, compiled, merged** | top-level group |
| `TACT` | Talking Activator | unknown name, analysed generically, keeps its plugin out | top-level group |
| `TERM` | Terminal | **described, compiled, merged** | top-level group |
| `TES4` | Main File Header | file header (handled by the plugin reader/writer) | file header |
| `TREE` | Tree | unknown name, analysed generically, keeps its plugin out | top-level group |
| `TRNS` | Transform | **described, compiled, merged** | top-level group |
| `TXST` | Texture Set | **described, compiled, merged** | top-level group |
| `VTYP` | Voice Type | named, analysed generically, keeps its plugin out | top-level group |
| `WATR` | Water | named, analysed generically, keeps its plugin out | top-level group |
| `WEAP` | Weapon | **described, compiled, merged** | top-level group |
| `WRLD` | Worldspace | named, analysed generically, keeps its plugin out | top-level group with child groups (cells, blocks) |
| `WTHR` | Weather | named, analysed generically, keeps its plugin out | top-level group |
| `ZOOM` | Zoom | **described, compiled, merged** | top-level group |

## Stage 7a promotion

The definition check on a real load order (build 39) confirmed 27 of the stage 7a Candidates; they are promoted to Winner:
RELA, MUSC, SPGD, RACE, IDLE, CPTH, IDLM, SMEN, REGN, SCSN, ECZN, SCCO, RFGP, FSTP, VTYP, DEBR, WATR, CLAS, BNDS, CAMS, FSTS, TACT, CLMT, MUST, MATT, CSTY, and NPC_ (overrides only: new NPCs keep their plugin, FaceGen is stored under the plugin's name).

Held back: LCTN (confirmed overall, but `RCSR` resolves only 86.4% of its FormIDs, so its layout is not trusted), WTHR (`IMSP` sizes), PKIN (98.9% resolve), SCEN, INFO and DIAL (dialogue never compiles).

## Quest stage (Q1): layouts

- **QUST** has a layout from xEdit. Stages, objectives and aliases repeat the same subrecords (each alias has its own keyword and inventory lists), and the field model merges a record's packed arrays by subrecord type, so everything from DNAM on is one region, kept in order; its FormIDs are found and rewritten by the field definitions.
- **Quest script data** (VMAD) is decoded in full: quest fragments (count, fragment script with its properties, stage fragments) and the alias section (each alias's object, its own version and format, and its scripts). Anything that does not end exactly at the end of the subrecord is scanned and reported.
- **SMQN** and **SMBN** (story manager quest and branch nodes) have layouts.
- All three are **Candidates**: checked by the definition check, not compiled until a real load order confirms them. Quests with dialogue stay with their plugin either way (dialogue is not compiled).

## Quest stage (Q2): SEQ files

- Each output gets `seq\<output>.seq` listing its start-game-enabled quests, as zEdit and xEdit build it: new quests, and overrides that make a quest start with the game when its defining plugin does not (that plugin's own SEQ covers the others). FormIDs as written in the output. An output that no longer needs one loses it at export.
- A plugin's own `seq\<plugin>.seq` is a Safe filename reference: once its quests are compiled it is no longer read.
- QUST, SMQN and SMBN stay Candidates until a definition check on a real load order confirms their layouts; with them promoted, quests without dialogue compile.

## Quest stage (Q3): promotion

The analysis's candidate check on a real load order confirmed QUST (11,474 records, 529,239 FormIDs, 99.9% resolve, script data decoded in full), SMQN (1,284 records, 99.8%) and SMBN (423 records, 100%). They are promoted to Winner. Quests with dialogue stay with their plugin (DIAL, INFO, SCEN and DLBR are not compiled).

## NPC stage (N1)

NPC_ is no longer overrides only: new NPCs compile with new FormIDs. FaceGen is found by the defining plugin's name and the NPC's FormID, so a plugin that ships FaceGen keeps its NPCs through its FaceGen folder (a Compatibility Required filename reference, loose files and archives alike); new NPCs without FaceGen look the same compiled. Relocating FaceGen to the output (N2) comes after confirming how the engine finds the face textures.

## Locations and game settings

- **LCTN** is promoted to Winner. Its overall check passed on a real load order; the 86.4% resolve rate is in `RCSR` (removed persistent references), which xEdit also reads as a plain FormID array: the failures fall at scattered offsets, so they are stale references left by the plugins, not a layout fault. They are rewritten like any other FormID or left as they are when they resolve to nothing.
- **GMST** has a layout and is a **Candidate**. Its value type follows the first letter of its Editor ID (`s` string, `f` float, `i`/`u` integer, `b` bool); a string setting holds a localized string in a localized plugin, which the Normalizer turns into inline text like any other localized field. The next analysis checks it.

## Navmesh stage (M1): layouts

- **NAVM** and **NAVI** have layouts from xEdit and are **Candidates**: checked by every analysis, not compiled.
  - NAVM `NVNM`: version, pathing cell (parent world, then the grid or, in an interior, the parent cell), vertices, triangles (21 bytes), edge links (the linked navmesh), door links (the door reference), cover, cover triangle mappings, waypoints and the navmesh grid (divisor² cells). `MNAM`: references with the triangles cut for them. `ONAM`: base objects.
  - NAVI `NVMI`: the navmesh, its edge and preferred edge links, door links, optional island data and its pathing cell. `NVPP`: precomputed paths and road markers. `NVSI`: deleted navmeshes.
  - Every one must end exactly at the end of its subrecord; anything else is reported and scanned.
- Compiling comes after the check confirms the layouts: every plugin with navmeshes overrides the single NAVI record, so the outputs need its navmesh infos combined per navmesh, not the last plugin's taken.
- The Validation Report lists the definition and group layout check right after errors, so the row limit of the text export never cuts it off.

## Navmesh stage (M1b): first check

The analysis's candidate check on a real load order (build 54):
- **GMST** confirmed (2,225 records): promoted to Winner. Game settings compile; the last plugin's value wins, as in game.
- **NAVI** confirmed (291 records, 99.9% of 2,019,040 FormIDs resolve). It stays a Candidate until navmeshes compile and its navmesh infos can be combined.
- **NAVM** not confirmed: 99.9% of 745,990 FormIDs resolve, but some `NVNM` subrecords did not decode (3,625 values in their scanned bytes look like FormIDs). Older navmeshes are now read as xEdit notes them (cover data from version 13, waypoints from version 12), and the check lists why each one failed, grouped by reason and navmesh version, so the layout can be corrected.

## Navmesh stage (M2): compiling navmeshes

The second check (build 55): NVNM decodes in 28,507 of 28,517 records. The other 10 are version 15 with 4 bytes after the navmesh grid, which xEdit does not describe; they are now kept as they are, and treated as a FormID only if they name an existing record (so the check counts them).

Compiling, ready for when the check confirms NAVM:
- **NAVM** compiles like other cell children: with its cell (copied as a container when no compiled plugin provides it), its pathing cell, edge links, door links and precut references rewritten.
- **NAVI** is not taken from the last plugin. The game combines every plugin's navmesh info map as it loads, one entry per navmesh, so the output carries one NAVI override holding the entries of every compiled plugin (a later plugin's entry for the same navmesh replacing an earlier one) and their deleted navmeshes; the version and precomputed pathing are the last compiled plugin's. Retained plugins keep their own NAVI. Because it references the compiled navmeshes, the dependency rule places it in the output with the last of them.
- Both stay **Candidates** until the analysis confirms NAVM on a real load order.

## Navmesh stage (M3): promotion

The third check (build 56): NVNM decodes in 28,516 of 28,517 records (the 9 with 4 bytes after the grid now decode, and those bytes name no record). The last one, in one plugin, has 6 bytes after its grid. NAVM and NAVI are promoted to Winner:
- navmeshes compile with their cells, and the outputs carry one navmesh info map combining every compiled plugin's entries (M2);
- a plugin with navmesh data that does not decode (NAVM or NAVI) stays in the load order, with the record and the reason in its eligibility: its FormIDs could not be rewritten with certainty, and its entries are part of the combined map.

To watch: the output holding the navmesh info map needs every plugin its entries name as a master. An output past 254 masters is a validation error, never a silent change.

## Navmeshes compiled (build 57) and packages (P1)

Build 57 compiled navmeshes on a real load order: 1,511 plugins compiled (+68), 285,636 new FormIDs, 0 errors; the output holding the navmesh info map has 177 masters. The navmesh info map no longer carries entries for navmeshes that exist in no plugin (8 in one plugin were written as "none"); they are left out.

- **PACK** has a layout from xEdit and is a **Candidate**. Data inputs, the procedure tree and the begin/end/change events repeat the same subrecords, so everything from PKDT on is one region, kept in order. CNAM is the combat style before the first data input (ANAM) and a value after it. PLDT holds a FormID for references, cells, object IDs and keywords (types 0, 1, 4, 6); PTDA for references, object IDs and keywords (types 0, 1, 3, 7); unknown types are scanned. The script data has package fragments (one per OnBegin, OnEnd, OnChange flag), decoded in full. BNAM, IDLB and PFOR are undecoded in xEdit and scanned.

## Packages (P2): promotion, and the next candidates

The analysis's candidate check on a real load order (build 58) confirmed PACK (13,096 records, 99.9% of 62,704 FormIDs resolve): promoted to Winner. Packages compile.

Layout corrections for the remaining candidates:
- **WTHR IMSP** holds 4 image spaces (sunrise, day, sunset, night), or 8 from form version 111 (xEdit): read as a FormID array of either size. The 4 records of 16 bytes no longer fail.
- **INFO TRDA**: the emotion keyword is FFFFFFFF for "none" (xEdit allows it), which was counted as a FormID that resolves to nothing (37% of them). It is no longer read as a FormID.
- A candidate whose FormIDs resolve below 99% is reported with the subrecords that fail, their resolve rate and offsets (PKIN: 98.9% overall).

## Weather, pack-ins, and dialogue script data (D1)

The candidate check on a real load order (build 59):
- **WTHR** confirmed (272 records, 100% of 12,745 FormIDs resolve, IMSP of 4 or 8 image spaces): promoted to Winner.
- **PKIN** at 98.9%: every failure is CNAM (the pack-in's cell), 18 of 1,692, cells missing from their source plugins (read as none in game, written as none). The layout is a single FormID: promoted to Winner.
- **INFO** TRDA now resolves (the no-emotion value). What is left for INFO and SCEN is their script data:
  - INFO and SCEN VMAD fragments are decoded in full (xEdit wbVMADFragmentedINFO / SCEN): flags, the fragment script, one fragment per OnBegin/OnEnd flag and, for scenes, the phase fragments (a uint16 count; each a flag, phase index, a byte, script and function names). They must end exactly.
  - SCEN HTID is the sound in a radio action (action type 6, from the ANAM that starts the action) and alias IDs in a dialogue action.
- Dialogue (DIAL, INFO, SCEN, DLBR) still does not compile: voice files are found by the plugin's name and the response's FormID.

## Archives without a name table

Archive2 can write a BA2 without its name table (`-nostrings`); the game finds files by their hashes, so it loads. These archives were reported unreadable. They are now read: each file is matched by the game's hashes (xEdit TwbHash.FO4: CRC32 of the folder and of the file name without extension, lower case with backslashes, and the extension) to the path another archive or loose file gives it; a file no other source names keeps the name xEdit shows (`<dir hash>\<name hash>.<ext>`). Conflicts and archive priority then cover them like any other archive.

## Dialogue stage (D2): dialogue compiles

The candidate check on a real load order (build 60) confirmed DIAL (144,595 records), INFO (289,355), SCEN (13,166) and DLBR (442): every candidate type is now confirmed. They are promoted to Winner and compile:
- topics (DIAL) in their quest's group, responses (INFO) in their topic's group, scenes (SCEN) and branches (DLBR) in their quest's group, as the nested group writer already writes them;
- a response or topic whose topic or quest no compiled plugin changes is written in a copy of it as the game loads it now (a container, as for cells), so the output changes nothing about it;
- a quest holding compiled dialogue goes to the same output as its dialogue (it joins the world clusters);
- response order comes from each INFO's PNAM (previous INFO), a FormID, rewritten like any other;
- **voice files** are found by the defining plugin's name and the response's FormID (`Sound\Voice\<plugin>\<voice type>\<FormID>_<n>.fuz`): a plugin with such a folder (loose or in an archive) stays in the load order (Compatibility Required). Relocating voice files to the output is the next stage (D3). Overrides of other plugins' responses keep their voice files, which are found under the defining plugin.

## Dialogue stage (D3): voice files

Build 61 compiled dialogue on a real load order: 1,626 plugins (+64), 416,559 new FormIDs, 0 errors.

Voice files move with their responses. The game finds a response's voice as `sound\voice\<defining plugin>\<voice type>\<FormID without its load order index>_<n>.<ext>`. At export, every voice file of a compiled new response (loose or from an archive) is copied into the output folder as `sound\voice\<output>\<voice type>\<new FormID>_<n>.<ext>`; `Multiplexer_Voices.tsv` lists the copies and their sources, and copies a later build no longer needs are removed. A plugin's voice folder is therefore a Safe filename reference instead of Compatibility Required. Overrides of other plugins' responses keep their voice files, found under the defining plugin.

**Responses that name their voice file (IOVR).** When the response (or the shared response it uses, DNAM) has an IOVR, the game looks for `<IOVR>_<n>` in the defining plugin's folder and never for the FormID (decompiled 1.10.163: `0x1406124f0` builds the name with `TESTopicInfo::GetOverrideFilename`, `0x140621620`; `0x1406135d0` takes the folder from the same response). The export used to match files by FormID only, so such lines were silent in the outputs with no finding. Now the file the final version's IOVR names is copied as `<new FormID>_<n>` for every compiled new response that names it, and the output's record leaves the IOVR out: two source plugins' names can be the same, FormIDs in one output cannot. A file named after such a response's FormID is not copied for it (the game never plays it). Overrides of a plugin that stays keep their IOVR. Medium Masters' xEdit script gives every new response an IOVR.

The Validation Report now opens with the number of rows per category, and shows at most a tenth of its row limit per category, so one large category no longer hides the others.

## Archive winners as loose copies (A1)

Build 62: 1,653 plugins compiled (+27, voiced dialogue), 719,923 new FormIDs, 0 errors. 164 plugins were kept out automatically, 146 of them for archive priority, mostly over 1 to 5 files.

On an install without archive loaders (Vortex), a compiled plugin's archives load from the INI list after switching over, before every plugin's own archives, so a file its archive wins today can be won by another archive. Instead of keeping the plugin out, the export now writes each such file loose into the output folder: a loose file wins over every archive, so the game shows the same version. `Multiplexer_ArchiveWinners.tsv` lists the copies with their content hash; a new scan does not take a listed copy for a source (the archive is), and copies a later build no longer needs are removed. A plugin that would need more than 2,000 copies (`archiveWinnerCopyLimit`) is still kept out.

Missing Assets are now Info, summed up with 50 examples: compiling never changes asset paths, so a file no installed mod provides was missing for the source plugin too (6,586 in build 62, such as Fallout4.esm's own `.egt` references).

## NPC stage (N2): FaceGen moves with its NPCs

Build 63: 1,769 plugins compiled (+116, mostly from archive winners kept as 7,060 loose copies), 829,809 new FormIDs, 0 errors, 6,651 warnings (half of build 62). Every record type compiles; 39 plugins were kept out automatically (records the compiler could not translate safely). What keeps plugins out now is filename references: FaceGen folders (90 plugins), precombined meshes and previs (23 and 13), Transfer Settlements blueprints (20), and unknown or unsafe references in scripts and configs.

The game finds an NPC's face as `meshes\actors\character\facegendata\facegeom\<defining plugin>\<FormID>.nif` and its face textures as `textures\actors\character\facecustomization\<defining plugin>\<FormID>_<suffix>.dds`. At export they are copied for every compiled new NPC under the output's name and the NPC's new FormID (`Multiplexer_FaceGen.tsv`), like voice files; FaceGen folders are now Safe filename references. The face mesh itself is copied unchanged: it names its textures by their original path, which stays installed with the original mod (its plugin is disabled, its files are not removed).

## Fields that kept plugins out (F1)

Build 66: 1,804 plugins compiled, 0 errors; 42 kept out automatically. Most of those were values in undescribed bytes that looked like FormIDs of compiled records. The fields are now described from xEdit:
- **PERK EPFD** by EPFT: 5 is a spell; 2 is an actor value and a float when the entry point function is 5, 12, 13 or 14 (two floats otherwise); 8 is an actor value and a float; 7 is localised text; 6 text.
- **MGEF DATA**: the layout is complete (every FormID was already described; the flags at +0 were scanned and looked like FormIDs).
- **PROJ DNAM**: the VATS projectile at +89 (not aligned); the layout is complete.
- **SNDR BNAM**: the base descriptor in an AutoWeapon descriptor (CNAM `ED157AE3`), numbers otherwise; CNAM and LNAM are numbers.
- **EFSH DNAM**: the ambient sound at +108 in the current 157-byte layout; addon models at +241 and the ambient sound at +305 in the old one.

The other keep-outs are by design: new references and cells in precombine or previs data, five plugins that would need more than 2,000 archive winner copies, and three records that reference a record their plugin does not compile.

`Multiplexer_Compilation.json` is no longer written: everything in it is in the Compilation Report.

## Folders of record paths (R1)

Build 67: 1,860 plugins compiled (+56), 975,125 new FormIDs, 0 errors; 25 kept out automatically (as planned: precombine/previs data, very large archive packs and records referencing records their plugin does not compile). Every record type compiles; what keeps plugins out is filename references.

The largest group of Unknown references was a folder named after the plugin, most of them `meshes\scol\<plugin>\` (24). A static collection's mesh is named by its full path in the SCOL record's model, so the game loads it by that path, which compiling keeps unchanged. A folder named after the plugin is now Safe when every file in it is named by path in the plugin's own records (models, textures, sounds); a folder with any file nothing names stays Unknown.

## Asset folders and script diagnostics (R2)

Build 68: 1,864 plugins compiled (+4), 0 errors. The record-path check of R1 freed few plugins: the `meshes\scol\<plugin>\` folders hold files the records do not name (combined meshes left from earlier versions of the collections). Those files are never loaded either way: the game finds files under meshes, textures, materials, sound and music only by the paths records and meshes name, never by a plugin's name, apart from the FaceGen, voice, precombine, previs and LOD folders, which keep their own rules. A folder named after the plugin under those roots is now a Safe reference ("asset folder").

Script references: the most common Unknown use is "other instruction" (one script, `scripts\karm\types\tquest.pex`, accounts for 10 plugins). The reason now names the Papyrus opcode (`array_setelement`, `struct_set`, `array_findelement`, ...), so the next report shows what these scripts do with the name; following the name through arrays and variables to `GetFormFromFile` or `IsPluginInstalled` is the next stage (S1).

## Named constants in scripts (S1)

Build 69: 1,873 plugins compiled (+9), 1,100,415 new FormIDs, 29 outputs, 0 errors. With the opcode now in the reason, 21 of the 22 "other instruction" script references are `return`: the plugin name is the value of a property's read handler, a named constant. `scripts\karm\types\tquest.pex` (uploaded) is such a table: one property per supported mod (`sPluginMod_CWPointLookout` returns `CWPointLookoutFO4.esm`, ...), used by nothing in the script itself.

What the name means is what the scripts reading the property do with it, so every script in the load order now records the properties it reads (propget) and follows the value through copies within the function to its use:
- no script reads the property: the reference is Safe;
- a reader passes it to Game.GetFormFromFile: Compatibility Required, naming the script, the function and the FormID (rewriting a name shared through a constant, for records that may end up in different outputs, is not implemented);
- readers only pass it to Game.IsPluginInstalled: Compatibility Required for now, saying so (the rewrite through the constant is the next step);
- any other use: Unknown, naming the reading script, function and instruction.

## Named constants: presence checks rewritten (S1b)

Build 70: 1,875 plugins compiled, 0 errors. KARM's TQuest constants are read by no script in the load order (Safe); three `CanarySaveFileMonitor.sPluginCanary` constants (RPTN, MUTA, GHUL) are read only by Game.IsPluginInstalled.
- A constant read only by presence checks is now Rewritable: the Advanced Users Auto-Merger rewrites the constant in its copy of the script to the output plugin's name, which is installed, so every check stays true. Its check of the copy accepts the rewritten constant (the decision was made across the load order).
- A constant is no longer taken for unread when a script could read it in a way the scan does not follow: by name at run time (ScriptObject.GetPropertyValue / SetPropertyValue with the property's name), or in a script that does not read back (each of its strings counts as an unknown read). Both make it Unknown.

## Automatic output count; script default values (S1c findings)

Build 71: 1,876 plugins compiled, 0 errors.

**Automatic output count**: the compiler can pick the fewest output plugins whose master lists all fit (254 masters per plugin), trying 1, 2, 4, ... until they fit and then narrowing down between the last count that failed and the first that fit. Only allocation, FormIDs and master lists are repeated per try; merging is done once. `--outputs auto` on the command line.

**Default values in scripts** (uploaded `wanamingo\lobotomitepack\integration.pex`): the plugin name is the default value of `::LAER_PLUGIN_NAME_var`, the variable behind the Auto property `LAER_PLUGIN_NAME`, and also passed directly to GetFormFromFile (rewritable). An Auto property's value can be set in the plugin's own script data (VMAD) in the Creation Kit, which replaces the default at run time, so rewriting the default alone is not reliable: following these needs the plugins' script data checked for the property as well (next stage).

## Plugin names followed through script variables (S2)

Build 72 (Automatic output count): 2 output plugins plus the patch (103,262 records with 115 masters; 1,190,885 records, 218 MB, with 245 masters), 1,876 plugins compiled, 0 errors. Every FormID changed with the output count.

The uploaded `Vlt04ExternalContentScript.pex`, `AR_ExternalContentControlSystemScript.pex` and `Integration.pex` keep plugin names in variables: a script variable's default (`sWattzRifle = "WattzLaserGun.esp"`), a local assigned in one function and passed to another (`sPluginName = "SS2.esm"`, then `ExternalContentCheck(sPluginName, ...)`), or an Auto property's default (`LAER_PLUGIN_NAME`).

Each script's code is now followed: a plugin-name constant that enters a variable (an assignment, a script variable's default, an argument to one of the script's own functions) is traced through copies, casts, text joins and the script's own function parameters (repeated until nothing changes; flow-insensitive, so it over-approximates) to where it ends up:
- GetFormFromFile with a constant FormID, IsPluginInstalled, and log text (Debug.* or a function named Trace): Rewritable; one reference per lookup, all sharing the one constant. The Advanced Users Auto-Merger rewrites the constant once and each FormID; when the lookups' records are in different outputs, one name cannot point at both and the copy is not made (fail closed).
- GetFormFromFile with a FormID computed at run time: Unsafe.
- An Auto property's default: Compatibility Required (the plugin's script data can set the property), or Unknown when the script itself does not use it (other scripts can read it).
- Stored but never used, or used only in log text: Safe.
- Anything else (returned, stored in an array, passed to another script's function): Unknown, naming the instruction or function.

On the uploaded scripts: every name in Vlt04ExternalContentScript is rewritable; in AR_ExternalContentControlSystemScript every name except AmericaRising2.esm (stored in an array for Settlement Menu Manager) is; Integration's are all Auto property defaults.

## Functions returning a plugin name (S2b)

Build 73: 1,877 plugins compiled, 0 errors; the Auto-Merger relinked 532 files with 0 errors and finds 450 relinkable plugins (263 before S2). What keeps plugins out now: precombined meshes (34), Transfer Settlements blueprints (20), `x-cell-exceptions.ini` (7), a script function returning the plugin's name (7: mods that name themselves with `GetPluginName()` in their Program script), F4SE DLLs (9) and GetFormFromFile with FormIDs computed at run time (9).

A plugin name returned as a constant by any function (not only a property's read handler) is now a named constant: a call's result is followed like a property read, matched by the function's name across every script in the load order (a match across unrelated scripts only makes the verdict stricter). Called by nothing: Safe; called only for presence checks: Rewritable; called for GetFormFromFile: Compatibility Required with the caller named; anything else: Unknown.

## FormID pairs in reverse order; Transfer Settlements blueprints (C1)

Build 74: 1,877 plugins compiled, 0 errors (as build 73). Uploaded samples: `x-cell-exceptions.ini`, three Transfer Settlements blueprints, and the file names of a plugin's precombined meshes and previs files.

- **"0x<FormID>:Plugin.esp"** (X-Cell's `[facegen_exception]`, and any config written that way) is a FormID pair like "Plugin.esp|FormID": Rewritable, the name and the FormID rewritten together.
- **Transfer Settlements blueprints** (JSON): each item has `plugin_name`, `FormID` (6 hex digits) and `FormID_dec` (the same number in decimal). An item naming a compiled plugin is Rewritable: its plugin name, hex FormID and decimal FormID are rewritten together. An entry of `header.plugins_required` is Rewritable (it can name the output plugin, which is installed). The settlement itself (`workshop.plugin`, `worldspace_plugin`) stays Unsafe: the workshop's base object is stored as a decimal number without a plugin, so it cannot be rewritten with certainty.
- **Precombined meshes and previs** are named `meshes\precombined\<cell's plugin>\<cell FormID>_<hash>_OC.nif` (and one `<cell FormID>_Physics.nif` per cell) and `vis\<cell's plugin>\<cell FormID>.uvd`. Renaming them for a compiled new cell is possible only if the files themselves do not hold the references' FormIDs, which compiling changes; that needs one .uvd and one precombined mesh examined (next stage).

## Precombines and previs examined; workbenches; fixes (C2)

Build 75: 1,891 plugins compiled (+14), 2 outputs (3 before), 0 errors; the Auto-Merger finds 471 relinkable plugins (450) and relinked 534 files with 0 errors. The C1 rules worked: Transfer Settlements blueprints keep 3 plugins out (20 before), plugin names in configs 5 (11). Uploaded samples: a precombined mesh and a previs file of one plugin's new cell.

- **What the files hold.** The precombined mesh (`<cell>_<hash>_OC.nif`) holds geometry, material and texture paths, and its own name: no FormIDs. The previs file (`<cell>.uvd`) holds the FormIDs of the cell's references in the plugin's own numbering (load-order index = the plugin's master count: 64 such values in the sample). Moving a compiled cell's previs would mean rewriting values inside a binary format nobody has published; that is not done.
- **The folders no longer keep plugins out.** `meshes\precombined\<plugin>\` and `vis\<plugin>\` are read only for that plugin's own new cells that carry precombine or previs data (PCMB, VISI, XCRI, XPRI, or a previs file named by RVIS), and the compiler already refuses such cells (Precombined Cell), checking the cell as the game loads it. The folder is now a Safe reference ("cell data folder"). A plugin whose cells use the files is kept out automatically with the exact cell named; one whose folder is left over from an earlier version compiles.
- **Transfer Settlements workbench.** `"workshop": {"plugin", "id", "id_dec", "baseid_dec"}` names the settlement's workbench. It is rewritten like an item (C3 below: only when its base object does not move).
- **Fixed: "0x<FormID>:Plugin.esp" rewrites failed their check.** The reference's text ran from the name to the end of the file (the FormID comes before the name), so the copy's check compared the wrong text and kept 3 plugins out (DCGuard_ArmorOverhaul, ellen, llamaCompanionHeatherv2). Nothing was written wrongly; the check failed closed.
- **Fixed: a presence check naming a plugin whose records all went into other records** (merged edits, no new records) had no output to name; it now names the first output, which is installed, so the check answers as before.

## Per-plugin FormID INIs, blueprint pairs, decoding notes (C3)

Build 76: 2,101 plugins compiled (+210 from the precombine/previs rule), 2 outputs, 0 errors; the Auto-Merger finds 517 relinkable plugins (471) and relinked 628 files (534) with 0 errors; 64 plugins kept out automatically (27), most of them new cells with precombine or previs data, now named exactly. Record Decoding warnings rose to 27,615 with the compiled plugins: they are notes about the source records (a FormID past the source's master list, which reads as none and is written as none, also reported as Broken in Source), so they are now Info and name the source plugin, not the output.

Uploaded samples: a Transfer Settlements blueprint of an interior settlement, two `BCR\<plugin>.ini` files and a RobCo Patcher INI.

- **Blueprint pairs.** A blueprint writes a plugin name with its FormID under several keys: `plugin_name` with `FormID`/`FormID_dec` (items), `cell_plugin` with `cell_id`/`cell_id_dec` and `worldspace_plugin` with `worldspace_id`/`worldspace_id_dec` (the settlement's cell and worldspace), `PlotPlanPlugin` with `PlotPlanFormID`/`PlotPlanFormID_dec`, and `PlotPath01Plugin` with only `PlotPath01FormID_dec`. Every such pair is Rewritable: the name, hex and decimal FormID are rewritten together. Hex and decimal must agree, or the entry is Unknown.
- **Workbench, corrected.** The C2 rule took `baseid_dec` below 0x01000000 to be a Fallout4.esm object; the sample's workbench has `baseid_dec` 1919, so the number does not say which plugin the base is from. The Auto-Merger now reads the workbench's record: it is rewritten only when its base object, as the game loads the workbench, is from a plugin that is not compiled (the base then does not move, whatever the number means). Otherwise the blueprint copy fails closed.
- **Per-plugin FormID INIs** (`BCR\<plugin>.ini`: `[Weapons]`, `weaponFormId_<name>=<hex>`, FormIDs relative to the plugin the file is named after). Rewritable when every line is a section, a `key=<hex FormID>` or a comment; the Auto-Merger writes `BCR\<output>.ini` with the same keys and the records' new FormIDs, merging the INIs of all plugins compiled into that output. It fails closed when an entry is not a record of its plugin, when one file's records went into different outputs, or when two INIs share a key; the written file is parsed back and compared. Any other line keeps the file Unknown.
- **RobCo Patcher `filterByModNames=<plugin>`** stays Unknown: it selects every record whose file is that plugin. Naming the output instead would select the records of every plugin compiled into it, so the patch would reach records it never touched.
- **Fixed: light-plugin FormIDs.** A FormID past FFF given for an ESL-flagged plugin (not written `FExxx...`) was masked to its last three digits and could be rewritten to an unrelated record; it now names no record, so the reference is left as it was (the game found nothing before either).

## Failures kept to the plugin that causes them; lookups through own functions (C4)

Build 77: 2,080 plugins compiled (21 fewer than build 76), 0 errors, 859 warnings (decoding notes now Info). The drop came from C3's new checks failing a whole file and so keeping out every compiled plugin it names: the Croup Manor blueprint (17 plugins, because one workbench's base object moved), `BCR` INIs that share a key (3), and a script where one plugin's lookup is no record of it (3).

- **A failure caused by one plugin keeps only that plugin out.** The file is planned again without it in the next round, so the other plugins it names compile and their entries are rewritten. This applies to the settlement workbench and to the shared-name lookup below; any other failed check still keeps every plugin of the file out.
- **Workbench base in its own plugin.** In both samples the workbench's base is a record of the workbench's own plugin, and `baseid_dec` is that record's object ID (CAP_WorkshopWorkbench `[CONT:65007A8E]`, `baseid_dec` 31374 = 0x7A8E). When the base moves with the workbench into the same output, `baseid_dec` is rewritten with its new ID. A base in a plugin that is not compiled stays as it is; any other case keeps the workbench's plugin out.
- **A lookup that finds nothing, sharing its name with a renamed use** (Vlt04ExternalContentScript keeps each plugin's name in one value used by both `GetFormFromFile` and `IsPluginInstalled`): when the FormID is no record of the plugin, renaming the shared name would make the lookup read the output with that FormID, possibly an unrelated record. That plugin stays out; the others in the script are rewritten.
- **`BCR` keys shared by two INIs** (`weaponFormId_Standard` in three plugins): each file's keys are its own labels after `weaponFormId_`, so the tool lists a section's keys; the later plugin's key gets its name appended (`weaponFormId_Standard_CWAuto5`), keeping the original key as its prefix. A key that still clashes keeps the plugins out.
- **Lookups through the script's own function** (PirateCompatUpdater: `OnInit` calls `self.addModItemToFormList("Vault4.esp", 0x9EC6E, list)`, which calls `Game.GetFormFromFile(formId, pluginName)`): when a function passes two of its parameters straight to `GetFormFromFile`, reads the FormID parameter nowhere else and never overwrites either, each call site supplies the lookup's FormID. A constant there is a fixed FormID: Rewritable, patched at the call site. Anything else stays Unsafe (computed at run time).

## A re-planned file is no longer marked failed; constants matched by script type (C5)

Build 78: 2,106 plugins compiled (+26 on build 77), but 2 errors, so the Auto-Merger wrote nothing (Files Relinked: 0). C4 worked as meant: the blueprint, BCR and Vlt04 plugins compile again (OutfitWorkbench, Homemaker, StoryWealth-SRD-PlayerHome, Flashy's Gun For Hire, CWAuto5, CWHuntingShotgun, BoSStory) and only WattzLaserGun stays out of Vlt04ExternalContentScript. Three ESL-flagged plugins' BCR INIs list FormIDs past FFF (made before the plugins were compacted), which name no record: they stay out, as they should.

- **Fixed: the errors.** The file that kept WattzLaserGun out kept its failure on record in the next round, although that round rewrote it for BoSStory and F4NVServiceRifleRedux; the final check (a compiled plugin whose file failed is an Error) then stopped the export. A failure of an earlier round now stays on record only while none of the file's plugins compiles; otherwise it is a note. The final check is unchanged.
- **Fixed: constants matched by function name alone.** Nearly every mod in a family has its own `Program.GetPluginName()` (KARM, MUTA, RPTN, NSPA, KOPopulationControl, SimSettlementsV2), and a call of any of them counted as a read of all of them, so one Sim Settlements script reading its own name ("292 reads") kept six unrelated plugins out. Each read now records the script type it is read from (the receiver's declared type, the script for `self`, the type of a static call), and counts for a constant of script X only when that type is X, extends X, or is extended by X (inheritance across the load order). A read whose type is unknown, or names a script not in the load order, still counts.

## Names shared through a constant: rewritten across scripts (C6)

Build 79: 2,106 plugins compiled (as build 78), 0 errors, 832 warnings; the Auto-Merger relinked 618 files with 0 errors (build 78 relinked none). The C5 type matching worked: each family's constant is now read only by its own scripts (KARMA 17 reads, REPUTATION 44, MUTATION 16, NukaWorldOpenSeasonExtend 56), and those reads are real: the mod looks up its own records with `Game.GetFormFromFile(<FormID>, Program.GetPluginName())`.

- **Rewritten across files.** A constant (a property or a function returning the plugin's name) whose every read is a lookup with a constant FormID made on the owner script itself, or a presence check, is Rewritable. Each such lookup becomes a reference of its own, in its own script ("Game.GetFormFromFile(...) through the constant"). The Auto-Merger renames the constant to the output that every lookup's record went into, and patches each lookup's FormID in place; the lookup's script holds no plugin name, so only its FormID bytes change, which the copy's check verifies.
- **Fails closed.** A read on another type (a script the owner extends or one extending it), with an unknown type, with a FormID computed at run time, or used any other way keeps the constant Compatibility Required. A lookup of a FormID that is no record of the plugin, or lookups whose records went into different outputs, keep that plugin out (only that plugin).
- **Expected to stay out:** CHALLENGES and MUTATION (their constant is also used another way), SS2_XPAC_Chapter2 (a FormID computed at run time), ghoulification and CBBE (another mod's constant, `GHUL:Types:TQuest`, names them).

## Reads through scripts that extend the owner; the blocking read named (C7)

Build 80: 2,110 plugins compiled (+4), 0 errors, 677 files relinked with 0 errors. KARMA, REPUTATION and No Sneaking in Power Armor compile (their names rewritten across their scripts). Munitions is now fully rewritable (132 references) but stays as a master of PBWChinaLake, whose BCR INI lists a FormID past FFF for an ESL-flagged plugin; NukaWorldOpenSeasonExtend has 154 lookups with FormIDs computed at run time.

- **Reads through a script extending the owner.** Scripts now record the functions and properties they declare. A read made on a script that extends the owner reaches the owner's member when no script between them declares a member of that name; it is then rewritable like a read on the owner. Otherwise (or when a script in the chain is not in the load order) it is not.
- **The reason names the blocking read:** the script, function and why (another use, a FormID computed at run time, an unknown type, a type whose member may be another), instead of the first lookup.

## Build 82: export stopped by a reference stored outside its cell; plugin summary (C8)

Build 82 (2,469 plugins, 20 more than before; 270 full plugins, more than the 254 the game loads): 2,112 plugins compiled, validation 0 errors, but the export stopped while writing the output: "REFR 8E14E412 belongs in a cell and cannot be written as a top-level group" (multiplexer.log). A compiled plugin stores that placed reference in a top-level REFR group instead of a cell's group (a malformed plugin); the compiler kept its placement, and the plugin writer refused it, so nothing was written and no file was relinked.

- **Fixed:** a record that belongs in a cell or a dialogue topic but is stored in a top-level group is now an error of the compilation ("World Layout": stored outside any cell), tied to the record, so automatic isolation keeps its plugin in the load order (as the game loads it today) and the export goes ahead.
- **Plugins tab summary:** Total, Eligible and Ineligible plugins by file type, from the analysis results (`Plugins.type`, `Plugins.eligibility`) with the rules of `PluginSummary` (core, tested): Ineligible is everything that will not be compiled, so Eligible + Ineligible = Total.

## Safety audit: undescribed data, guessing, partial exports (S-1)

An audit of the path from parsing to export, against the current code. Confirmed gaps and fixes:

| # | Gap (confirmed) | Code path and impact | Fix |
|---|---|---|---|
| 1 | Undescribed bytes were protected only by a scan for values that look like FormIDs | `Normalizer` kept them raw; `ValidationEngine` flagged only values resolving to an existing record (aligned, or unaligned in non-base masters). A FormID naming no existing record, or the plugin's own index with an object ID under 0x800, was copied unchecked and could name another record in the output | Spans are kept as `NormSub::opaque` with their `origin`; validation **proves** each span safe (every 4-byte window at every offset zero, or naming the same non-compiled plugin at the same master position in source and output) or reports a blocking *Undescribed Data* error; one finding per subrecord with plugin, record, subrecord, byte range, value and reason |
| 2 | Conditions were mostly guessed | 18 of xEdit's 479 condition functions were described; the parameters of the rest were taken for FormIDs when their value named an existing record ("probable slots") | The full table generated from xEdit (`esp/ConditionFunctions.inc`), with xEdit's deciders: reference, actor and package parameters are alias indexes under "use aliases" (0x02) and package data under "use packdata" (0x08), except GetIsCurrentPackage on a quest alias. An unknown function index leaves its parameters undescribed (proof or blocked) |
| 3 | Heuristic FormID rewriting existed | `rewriteHeuristicReferences` rewrote look-alike values | Removed (the setting is ignored, the option is gone from the Compilation page) |
| 4 | Partial layouts had gaps xEdit describes | WEAP FNAM, CRDT; STAT DNAM; ACTI RADR; EXPL DATA; HAZD DNAM; COED; BOOK DNAM had byte ranges scanned instead of described; SNDR DNAM was described from data ("a FormID at +0 in 2,961 of 3,079") | Completed from xEdit: number ranges marked plain, FormIDs as slots; BOOK DNAM's "teaches" is a FormID only for its flags; COED +4 is a global (owner NPC), a rank (owner faction) or unused, decided by the owner's record type; SNDR DNAM is a descriptor FormID. Bytes past xEdit's layouts stay undescribed |
| 5 | A failure while writing left a mix of builds | `Exporter::write` built and wrote outputs one at a time (build 82 stopped after writing one) | Every output is built in memory before any is written |
| 6 | A failed export left files that looked current | After a failed post-write check the new plugins stayed; the previous zip remained; relinked copies could name removed outputs | `Pipeline::markBuildFailed`: the plugins and the zip are removed, relinked copies rolled back, and `MULTIPLEXER_BUILD_FAILED.txt` says why (removed by the next successful export); relinking runs only after the written plugins pass |
| 7 | The written files were checked for structure only | `validateWrittenFiles` compared masters, the record set and placements | It also compares each record's subrecords (order, signatures, bytes) with the plan and reports duplicates |

Unchanged and verified: subrecords (unknown ones included) keep their order and repeats through splitting, merging and writing; described FormIDs are rewritten in every path (field-merged and whole-winner records, cells, placed references, navmesh infos, the patch) because all go through the same normalised subrecords; unresolvable references are errors; references broken in the source are written as none (what the game reads) with a warning.

Not changed (limitations): the proof is strict, so records whose undescribed bytes hold floats or other values with a high byte that is not a stable master index are kept out until their layouts are described; real load orders will show which (the *Undescribed Data* findings group by record type and subrecord). Types without full layouts still compile only as the catalogue allows. Nothing here was checked in game.

## Build 83: what the strict proof refused, described from xEdit (S-2)

Build 83 (the first with the S-1 proof): 1,391 plugins compiled (2,112 before), 0 errors; 536 *Undescribed Data* findings, nearly all in fields xEdit describes but these definitions did not list. Described now, from xEdit's definitions:

- FURN and TERM `SNAM` (wbSNAMMarkerParams): markers of four floats, a keyword FormID at +16, then entry types and 3 unused bytes; 24 bytes each from form version 125, 20 before. A size both divide (120, 240, ...) stays undescribed.
- PERK and TERM `VMAD` (wbVMADFragmentedPERK): the fragment script, then a counted list of fragments (index, a byte, script and function names); decoded exactly, anything else is reported and undescribed.
- Numbers and text: FURN `ENAM` (marker index), `NAM0`; TERM `MNAM` (flags), `NAM0` (header text, localised); LCTN `ANAM` (float); LSCR `ZNAM` (floats), `ONAM` (int16); IPCT `DATA`; CSTY `CSRA` (float); ARMA `BSMB` (names); PROJ `NAM2` (model texture hashes); SNDR `FNAM`, `NNAM` (text); WEAP `MASE` (enum).

Still undescribed on purpose: PACK `BNAM` (unknown in xEdit itself), and anything past xEdit's layouts.


## Overrides of another record type (T1)

StoryWealth-eXoArmors.esp, Enclave-X02.esp and the 14 plugins that need StoryWealth-eXoArmors.esp as a master were kept out: "co_PA_X01_Material_Standard [REFR:...] is stored outside any cell". That label was wrong. Reading both plugins showed that Enclave-X02's object 36A is a placed light (REFR) in its cell `0C1ph3rr01`. StoryWealth-eXoArmors, made for an older Enclave-X02 in which 36A was a recipe, "overrides" it with a recipe (COBJ) in the ordinary top-level COBJ group. The other ten overrides of Enclave-X02 in that plugin match their records' types.

**In game:** with both plugins active, `prid` on the FormID selects the placed light in its cell, last changed by Enclave-X02.esp. The game ignores an override of another record type and keeps the first definition.

**Scan:** such overrides are now left out of the override chain (`Session::typeMismatches`), so every later stage (winner, conflicts, merge, compile) sees what the game loads. Each one in a compiled plugin is reported as **Broken in Source**: "[COBJ:...] in StoryWealth-eXoArmors.esp overrides a REFR of Enclave-X02.esp with a record of another type; the game ignores it and keeps the REFR, so it is not written". The likely cause names the version mismatch. Before this, the scan took the record type from the first definition and the placement from the winner, which produced the "outside any cell" label.

## Previs, stage P1: evidence and sorted lists

The 22 plugins kept out for precombine or previs data are the largest group of keep-outs left. Before any of them is allowed to compile, what their files hold must be established on real data. P1 changes nothing about what compiles.

- **What a previs file is.** `vis\<cell's plugin>\<cell FormID>.uvd` (exterior cells: the file of the cell RVIS names) is an Umbra 3 visibility tome (version string `3.3.22` in a mod's file, `3.3.17` in vanilla). Its header (magic `D6000012`, file size at 0x08) points to a table of 32-bit object IDs: count at 0x40, offset at 0x50. In the sample from C2 the table holds 520 IDs: 118 reference FormIDs in the plugin's own numbering, and 402 `FDxxxxxx` combined objects, which are not FormIDs. The reference FormIDs appear nowhere else in the file. No checksum over the table has been found; the header's second value is unexplained. The rest of the tome is compressed and undocumented, and is not read.
- **What a precombined mesh holds.** No FormIDs (C2). Its root node is named after its file (`<cell>_<mesh>_OC`), and its path uses the cell's own plugin (no folder for Fallout4.esm) and FormID, as xEdit builds it.
- **Previs check (read only).** For every cell that keeps a plugin out, the compiler now reads the cell's previs file and looks up its precombined meshes. It reports, as a **Previs Check** row: where the file comes from, how many IDs and combined objects it holds, how many meshes exist, and the file's FormIDs read in the numbering of each plugin that could own them (the winning cell record's, the cell's own, the previs file's cell's), compared with the cell's `XPRI` and `XCRI`. The next build therefore shows, for every such cell in a real load order, which plugin's numbering the files use and whether the table is exactly `XPRI`. That decides what P2 can allow.
- **Fixed: `XPRI` and `XCRI` order.** Both lists are sorted by FormID (xEdit keeps them sorted, as the Creation Kit writes them). Rewriting their FormIDs into an output's master numbering could change the order, for example when a plugin lists its masters out of load order. Both are now sorted again once an output's FormIDs are written; each `XCRI` reference keeps its mesh.

## Previs, stage P2a: precombine-only references compile; P1.1

The P1 check ran on 946 cells of a real load order (the report shows 500):

- **Precombined meshes:** every cell that lists meshes had all of them at the path built from the cell's own plugin and FormID.
- **Previs files do not list combined references:** in 499 of 500 cells no `XCRI` reference was in the `.uvd`; in the other, the references were in `XPRI` as well.
- **A `.uvd` uses the numbering of the plugin whose cell record wins:** 292 cells match it exactly (every FormID exists, `XPRI` complete); in 228, reading it in another candidate plugin's numbering fails. Most of the other 208 are ELFX-PreVis.esp files that differ from `XPRI` by 1 to 5 references in any numbering. A few cells take their cell record and their `.uvd` from different mods (Vault111Cryo: 21 `XPRI` references not in the file), which the game shows the same with or without compilation.

**P2a.** A new reference listed only in a cell's precombine data (`XCRI`) no longer keeps its plugin out when the cell itself keeps its FormID (an override). The meshes hold no FormIDs and keep their path; `XCRI` is rewritten with the new FormID and sorted again, so the reference stays combined into its mesh. Each such cell gets an Info row (**Precombined Reference**). A new reference also listed in `XPRI` still keeps its plugin out (the `.uvd` holds its FormID; rewriting it is P2b). New cells with precombine or previs data still keep their plugin out.

**P1.1.** For the winning cell record's plugin, each Previs Check row now names up to five file IDs that are not `XPRI` references (with what they resolve to) and up to five `XPRI` references the file does not have.

## Previs numbering: the guard and P2b

**In game:** with P2a, USAFSatellite01 showed white fog where its walls should be. The cell record we wrote was correct (dumped with `fo4mx dump --values` and compared with PLI-eXofied-ELFX.esp's: identical apart from FormIDs renumbered into the output's masters, both lists sorted, counts unchanged). The cause was the cell's previs file. A `.uvd` is read in the numbering of the plugin whose cell record wins, and our output now held that record: the file's `06…` (EnhancedLightsandFX) and `07…` (PLI_USAF) FormIDs read as DLCNukaWorld.esm and ccacxfo4001-vsuit.esl records. The 45 previs references from those plugins, among them People Live In's walls, were in no file and so were never drawn.

This is not limited to new references: every cell written to an output wins in game (outputs load last), including a container copy written only to hold compiled references, so any such cell whose previs file holds FormIDs of a master other than Fallout4.esm had its file read wrongly.

- **Guard.** For every cell written to an output that has its own previs file, each FormID is resolved as the game reads it today (the winning plugin's numbering) and expressed in the output. When one cannot be expressed (its plugin is not a master of the output, or it names a compiled record that is not written), the plugins that put the cell in the output stay in the load order: its compiled versions and the plugins of its compiled references (**Previs Numbering**, Error, then the next round).
- **P2b.** When every FormID can be expressed and any changes, the file is copied with its ID table translated (a same-size substitution, read back before it is used) and written loose into the output folder, which wins over every archive; this replaces an archive-winner copy of the same file. `Multiplexer_Previs.tsv` lists each copy with its content hash, the cell, the source, and the numbering it was read in and written for, so the next scan does not take a copy for a source (a copy is never translated twice). Each is reported (**Previs Numbering**, Info).
- **New references in previs data.** A cell with its own previs file no longer keeps a new reference's plugin out: the reference is translated with the file. A cell in the previs file of another cell of its exterior cluster (RVIS) still does, since that file is read in the other cell's numbering. New cells with previs data still keep their plugin out.

## Version Control Info is kept (found with PJM's previsbine tools)

USAFSatellite01 still showed broken geometry once its previs file was translated, while the same cell without the Multiplexer looked right. The cell record we wrote matched PLI-eXofied-ELFX.esp's in every field. The difference was in the record header: the compiler never set **Version Control Info** (`versionControl1`/`versionControl2`), so every record in the outputs had it as 0 ("none").

PJM's previsbine scripts (FO4Check_PreVisbines and its helpers) show why that matters. The game compares cells' and references' timestamps (the low 16 bits of Version Control Info 1: day, month, year since 2000) with the cells' precombine and previs data. A reference whose timestamp is "none" "will disable Precombines" (`FO4MergePrevisPatchIntoMaster`, `FO4SetRefrTimestampToParentIfNone`, which also names LAND). One that differs from its previous override makes the game think it has "broken" precombines (`FO4RevertRefrVCSToPrevOverIfBenign`). Every script that copies a cell or reference into another plugin restores both values afterwards ("Cell updates lose them"). In the source, PLI-eXofied-ELFX's cell is dated 2026-10-31, the same day as its PCMB and VISI; in our output it was "none".

**Fix.** The scan keeps both values for every record (`RecordInstance`, and the plugin index cache, format 7). Each record written takes them from the version written (the winner's; the last version in the load order otherwise), so the outputs carry the values the game sees today. `fo4mx dump` prints them, with the date decoded.

**Follow-ups found in the same scripts:**
- A cell's `XPRI` and `XCRI` that are absent from an override do not clear earlier ones ("no XPRI field does not clear XPRI - like partial form"); PJM adds an empty or dummy one to clear them. When a compiled winner lacks them and an earlier compiled version has them, writing only the winner could drop data the game used. Guarded, see "Cell inheritance" below.
- Cells flagged partial (record flag 0x4000) take their missing fields from earlier versions; writing a partial winner alone could drop earlier compiled versions' fields. Guarded, see below.
- The No PreVis cell flag (0x80) disables previs; it is copied with the winner's flags.

The forced-winner case was fixed after review: a forced winner's Version Control Info (and placement) now come from the forced version, not from the last one.

## Cell inheritance and change detection (review of the previs work)

**Change detection.** Turning Translate previs files on or off changes what the export writes, but the setting was not in the settings hash, so a project built with one value counted as up to date after switching. It is now included. Only "off" adds to the hash, so builds made with the default keep theirs. A test switches it in both directions.

**Cell inheritance.** Which version supplies the fields a cell override omits is not established in game, so the compiler fails closed instead of resolving it. For each cell written, it compares the version written with the earlier versions in compiled plugins (which leave the load order):
- the version written is partial (0x4000) and an earlier compiled version exists; or
- the version written lacks `XPRI` or `XCRI` and an earlier compiled version has it.

In either case a "Cell Inheritance" error keeps the cell's chain out: every compiled plugin with a version of the cell stays, so the game loads the cell as it does today. Earlier versions in plugins that stay are unchanged by compiling and keep nothing out. Tests cover an override that omits the lists, a partial override, and an omitted list supplied only by a plugin that stays.

**`dump --cell`** now matches the cell's groups by name (`CellChildren`, `CellPersistent`, `CellTemporary`). The old literal list also included type 10, which in Fallout 4 is `QuestChildren`, labelled with a quest's FormID: a quest with the same raw FormID as the cell would have had its dialogue listed.

## Clean precombines keep their plugin (USAFSatellite01, f3DNPCVault75A)

Two interior cells stayed broken in game (missing geometry and textures) whether previs files were translated or not. The output's copies of both cells and all their references matched the sources record for record: Version Control Info, flags, XPRI and XCRI (only master numbers changed), and every override and new reference. The archives holding their precombined meshes and previs files were opened, and their files were copied loose where their winner would change.

The cause was a file the tool did not know about. Both cells use "clean" precombines: their meshes (from `PLI-eXofied-ELFX - Main.ba2` and `3DNPC_FO4-Patch - Main.ba2`) contain `BSPackedCombinedSharedGeomDataExtra`, which takes the geometry from `<plugin> - Geometry.csg` (indexed by `<plugin>.cdx`) in the Data folder. The game loads that file only while the plugin of that name is in the load order, and the meshes store a hash of its name, so it cannot be renamed (PJM's previsbine guide: "you still need a <plugin>.esp file in your load order (so the game loads the csg file)"). Compiling disabled PLI-eXofied-ELFX.esp and 3DNPC_FO4-Patch.esp, so the geometry was gone. Both .csg files exist in that install (magic `bcsg`).

**Fix.** A `<plugin> - Geometry.csg` or `<plugin>.cdx` in the Data folder's root (loose or at the root of an archive) is a Compatibility Required filename reference: the plugin stays. The general filename scan only looked at names containing a plugin's extension, so these were never seen.

**Follow-ups.**
- The game only needs a plugin of that name loaded, not its records: an empty placeholder plugin with the same name (like the archive loaders written for Mod Organizer 2) might let such plugins compile. Untested in game.
- Previs translation was not what broke these cells. Whether translating .uvd files is needed at all is still to be settled in game (America Rising 2 cells in a build with translation off).

## RobCo Patcher configs named after a compiled plugin

The build after the Clean precombine fix compiled 484 plugins with no errors, but RobCo Patcher's log showed it skipping configs: "kcd-legendarylimiter.esp not found or is not a valid plugin file, skipping config file ...\\kcd-legendarylimiter.esp.ini". RobCo applies a config named exactly `<plugin>.ini` only while that plugin is loaded. The scanner had classed these file names as Safe ("the file name is not used"), and the Auto-Merger rewrote their contents (176 lines in Multiplexer_Relinked.tsv) but kept the names, so RobCo skipped every config whose plugin was compiled. About 20 configs of 20 compiled plugins were affected: KCD-LegendaryLimiter, TrueStormsFO4, PigsWastelandWeaponry, Tactical Flashlights patches and Outfit Workbench recipes.

**Fix.** A RobCo config named exactly `<plugin>.ini` is now a Rewritable reference ("RobCo Patcher gate"), so it needs the Auto-Merger. With the plugin compiled, the copy is written as `<folder>\Multiplexer - <plugin without extension>\<output>.ini`. The log shows RobCo reads subfolders and gates each file by its own name, so the copy applies while the output is loaded. It is written even when no line needs rewriting. The original is left alone and is skipped while its plugin is disabled. Two configs that would share one target fail closed. Configs whose name only contains a plugin name stay Safe.

## Planned work (agreed order)

1. **PBAR, PBEA, PCON, PFLA:** researched (`docs/PLACED_RECORDS_PBAR_PBEA_PCON_PFLA.md`). xEdit's layout for them is shared with the confirmed placed types but marked a guess in its source, and the owner's whole load order (base game and DLC included) has none of them, so they stay Candidates with automatic merging disabled; the Definition Check now says explicitly when a Candidate type is in no plugin. Originally: finish the evidence gate for each (definition check and group layout on a load order that has them); promote only those whose layout and reference rewriting are confirmed. The owner's working model is in `docs/specs/PLACED_RECORDS_PBAR_PBEA_PCON_PFLA.txt`:
   - each placed record is its own record with its own override chain;
   - the parent cell is context, not identity;
   - moving a record to another cell or changing its persistence is structural;
   - every field gets a merge contract (identity, parent rules, field classes, FormID references, validation, automatic-merge level), filled in from xEdit's definitions and real plugin data, not from guesses at what the abbreviations mean.
2. **Cell configuration merge (requested; optional setting, off by default).** CELL records written to outputs: **done** (see "Cell configuration merge" below). WRLD, and cells whose winner stays (Multiplexer_Patch.esp): **done** (see "Cell configuration merge: worldspaces and winners that stay" below). Like PJM's FO4CheckPrevisbines option 4 ("Fix only Cell Config Conflicts"): the written cell keeps the winner's precombine and previs data, and brings forward the last real change of each configuration field from earlier versions.
   - **Fields brought forward.**
     - CELL: MHDT, EDID, XCLL, XLCN, XCMO, XEZN, XCAS, XCIM, XGDR, XCCM, XCWT, XWCU, XCLW, XILW, LTMP, and XCLR (regions, the union of every version's list).
     - CELL flags: No LOD Water, Show Sky, Use Sky Lighting, Distance LOD Only, Has Water, Sunlight Shadows, Can Travel From Here, Player Followers Can't Travel Here, Public Area, Hand Changed, Can't Wait, Off Limits.
     - WRLD: MHDT, XWEM, ICON, XEZN, CNAM, LTMP, XLCN, NAM2, NAM3, ZNAM.
   - **Never changed:** PCMB, XCRI, XPRI, VISI, RVIS, the No Previs flag, the Version Control Info and the record's identity. The game decides whether precombines and previs are used from those, so the merge cannot break them.
   - **The value taken:** the last version whose value is not blank and does not revert to the defining plugin's value (a version that only repeats the base game is not a change).
   - **Partial cells** (flag 0x4000) and cells the Cell Inheritance guard keeps out are left as they are.
   - **Where it is written:** in the output for compiled cells, and in Multiplexer_Patch.esp for cells whose winner stays in the load order.
   - **Reporting:** each brought-forward field is listed, with the plugin it came from.
3. **Previs follow-ups:**
   - Settle in game whether translating .uvd files is needed at all.
   - Accept .uvd files with no IDs. **Done** (see "Previs files with no IDs" below).
   - Map IDs that point to records that no longer exist instead of refusing them. **Done** (see "Previs IDs that point to no record" below).
4. **Compatibility patch analysis (requested; later).** The owner's specification is in `docs/specs/COMPATIBILITY_PATCH_ANALYSIS.txt`. It covers:
   - change provenance across the whole override chain: what each plugin changed, and which changes survive, are lost, compete or could coexist;
   - element identity that does not depend on list position;
   - conservative GREEN, YELLOW, RED and UNKNOWN classes;
   - detection, analysis, patch plan and writing kept as separate layers;
   - user choices where changes compete, and round-trip checks of the written patch;
   - research first, with every decision traced to a source.
   Its first deliverable is an assessment and a research report, before any large change. The cell configuration merge (2) and the placed-record contracts (1) are narrow early cases of it.
5. **Cell inheritance, computed instead of kept out.** Done: see "Cell inheritance computed" below.
6. **Clean precombines:** test whether an empty placeholder plugin with the same name (as for the archive loaders) loads `<plugin> - Geometry.csg`, so that such plugins can compile.

## Cell inheritance computed (replaces the keep-out guard)

The guard kept out 19 plugins in the latest full build. The compiler now applies the rules from PJM's previsbine guide to each written cell's whole chain, as it loads today:

- a non-partial version's record flags, PCMB and VISI become current, even when blank;
- its XPRI and XCRI become current only when present and not empty (XCRI: a mesh or a reference counted);
- a partial version (flag 0x4000) changes none of these.

After compiling, the versions in plugins that stay load first and the written version loads last.

- **Written version not partial.** Its flags, PCMB and VISI are current, as today. For each list, the version that supplies it today is found. When that is a compiled version (it leaves the load order), its list is copied into the written cell, in the source's field order, and translated like every other field. When it is the written version itself, or a version that stays, nothing changes. If no version supplies a list today but a version that stays loads after the written one (a forced winner), the written cell cannot clear it, so the chain is kept out.
- **Written version partial.** It changes none of these values, so the versions under it must give the game what they give it today. That holds when the last full version under it, and every version after that, stay in the load order, and each list's supplier is the same with and without the compiled versions. Otherwise the cell's chain stays out ("Cell Inheritance", error).
- **Identical results.** A cell whose merged result equals the version that stays used to be skipped as an ITM. For a cell that is wrong when a compiled version supplies a list (the game would fall back to the version that stays and lose it) or is partial. Such a cell is now written, and the inheritance pass fills or guards it.

Each list taken from an earlier version is reported ("Cell Inheritance", Info). Tests cover: omitted lists, present-but-empty lists, a version with its own lists, a partial version over a compiled full version and over a compiled partial one, a partial version over versions that stay, a partial earlier version (its lists never become current), and lists supplied only by a plugin that stays.

## Relinked copies and Windows path length

In the owner's build, the export's Auto-Merger step failed with "could not be written" for a RobCo config of "Dr. Phibbs Neuro-Atomic Limbs - Institute Expeditionary Suit.esp". The copy's path was `…\Multiplexer Output <date>.tmp\Data\f4se\plugins\robco_patcher\constructibleobject\exo\outfitworkbench\Multiplexer - dr. phibbs neuro-atomic limbs - institute expeditionary suit\Dummy_Plugin_01.esp.ini.fo4mx-new`, past Windows' 259 characters. Relinking is all or nothing, so no copy was written.

**Fix.** The plan works out how much room a Data-relative path has: 259, minus the larger of the output folder's length (plus a few characters for the export folder's final name and the temporary suffix) and the game's Data folder's length.

- When `Multiplexer - <plugin>` does not fit, a RobCo copy's folder is `Multiplexer - <8 hex digits>` instead (a hash of the plugin's name). `Multiplexer_Relinked.tsv` still names the file.
- A copy whose path does not fit even then fails at plan time. Only its plugin stays in the load order, and the compilation runs again, instead of the whole relink failing after export.
- A failed write now names the path and its length.

## Topic responses in PNAM order, TIFC counted (crash in INFO loading)

One launch of the owner's 501-plugin build crashed during play (Buffout 4: `EXCEPTION_ACCESS_VIOLATION` while loading dialogue responses). On the stack were topic `002041BE` (Fallout4.esm), Fallout4.esm's response `0008BA6A` (overridden in the output), and RED.esp's new response `096FBC`, written to Dummy_Plugin_01.esp as `004BDD`. The next launch of the same build ran without a crash.

The writer put a topic's responses in the order they were added, and copied the topic's TIFC (response count) from the winning version. With several compiled plugins in one topic, a response can be written before the response its PNAM (previous INFO) names. xEdit's changelog says the game resolves PNAM when it loads the response, and xEdit sorts responses by PNAM before saving for that reason.

**Fix.**
- The writer orders each topic's responses so that one whose PNAM names another response in the same group comes after it. This is a stable order, and responses without such a PNAM keep their place.
- TIFC is set to the number of responses written under the topic in that plugin.
- A test covers both.

**Follow-up: TIFC is set in the plan.** The first version of this fix corrected TIFC only in the writer, and the plan kept the copied count. The written-content check after export compares the files on disk with the plan, so it rejected the export. The owner's next report showed 147 Export errors ("DIAL … on disk does not match what was compiled: subrecord (TIFC) differs from the plan"). The check worked as intended: the export failed closed and nothing was installed. The compiler now sets each written topic's TIFC to the number of responses placed under it in that output, so the plan and the file agree. The writer's correction remains as a safeguard. A pipeline test compiles responses from two plugins into one topic whose source count differs from the written count, and requires a clean export with the correct TIFC. That test fails with the same error when the plan fix is removed.

That report also shows how often this happened: in that build, 147 topics would otherwise have been written with a response count that did not match their responses.

## Separate runs of a packed array or list were gathered into one (dark player face)

In the owner's 501-plugin build the female player's face was drawn dark, while the body was fine. The written HumanRace [RACE:00013746] had one TTEC (tint template colours) subrecord of 112,168 bytes in its first tint template, and none in the other 1,319. The source (StoryWealth-eXoArmors.esp, which also won before compiling) has one TTEC in each template. With no template colours, the Skin Tone tint has nothing to draw with.

**Cause.** `splitFields` turned every occurrence of a packed array (FormID array, struct array) or repeated list in a record into one field, wherever the occurrences were. `joinFields` then wrote them back as one subrecord at the first one's place. RACE repeats TTEC once per tint template, with other subrecords between them, so every colour ended up in the first template. Every written record goes through split and join, so this happened even though RACE is compiled as the winner's version, unmerged. The written-content check did not catch it, because it compares the files with the plan and the plan already had the gathered field.

**Affected in that build.** 7 RACE records: HumanRace, HumanChildRace, two child races from 1niv_Wasteland_Brats, and three races from 90sgame. A split and join of every record in 14 of the owner's plugins (about 10,500 records) changed only the RACE records with tint data, apart from one TERM whose empty COCT count is not written, which does not change anything.

**Fix.** A packed array or repeated list is one field only while its subrecords follow each other. Each separate run is its own field (`array:TTEC`, `array:TTEC#1`, …) and is written back in its own place. The first run keeps the plain key, so records with one run are split, merged and written as before. A test splits and joins a race with two tint templates and checks every subrecord is in its original place. It fails without the fix. With the fix, all 14 plugins split and join to their exact bytes, apart from the TERM case above.

## Sim Settlements 2 add-on packs never registered once compiled

The owner compared a Papyrus log without a build (with a new addon installed) against one with the build. They differ only by SS2's addon installer: in the build, `SS2_Main.InstallOrUpdateAddon()` hits a None list. SS2's own log (`ss2.0.log`) showed two separate things:

- **The None list belongs to InstituteSettlements2.esp.** That plugin stays in the load order, its masters are only the base game, DLC, Workshop Framework and SS2, and neither output overrides or deletes any of its lists. Its data is read exactly as without a build. The Validation Report already lists it as referring to two of its own records that do not exist. Not caused by the build.
- **The compiled add-on packs never registered.** Those packs are DundeeStoryWealthOutpostPack, DundeeStoryWealthCityPlansPack01 and 02, and StoryWealth-SRD-PlayerHome-CityPlan. SS2 processed and version-checked every pack that stayed in the load order; the four compiled ones appear nowhere in its log, so their city plans would never be offered. Their AddonPackConfiguration records (each the first record, xx000800, of its plugin) and AddonPack quests were written correctly: byte for byte as the source except for the relinked FormIDs. So the registration depends on the pack's own plugin, at run time, in a way no file scan can see, and the Auto-Merger let the plugins compile because nothing named them.

**Fix.** A plugin with a QUST or MISC record whose scripts (VMAD) include `SimSettlementsV2:quests:AddonPack` or `SimSettlementsV2:MiscObjects:AddonPackConfiguration` is an SS2 add-on pack: a Compatibility Required reference that keeps it in the load order. The match ignores a trailing NUL some tools write into the script name (the Dundee packs do), and it looks anywhere in the VMAD, so a pack whose AddonPack script is not the first is still found. Plugins with other scripts are not affected. Tests: a pack without any plugin name in its properties stays, a plugin with another script compiles, and the existing add-on config test now finds both the name in its property and the pack itself.

## Previs IDs that point to no record (previs follow-up 3)

In the owner's addon build, about a dozen plugins were kept out by one ID: Vault111Cryo's previs file (`vis\fallout4.esm\000016d8.uvd`), read in MAIM Redux - ELFX Patch.esp's numbering, holds `03032FD1`, which names a record that plugin does not contain. The translator refused the file, so every plugin that touched the cell stayed in the load order: BloodFixes, the MAIM patches, tloverseershandbook, StoryWealth-eXoteriorPatch, Backpacks of the Commonwealth and others. CovenantHQ01 and NatickBanksExt did the same to further plugins.

Such an ID finds nothing in the game today. The translator now gives each distinct one an ID in the output's own range, above every new record the output holds, so it finds nothing in the output either and the file keeps its distinct entries. The same raw ID gets the same replacement within a file. A light output with no unused ID left still refuses. IDs of records that exist but cannot be expressed in the output (for example a master's record the output does not master) still keep the cell's plugins out, as before. The file's "Previs Numbering" line counts the mapped IDs and names the first three. A test covers a real ID, a missing record (twice) and a master index past the master list. It fails without the change.

## Correction: SS2 add-on packs do compile (keep-out reverted)

The keep-out in "Sim Settlements 2 add-on packs never registered once compiled" above was based on a wrong conclusion, and has been reverted. The owner supplied SS2's scripts (`SS2Main.pex`, `AddonPack.pex`, `AddonPackConfiguration.pex`); their bytecode shows:

- `AddonPackConfiguration` only holds properties (`sAddonFilename`, `MyVersionNumber`, `MyItems`, `MyRemovedItems`); it has no code.
- `SS2Main.RegisterAddonPack(config)` checks the plugin only when `sAddonFilename` is not empty (and F4SE is running): `GetFormFromFile(GetLoadOrderAgnosticFormID(config.GetFormID()), sAddonFilename)` must be the config, otherwise it logs "Addon Config Mismatch" and shows "Addon pack registration failed". With an empty name it does not check.
- Registered packs are tracked by their config record (`RegisteredConfigs01`–`04`, `IsAddonPackRegistered`), never by name. `sAddonFilename` is otherwise only used in log lines (`InstallOrUpdateAddon`).

The Dundee packs set no `sAddonFilename`, so nothing ties them to their plugin. They did not register in the owner's session because their AddonPack quests are not Start Game Enabled in the game as it is: the output carries the winning version of those quests (flags 0, an `LCLD` story event on one), which differs from the packs' own (Start Game Enabled + Run Once, `0x0011`). StoryWealth-SS2AddOnsDelayed.esp, which delays SS2 add-ons, is the plugin that does this, so the same happens without a build.

So: a pack without `sAddonFilename` compiles as any plugin. A pack whose `sAddonFilename` names its own plugin stays out under the existing "script property in a record" rule (Compatibility Required). The planned rewrite: point that property at the output plugin, so the check finds the config where it now lives. Several packs in one output sharing the name is harmless, because registration is per config record.

## SS2 add-on configs: sAddonFilename rewritten to the output

The rewrite planned in the correction above is done. In the reference scan, a script string is Safe (`SS2 add-on config file name`) when all of these hold:
- the script is `SimSettlementsV2:MiscObjects:AddonPackConfiguration`;
- the property is `sAddonFilename`;
- the value names the plugin being scanned;
- the record is one that plugin adds itself.

Any other plugin name in a script property stays Compatibility Required, as before. When such a plugin is compiled, the compiler replaces that one string in the config's VMAD with the output plugin's name before the record enters the plan, so the written-content check compares like with like. It reports this as "Script Property" (Info).

VMAD stores counts, never byte sizes or offsets, so the string may change length; everything else, including data after the scripts (a quest's fragments), is copied unchanged. Names are compared without case and without the trailing NUL some tools write. The replacement only happens when the value is the expected one.

SS2's check is `GetFormFromFile(GetLoadOrderAgnosticFormID(config.GetFormID()), sAddonFilename) == config`. With the output named, it finds the config where it now lives. Registration is per config record, so several packs in one output sharing the name is harmless.

Tests:
- the old script-property test now checks the whole path: the plugin compiles, the exported config names the output, the other properties are unchanged, the export's written-content check has no errors, and a plugin named in another plugin's string array is still kept out;
- a unit test checks the replacement: only the named script's property, only on a matching value, bytes after it kept. This test found that the first version did not read the property names of other scripts, which put the reader out of step.

## Tool configs outside F4SE\Plugins and MCM

Found in build `161126 190218`: Spell/Perk/Item Distributor (SPID) logged `Perk [0x1] (True Damage.esp) FAIL - formID doesn't exist` for `TD_PERK_NPC` and `TD_PERK_Vertibird`. Both records exist, but True Damage.esp was compiled and disabled, so the perks were not given to NPCs. The reference scan read configs only under `F4SE\Plugins` and `MCM`. SPID reads `Data\*_DISTR.ini` and Base Object Swapper reads `Data\*_SWAP.ini`; neither file was scanned, so nothing kept the plugin or rewrote the line.

The scan now also reads:
- `Data\*_DISTR.ini` and `Data\*_SWAP.ini`. The asset index keeps these two Data-root patterns, so they can be found and relinked. Other Data-root files (mod manager lists such as Vortex's deployment JSON, readmes) are not configs and are left alone.
- INI, JSON and TOML files in any other folder, except the game's own asset folders, `Tools\`, `fomod\`, `bcr\` (handled by name) and this app's `Multiplexer Reports\`. This covers tools that read a folder of their own, such as Pip-Boy Tabs.

The written form `0x<FormID>~Plugin.esp` (SPID, Base Object Swapper) is now a FormID pair, like X-Cell's `0x<FormID>:Plugin.esp`. Each pair is rewritten to the output plugin and the record's new FormID. A plain mention without a FormID stays Unknown and keeps the plugin.

A FormID written after the name must also end the word. Before this change, the SPID filter `True Damage.esp|ActorTypeNPC` would have been read as FormID `AC`.

Test: `references_tool_configs_in_data_are_rewritten` covers a SPID line with filters, a SWAP line and a tool-folder INI. All three are rewritten in the export, and lines naming other plugins are unchanged.

**File-name case (build `161126 223443`).** The rewritten copies were written with lowercase names (`capitalbosthescribe_distr.ini`, `true_damage_distr.ini`). The output mod overrides the original, so Vortex deployed the lowercase name. SPID and Base Object Swapper find their files by `_DISTR` / `_SWAP` in capitals, so they skipped every rewritten file: SPID's log no longer listed `CapitalBOSTheScribe_DISTR.ini` or `True Damage_DISTR.ini`. A rewritten copy now takes its original's file name as spelled on disk (`ReferenceScanner::originalSpelling`), for every relinked file. Folders keep the index's lowercase spelling, as no tool matches folders by case. The manifest (`Multiplexer_Relinked.tsv`) records the spelled name and is read without regard to case, so a copy an earlier build wrote in lowercase is still recognised as this app's. When the copy is moved into place it replaces that earlier copy. The test now requires `ModS_DISTR.ini` and `ModS_SWAP.ini` spelled exactly as their originals; the other relink tests find copies whatever their case.

## Previs files with no IDs (previs follow-up 2)

In every recent build, Diamond City's previs file (`vis\fallout4.esm\00000fe1.uvd`) kept three plugins in the load order: DiamondCity-PreVis.esp, DiamondCityAmbience.esl and StoryWealthLocation-DiamondCity.esp. The reported cause was "its layout is not recognised (its ID table (0 IDs at offset 0) does not fit in the file)". The file is valid: its header lists no IDs and has no ID table, so the offset is 0.

The reader now accepts a file whose ID count is 0, whatever its table offset. Such a file has nothing read in a plugin's numbering, so it reads the same whichever plugin holds the cell. The translator finds nothing to change and writes no copy, so the game uses the original file. A file that lists IDs still needs a table that fits in the file.

Tests:
- the format test reads an empty file as recognised with no IDs;
- a pipeline test compiles the plugin that holds a cell whose previs file is empty, and checks that no copy is written.

Both fail without the change.

Previs follow-up 1 remains: settle in game whether translating .uvd files is needed at all. That needs the owner to compare America Rising 2 cells in a build with "Translate previs files" turned off against one with it on.

## Cell configuration merge (cells in outputs)

New option `mergeCellConfig` (Compilation page "Merge cell configuration", CLI `--merge-cell-config`), off by default, so builds made without it are unchanged. It runs after cell inheritance, for each CELL the build writes to an output. It skips:
- cells whose written version is partial (flag 0x4000);
- cells the inheritance guard keeps out;
- cells with a single version.

Over the versions that load today up to the written one (partial versions supply nothing):
- **Fields** MHDT, EDID, XCLL, XLCN, XCMO, XEZN, XCAS, XCIM, XGDR, XCCM, XCWT, XWCU (with XWCN), XCLW, XILW and LTMP take the last version whose value is set and differs from the defining plugin's (`chain[0]`). If that is the written version itself, nothing changes. A field the written version lacks goes where the source version has it: after the nearest field before it that the written version has, else before the nearest one after it.
- **XCLR** (regions): the written version's list plus every region another version lists, without duplicates and skipping null entries. If the written version has no list, one is placed the same way as other added fields. Build `161126 223443` (one cell, `0000E077`) appended it at the end of the record instead, after XPRI; that is fixed.
- **CELL DATA flags**, bit by bit (xEdit's FO4 definition): Has Water (1), Can't Travel From Here (2), No LOD Water (3), Public Area (5), Hand Changed (6), Show Sky (7), Use Sky Lighting (8), Sunlight Shadows (11), Distant LOD only (12), Player Followers Can't Travel Here (13).
- **Record header flags**: Off Limits (17) and Can't Wait (19). Bit numbers are from xEdit's `wbDefinitionsFO4.pas` CELL definition, which also lists No Pre Vis (7), Persistent (10), Partial Form (14) and Compressed (18). Those four are never changed.

Never touched: PCMB, XCRI, XPRI, VISI, RVIS and the record's identity. Values are compared on their normalized form (bytes with FormIDs as FormKeys), so the same record written in two plugins' numbering counts as equal. Each cell changed gets one "Cell Configuration" Info line naming each field and the plugin it came from. A cell whose versions cannot be compared gets a Warning and is written as it was.

Test `cell_configuration_merge_takes_the_last_real_change` has three versions of a cell: Base.esm, which stays and defines it; ModP.esp; and ModL.esp, the winner. ModP changes lighting, location, Public Area and Off Limits, and adds a region. ModL repeats Base's values and has previs data. With the option on, the written cell has ModP's changes, both regions and ModL's XPRI. ModL has no region list, so the merged list is added, and the test checks that it and the location come before XPRI, as in the sources. With the option off, the cell is ModL's version as it is. Both exports pass the written-content check.

## FormIDs past the master list; raw source values (17 Nov 2026)

Reported: `just59WA_PerkCertifikateWaterMaster1 [BOOK]` INAM, "FormID 050026F5 uses a master index beyond the
master list; the game reads it as none, and Dummy_Plugin_03.esp writes it as none", attributed to
CollectorsAsylumPatch.esp.

**What the files hold.** just59_Wasteland-Architect-Add03.esp has 4 masters (00-03); its own records are
04xxxxxx (BOOK 040026FC, STAT 040026F5), but its INAM, YNAM and FIMD are written with index 05. The two
patches store valid references to the same record (CollectorsAsylumComplexSorter.esp 080026F5, master 08;
CollectorsAsylumPatch.esp 0E0026F5, master 0E).

**What an index past the master list means.** xEdit, `Core/wbImplementation.pas`,
`TwbFile.FileFileIDtoLoadOrderFileID`: an index below the master count is that master; anything else is the
file itself (`GetResolvedLoadOrderFileID`). Fallout 4 uses this simple layout (not the "complex" FileID of later
games). `Session::resolve` reads it the same way, so 050026F5 in just59 is just59's own STAT 0026F5, which
exists; xEdit shows it as `[STAT:8B0026F5]` in all three plugins. The output was already right: Dummy_Plugin_03's
book points INAM to its copy of that STAT (E60019DC), YNAM and FIMD likewise. Only the note was wrong: it
claimed "reads as none / writes as none" for every such FormID, and named the record's winner instead of the
plugin that stores the value. Not verified in game; xEdit models the engine and the app follows xEdit.

**Changes.**
- The note says what the plugin stores and what it reads as: "FormID 050026F5 in just59_…esp uses master index
  05, past its master list (4 masters): it is read as that plugin's own record 0026F5, as xEdit reads it, and
  that record exists; Dummy_Plugin_03.esp points to that record". When the own record does not exist the note
  says so, and the reference is handled as a missing record (Broken in Source).
- Every described reference keeps the 32-bit value its source plugin stored, with that plugin
  (`NormSub::rawRefs`: offset, value, plugin), through packed-array split and join and the build cache
  (format 8). It is evidence only: output FormIDs are always derived from the resolved record and the
  output's own master list, never copied from the raw value (the same index can name another plugin there).
  It is not part of equality, so merges compare references as before.
- Broken in Source messages show the stored value: "… refers to 00894A in T-60 Equipment.esp
  (StrengthInSteel_MPAM-T60E.esp stores 0E00894A), which does not exist …".

Test: `formid_past_the_master_list_names_the_plugin_itself` (a 1-master plugin storing 02000800 for its own
keyword): the output points to the keyword's copy (not 0, not another master), an ordinary own reference and a
Fallout4.esm reference are unchanged, the raw value and its plugin survive compilation, the note is correct,
and a past-the-list value whose own record does not exist shows its raw value under Broken in Source.

**References that cannot be written faithfully: kept out by default (fail closed).** Until now the Rewrite
stage (since bfa7ecd) wrote a reference whose master is missing, or to a record a compiled plugin does not
contain, as none, with a Broken in Source warning: 250 in build 171126 210605, for example three keywords of
Armor_Power_T60_Torso from StrengthInSteel_T60E/MPAM, which point to object IDs above FFF in the ESL-flagged
T-60 Equipment.esp. Whether the game reads those as none is not verified (xEdit cannot resolve them either).

Copying the raw value instead is not faithful: its first byte is a position in the source plugin's master
list and names another plugin in an output's list; the plugin of a missing master cannot be added (the game
would not start); and a compiled plugin's records can no longer be referenced once it is switched off. A
reference to a plugin that stays in the load order was already written exactly (same plugin and object ID,
re-indexed), dangling or not.

Now, by default, the plugin that **stores** such a reference (from its raw value; the winner when unknown) is
kept out of compilation, so it stays in the load order and the game reads its own bytes unchanged: *Kept Out
Automatically: Broken reference: … (X.esp stores 0E00894A) …*. Only that plugin, not every plugin editing the
record; the compilation runs again without it. The opt-in **Write broken references as null** (Compilation
page; CLI `--broken-references-as-null`; part of the settings hash) restores the earlier behaviour, labelled
lossy, each reference listed under Broken in Source.

Test: `references_broken_in_the_source_keep_their_plugin_out_unless_written_as_null` (default: kept out with
the stored value in the reason, nothing written for it, other plugins still compile; opt-in: written as null
and reported); the past-the-master-list test checks both modes too.

## xEdit "Check for Errors" on the outputs (17 Nov 2026)

The user ran xEdit's check on Dummy_Plugin_01–04 and Multiplexer_Patch. Most reports are also present
when xEdit loads the source plugins, so they come from the sources: localized string IDs in an
unlocalized plugin (aSW Faction Addon patch), CONT NTRM after PRPS, trailing MO2F, face morph and
light-radius warnings, NAVM unused data, VMAD property types. Two came from the app:

- **A field a contributor adds was placed before the winner's own fields that xEdit puts ahead of
  it.** In Minuteman hats (ARMO 000316D4), one plugin adds APPR after FNAM and the winner adds DAMA,
  but the output had `FNAM APPR DAMA`. xEdit expects `... DATA FNAM DAMA CURV TNAM APPR OBTE ...`.
  The merge now uses xEdit's member order for each record type, which `tools/gen_subrecord_order.py`
  generates from wbDefinitionsFO4.pas into `src/core/esp/SubrecordOrder.inc`. When a field is
  inserted, it steps past the winner's fields that come earlier in that order. Fields a version
  already holds are never reordered.
- **IPDS PNAM entries were joined into one subrecord.** xEdit defines the field as
  `wbRArrayS(wbStructSK(PNAM, [0], [material, impact]))`, one 8-byte PNAM per entry. It was
  described as a packed array, so a merged IPDS wrote one 16/24/… byte PNAM. PNAM is now a list keyed
  by material, one subrecord per entry. The build cache format moved to 9.
- **Merged keyed lists wrote the base entries twice** (found while testing the IPDS change). When a
  keyed list was merged, `mergeList` started from the base items and then appended the merged items,
  which include the base ones. In the reviewed outputs, 21 FACT records had duplicate XNAM relations;
  NPC factions and perks use the same path. The merged list now holds only the merged items. The IPDS
  test covers it.

## Cell configuration merge: worldspaces and winners that stay (18 Nov 2026)

With `mergeCellConfig` on:

- **Worldspaces.** Each WRLD written to an output (merged, or copied to hold compiled cells) takes the
  last real change of MHDT, XWEM, ICON, XEZN, CNAM, LTMP, XLCN, NAM2, NAM3 and ZNAM, with the same rule as
  cells: the last version whose value is set and differs from the defining plugin's. WNAM and PNAM (the
  parent worldspace and what is taken from it) are never changed. There are no worldspace flags,
  regions or partial versions to handle.
- **Winners that stay.** A CELL or WRLD that no output writes has more than one version and a winning
  version from a plugin that stays. It is taken in as the game loads it now and merged the same way. One
  whose merge (and, for cells with compiled versions under them, the cell inheritance pass) changes
  nothing is dropped again. A kept one is written:
  - to the patch, which loads last. An exterior cell goes into the same patch plugin as its worldspace,
    so the worldspace is written too: merged, or the game's current version.
  - to the output that already holds its worldspace, for an exterior cell whose worldspace an output
    writes. A plugin holds a cell only with its worldspace, and outputs also load after every plugin
    that stays.
- **Previs files.** Writing such a cell makes the plugin holding it the one the game reads the cell's
  own previs file in. The file's records are read in today's numbering before allocation and become
  masters of that plugin. The file is then translated as for compiled cells (P2b). A file that cannot
  be read, names a compiled record no output writes, or fails to translate leaves the cell out. Failing
  to translate is an Error on the cell, so the next validation round leaves it out, as for patch
  records.
- **Partial winners** are left as they are. A cell the inheritance pass cannot handle is dropped
  quietly: it loads as it would have without the option.

Each record written this way gets an Info line ("Cell Configuration") saying where it went, beside the
existing line listing the fields taken. Test `cell_configuration_merge_writes_cells_whose_winner_stays`
covers three setups:
- an interior cell, a worldspace and an exterior cell whose winners stay: patched, the cell with its
  worldspace;
- a cell nothing changed: not written;
- the same cell and worldspace held by an output because a compiled plugin places a reference there:
  merged in the output.

The exported plugins pass the written-content and layout checks.

## Partial structs described from complete xEdit layouts (18 Nov 2026)

WEAP DNAM, WEAP FNAM, WEAP CRDT, HAZD DNAM, STAT DNAM and ACTI RADR were partial structs: the decoder described their FormID slots and some number ranges, and treated the rest as undescribed bytes (kept exactly as written, Red in the compatibility analysis). The value layer generated from xEdit gives each of them a complete layout whose FormID members sit at exactly the decoder's slots, so the bytes between are numbers, flags and unused values. They are now described up to the layout's size; longer subrecords keep their extra bytes undescribed. Nothing new is rewritten (no FormIDs were added), so compiled output is byte-identical for these fields; the change lets conflict analysis and the compatibility patch plan compare them member by member. The definitions' fingerprint and the build cache format (14) change, so the next scan decodes again. Checked on the owner's outputs: 20,008 records, all at the layout's size, none with undescribed bytes left.

## Large references kept as the game uses them (19 Nov 2026)

**Evidence.** In the owner's build of 18 Nov the outputs wrote 22 worldspaces, none with large references (RNAM): their winners stay in the load order and have none. FasterStartup's audit at game data ready listed 117,098 large references in 50 worlds, against 101,308 before compiling, all valid. If the game added up every plugin's RNAM, compiling (which removes plugins and adds none) could only lower that number. It rose, so a later plugin's list replaces an earlier one, and compiling the plugin that supplied the list let an older, larger list (the base game's or another master's) take over. Large references that later plugins have moved or disabled are what the "large reference bug" shows as distant objects.

**Rule** (part of the cell configuration merge). For each worldspace with more than one version, the list in force is worked out today and after compiling (the versions that stay, then the written worldspace, which loads last), in both readings the sources leave open: the last plugin with any RNAM, or the last RNAM of each cell.
- Same after compiling: nothing changes.
- Different, and both readings agree on today's list: the written worldspace carries exactly today's RNAM (from the plugin that supplies it, translated to the outputs), and the result is checked to reproduce today's list in both readings. Validation Report: "Large References", Info, with the cells, references and the plugin it came from.
- Different, and the readings disagree on today's list: left as it is, with a warning.
- A list naming references of more than 128 plugins is left as it is with a warning (it would add too many masters).

**Tests:** `large_references_in_force_are_kept_when_their_plugin_compiles` (export, read back, translated FormIDs, written-content check; it fails without the rule) and `large_references_left_as_they_are_when_today_is_ambiguous`.

**To confirm in game:** FasterStartup's "Large-reference audit" count should return close to the pre-compile number.

## "0xID~Plugin" before "Plugin|ID" in tool configs (19 Nov 2026)

**Found in the owner's build of 18 Nov.** `vehicleoverhaulcontinued_swap.ini` kept Atomic World.esp and VehicleOverhaulContinued.esp out with "overlapping changes". A Base Object Swapper line reads `0xABC~A.esp|0xDEF~B.esp`: the `|` separates the original from the replacement, and each FormID is written before its plugin with `~`. The reference reader looked for RobCo's `Plugin|FormID` first, so it read `A.esp|0xDEF`: B's FormID as if it were A's, and A's own FormID (ABC) not at all. When both plugins compiled, the two changes to DEF overlapped and the check kept both plugins out. When only A compiled, A's FormID would have stayed unchanged, and DEF would have been rewritten when A happened to have a record with that number. The Base Object Swapper's results before and after compiling were the same (551 swaps, the same 6,056 failures), so no such line was rewritten wrongly in that build.

**Fix.** A FormID written before the name (`0x…~Plugin` or `0x…:Plugin`) is read first. A `|FormID` after a name counts only when it is not followed by `~` (then it is the next plugin's). RobCo's `A.esp|812:B.esp|800` reads as before. Test: `references_tool_configs_in_data_are_rewritten` now swaps a compiled plugin's record for a base game one as well (`0x812~ModS.esp|0x2F1F~Fallout4.esm`); it fails with the old reader.

## Plugin name and FormID pairs: evidence report (19 Nov 2026)

**Why.** In the owner's build of 18 Nov, 170 plugins (212 with Creation Club content) stayed out under "script property in a record". Nearly all of them are named by Sim Settlements 2 structs that hold a plugin name and a FormID together (`UniversalForm`, `CityPlanLayout` and others: `{iFormID: Int, sPluginName: String}`). Rewriting such a pair (the output's name and the record's new FormID, together) is safe only if no script uses either member for anything but looking the record up, checking the plugin is installed, or logging. Nothing proves that yet, so the pairs still keep their plugins out. This check collects the evidence; it changes nothing that is compiled.

**What is read.**
- Records: every script property struct with an `sPluginName` string naming an active plugin and an Int member `iFormID` (also in struct arrays).
- Scripts: every compiled script in the load order. A struct member read (`struct_get`) is followed like a property: through copies, into `Game.GetFormFromFile` (recording what the other argument was), `Game.IsPluginInstalled`, text joined with `strcat`, comparisons, `array_findstruct` look-ups and calls. Member writes (`struct_set`) are listed.

**How each read is judged.** Kept (a rewrite keeps it working): `GetFormFromFile(iFormID, sPluginName)` with both members from the same struct, `IsPluginInstalled(sPluginName)`, a member or text joined from it passed to a logging call (by its name: trace, log, print, notification, message box), a member written by the script. Everything else is listed as not kept: a member compared, looked up by value, passed to another function, or used with a FormID or name from elsewhere. A script that cannot be read back and mentions either member makes the evidence incomplete.

**Where to see it.** Advanced Users Auto-Merger Report (HTML, TXT, JSON): "Plugin name and FormID pairs (evidence, report only)" with the verdict, the script properties holding pairs, the plugins kept out by nothing but pairs, and every read with its use. The log has one summary line. The rewrite itself is only worth building when the owner's report says "Clean" (or the reads not kept are understood).

**Tests:** `pair_members_followed_through_a_script` and `pair_evidence_reports_how_scripts_use_the_pairs` (clean, and not clean when the script compares the name).

## Unused masters and placeholders (20 Nov 2026)

**Why.** A plugin that stays in the load order keeps every master it lists in the load order too. Patches often list masters they do not use (`DEPENDENCY_SCENARIOS.md`, scenario 4), and each such master stayed out of compilation for nothing.

**Proof that a master is unused** (`DependencyEngine::mastersInUse`, per plugin, read from the plugin file). A master counts as used when any record of the plugin:
- overrides one of its records (the record's FormID), or sits in a group of one (World, Cell, Topic or Quest Children labels);
- has a FormID naming it in a place the definitions locate FormIDs (`formIdSlots`), or may (`probableSlots`);
- has, in a subrecord with data the definitions do not describe, any byte equal to the master's index (it could be the top byte of a FormID naming it).

A plugin that does not read counts as using all its masters. Nothing is guessed: only a master no part of the plugin can name is unused.

**Rule.** For each plugin that compiles so far, the plugins that stay and list it are split into users and non-users. Any user keeps it in the load order, as before. Only non-users: with **Placeholders for unused masters** off (default), it stays, with the reason saying it could compile; on, it compiles and gets an archive loader (an empty light plugin with its name, master flag kept), with or without archives. So placeholders need what archive loaders need: Mod Organizer 2 with the output folder inside the mods folder. Elsewhere the master stays and the reason says why. The compiler writes an Error if a placeholder is needed where archive loaders are not written (eligibility prevents this).

**Reporting.** Dependency Report: "Unused Master" (Info) for each pair, with what happened to the master. Validation Report: "Master Placeholders" (Info) for each placeholder written, naming the plugins it keeps loading. Plugins page: the master's reasons.

**Test:** `unused_masters_reported_and_given_placeholders` (off; on with the export, the placeholder's header and plugins.txt order; the package output; a plugin overriding the master's record; a plugin with an undescribed byte equal to the master's index).

## What plugins that stay hold back (20 Nov 2026)

**Why.** Plugins kept in the load order only as masters of a plugin that stays were listed with "Required as a master by ..." but nothing showed which plugin that stays was costing the most.

**Computed** in the eligibility pass, after masters are pinned. A *root* is an active plugin that stays for its own reasons (not only as a master). From each root, the walk follows the masters that keep plugins in the load order (a master with a placeholder is not kept) through pinned plugins, and stops at other roots. A pinned plugin reached from exactly one root is held back by that root alone: it would compile if the root did (`PluginInfo::holdsBack`). One reached from several roots counts as shared for each (`sharedHold`). A root reached from another root is kept by it (`heldBy`); its own list is then empty, because it would stay anyway.

**Shown:** Plugins page, chip **Holding Back** (column "Would Also Compile") and the plugin details; Dependency Report (HTML, TXT) "What plugins that stay hold back"; JSON `holdsBack`, `sharedHold`, `heldBy` per plugin; database columns `holds_back`, `holds_back_names`, `held_by`.

**Test:** `plugins_that_stay_report_what_they_hold_back` (a chain of two masters, a shared master, a root kept by another root).

## Compiled plugins never return to the load order unasked (20 Nov 2026)

**Risk.** A plugin the last build compiled is switched off, and saves made since hold its records under the outputs' FormIDs. When the next build could not compile it (a new or updated plugin that stays lists it as a master, the mod gained an unsupported record type, a check kept it out), it silently returned to the load order: the outputs no longer held its records, so those saves lost what they used of it.

**Rule.** After the last compile round, every plugin that is switched off because the last build compiled it (`reactivated`) and is not compiled now stops the compilation with a **Returning Plugins** error, naming it and its reasons (for a pinned master: the plugin that needs it). Not stopped: plugins the user excluded, patch-only builds, and plugins in `CompileOptions::allowReturn` (Warning instead). The GUI asks which may return when a compile stops for this (saved with the settings); the CLI takes `--allow-return PLUGIN`.

**Test:** `compiled_plugins_do_not_return_to_the_load_order_unasked` (stops, names the new plugin that needs it; compiles once allowed). The existing earlier-build tests (rebuild after switching over, a plugin the user excludes) still pass.

## Save-safe rebuilds (20 Nov 2026)

**Risks found.**
- A record of the previous build that gained a reference to a new record moved to the new record's output when that was later (outputs only reference earlier ones), getting a new FormID. Reported as a FormID Stability *warning* only.
- An output that switched between light and full (the Light outputs setting changed, or the new-record count crossed the light range) kept every object ID, so nothing was reported, but the game gives a light plugin's records other FormIDs than a full plugin's: saves lost all of them silently.

**Rules.**
- **Append-only placement.** New records that records of the previous build reference (directly or through other new records) go into the same output as those records, or an earlier one; a light output takes them only while it stays within the light range. Then the existing dependency rule moves nothing that need not move.
- **Light state kept.** An output that the previous build wrote (read from the installed output plugin) keeps its light or full state: light while it fits and has no new cells or worldspaces, full otherwise. A forced switch marks every record of the previous build in it as changed (FormID Stability warning); keeping a state the setting would change is an Info.
- **Stop and ask.** When the previous build is in use (its outputs enabled, or plugins it compiled switched off) and any record it placed would get another FormID, compiling stops with a FormID Stability error. `CompileOptions::acceptFormIdChanges` (Compilation page dialog, `--accept-formid-changes`; never saved) turns it into a warning for that build.

**Test:** `rebuilds_keep_the_formids_of_the_build_in_use`: build 1 with light outputs and allocation rules is switched over; ModG's form list then names a new keyword, which goes beside the list instead of moving it, and the outputs stay light with the setting off; build 3 with fewer outputs stops, and compiles once accepted. With the placement rule switched off the test fails (the list moves and the build stops), so it covers the rule.

## New quests, dialogue and NPCs: the advanced switch (20 Nov 2026)

**Where things stood.** New quests (Q1–Q3), dialogue with its voice files (D1–D3) and new NPCs with their FaceGen (N1–N2) have compiled by default since builds 58–63, with 0 errors in those builds. The stage table's "Not planned" row and the catalogue notes saying voice relocation is not implemented, dialogue is not compiled, and FaceGen keeps NPCs out were out of date and are corrected.

**What compiling them involves** (all implemented):
- new FormIDs in the outputs, with every reference rewritten through the field definitions (quest stages, objectives and aliases as one region; quest, alias, dialogue and scene script data decoded in full);
- topics, responses and scenes written in their quest's and topic's groups (with containers where needed), the quest in the same output as its dialogue;
- `seq\<output>.seq` for start-game-enabled quests;
- voice files copied to `sound\voice\<output>\<voice type>\<new FormID>_*` and FaceGen to the output's folders under the new FormID (the face mesh keeps naming its textures by their original path, which stays installed);
- scripts and configs naming the plugin, checked like every filename reference (the Auto-Merger rewrites what can be rewritten).

**Remaining risks**, why it is worth a switch:
- Running quests, their aliases and script state in a save are tied to the quest's FormID: a save made before compiling loses them (as for every compiled record: start a new game; save-safe rebuilds keep FormIDs from then on).
- The copied face mesh needs the original mod's face textures to stay installed.
- Quest-heavy mods are where a mistake costs the most: a broken quest can stop a playthrough.

**Decision.** Keep it, with the switch **Compile new quests, dialogue and NPCs** (Compilation page, Advanced; `CompileOptions::compileNewQuestsAndNpcs`, CLI `--no-new-quests-npcs`). On by default, because builds in use rely on it: defaulting it off would return every such plugin to the load order (pin-back protection would stop the build until each is allowed back). The **Safest** preset turns it off. Off: a plugin adding new QUST, DIAL, INFO, SCEN, DLBR, DLVW or NPC_ records stays in the load order, with the types and counts in its reason; overrides of those types still compile (no new FormIDs, no voice or FaceGen paths). The setting is part of the settings a build is checked against.

**Test:** `new_quests_and_npcs_follow_their_switch` (a new quest and an override of it, switch on and off).

## Named constants: joined text, returning functions, Auto property defaults (20 Nov 2026)

**Found in the owner's Dependency Report of 18 Nov.** 16 plugins stayed out under "constant property read by GetFormFromFile" and 2 under "Auto property default":
- 13 because `TCMag_CoreScript.ScanModules` joins the constant into text (`strcat`): any join counted as an unknown use;
- 2 (Mutations, Ghoulification) because `API.GetPluginName()` returns the constant: the return counted as an unknown use, and its callers were never looked at;
- 1 (Challenges) because the constant is passed to a static function (cross-script arguments, next);
- 2 because an Auto property's default could be set by the plugin's script data, "which this app does not check yet".

**Changes.**
- The Papyrus reader follows text joined from any property (`strcat`), as it already did for struct members; the join itself is not a use.
- A constant's reads now include text joined from it (only logging or messages, by the called function's name, counts as harmless, as for SS2 pairs), and, for a function that returns it, the reads of that function's result by its callers (up to 4 levels). Each lookup is checked against the script that declares the member it reads (the constant, or the returning function).
- An Auto property default used for lookups in its own script: those lookups carry the rewrite (as for any variable); the property itself is Safe when no other script reads it, and Compatibility Required, naming the reader, when one does. A record that sets the property to the plugin's own name is a reference of its own (script property in a record), so the record side was never unchecked.

**Tests:** `references_named_constants_joined_or_returned` (logged join: rewritable; join passed to other code: unknown; returned through `API.GetPluginName()` to a presence check: rewritable) and `references_auto_property_defaults_by_their_readers`.

## Plugin INIs carried into the output (20 Nov 2026)

**Found in the owner's Dependency Report of 18 Nov:** 9 plugins stayed out because of `Data\<plugin>.ini` (TrueGrass, CustomCamera, StoryWealth Pip-Boy settings, NightTimeGodRays and others): the game reads a plugin's INI only while that plugin is active.

**Rule** (`engine/PluginIni`). The reference is Safe; the compiler carries the settings:
- **Export:** the compiled plugins' INI settings, in load order, go into the last output's own INI (`Data\<output>.ini`), which the game reads while that output is loaded. Settings outside any section are left out (the game does not read them). INIs this app wrote for other outputs are removed.
- **Precedence check** (every compile round): the final value of every setting is worked out today (every active plugin's INI in load order) and after compiling (the INIs of plugins that stay, then the output's, which loads last). A compiled plugin that sets a setting whose final value would change stays in the load order (Kept Out Automatically: Plugin INI, naming the plugin that sets it later), and the compilation runs again.

**Tests:** `plugin_inis_are_carried_into_the_output` (alone: carried; a later plugin that stays setting the same value: carried; another value: kept out with the reason) and `references_plugin_ini_is_carried` (was `references_plugin_ini_keeps_the_plugin`).

## Plugin names passed to other scripts' functions (20 Nov 2026)

**Found in the owner's Dependency Report of 18 Nov:** about 9 plugins stayed out (Unknown) because a script passes the plugin's name to a function: Faction Workshop Manager 2's MCM and FCOM Failsafe call their own global functions by their script name (`FactionPatch_FWM2MCM.BuildHamlet(...)`), which the flow did not follow (only calls on `self` were); Transfer Settlements (`GetPluginIndex`), IPARR (`system:game.IsModLoaded`) and Challenges pass it to another script.

**Changes.**
- A global function of the script itself called by its script name, or a method called on a variable of the script's own type, is followed like a call on `self` (into its parameter; a paired lookup there takes its FormID from the call site).
- Every callable function gets a summary of where each of its String parameters goes (lookups, presence checks, logs, other uses, further calls), and the functions that pass two parameters straight to `Game.GetFormFromFile` are listed. A name passed to another script's function (a static call, or a method on a variable whose script type is known) is recorded with the callee, the argument and the call's constant integers.
- Once every script is read, each such call is followed through the callee's summary (up to 4 levels): a paired lookup with a constant FormID at the call site is rewritable there (the name and that FormID, both in the caller); a presence check is rewritable; only logging is Safe. A lookup with a FormID of the callee's own (shared by every caller) or computed at run time, any other use, or a callee that is not a script in the load order (native or missing) stays Unknown, naming the callee and the use.
- The Auto-Merger's check of each copy matches the copy's calls with the resolved references (the copy alone cannot follow them), reads the new FormID from the copy's call, and requires every other call naming a plugin to be unchanged.

**Tests:** `references_followed_into_other_scripts_functions` (a lookup in another script with the FormID at the call site: rewritable, compiled, exported, and the caller's copy names the output and the new FormID; a presence check in another script; a callee that also returns the name; a callee not in the load order; an own function called by the script's name).

## Review of the 20 Nov changes: three fixes

- **Cross-script calls fail closed.** A plugin name passed to a native function (the game or F4SE implements it: no code), to a function the callee's script does not declare (inherited, or only in another state), or into a parameter that is neither String nor Var was followed into nothing and counted as "does not use it" (Safe). Each is now Unknown, naming the callee and why. Var parameters are followed like String ones. Test: the native case in `references_followed_into_other_scripts_functions`.
- **Plugin INIs with archive settings stay.** The build lists compiled plugins' archives itself; a compiled plugin's INI carried into the output's INI (read after Fallout4Custom.ini and after plugins that stay) could replace that list, so a plugin whose INI sets anything in `[Archive]` stays in the load order (Plugin INI). Test: `references_plugin_ini_is_carried`.
- **Plugins → Holding Back** no longer hides its "Would Also Compile" column (it shared a column position hidden by default in the plain list).

## Master Redirection (20 Nov 2026)

**Rule** (`engine/Redirection`, `DependencyEngine`). This is opt-in (advanced, Mod Organizer 2 only). A plugin that stays and lists masters that compile gets a copy in the output. The copy has the same name, lists the outputs instead of those masters, translates every FormID that names a compiled record, and loads after the outputs.

**Which plugins:** only plugins whose records decode completely (compiled types, no undescribed data, no decode warnings), that are ESP files that no other plugin lists as a master. Analysis checks this per plugin. Version 2 (same day): previs files of cells the copy holds are translated into its numbering, as for the outputs. See `docs/MASTER_REDIRECTION_DESIGN.md`.

**What the copy holds:**
- Its own new records, with their object IDs.
- Overrides nothing later changes, as it has them.
- Overrides that the outputs or a later plugin change are left out, as today. Where one is the container of a kept record, it is written as the game shows it today.

**Fail closed:** copies that cannot be built faithfully are not written, their masters stay, and the build runs again. Export reads each copy back before writing anything. The full rules are in `docs/MASTER_REDIRECTION_DESIGN.md` ("As built").

**Compiler change:** a record that a compiled plugin defines is now always written to the outputs, even when its final version equals a later override by a plugin that stays. Before, it was skipped as identical, which was only reachable through the error path for plugins that stay and override compiled records.

**Tests:** `master_redirection_lets_masters_of_plugins_that_stay_compile` and `master_redirection_writes_cells_as_today_and_leaves_unsafe_plugins_alone`.

## Review of Master Redirection: four fixes

- **Overrides a later compiled plugin repeats.** A record was left out of the copy whenever any later plugin changed it. When that later plugin is compiled and its version equals the redirected plugin's, the compiler writes no override, because it would be identical to a plugin that stays. Leaving the record out of the copy then let an earlier version win. Now only a later plugin that stays, or the outputs holding the record, leave it to others. A container the outputs do not hold is written as the last plugin that stays has it. Test: `master_redirection_light_plugin_several_outputs_and_identical_later_override`. It fails with the old rule.
- **Copies in load order.** Copies were listed after the outputs in plugin-index order. They are now listed in the order the plugins loaded before.
- **A copy that would need another redirected plugin as a master** (through a container's version today) is refused. Both copies load after the outputs, so neither order could be relied on.
- **Apply checks that the copy is what the game loads.** If the original plugin's mod wins over the output mod in Mod Organizer 2, the original would load after the outputs with its compiled master switched off. Apply now refuses, naming the plugin. Test: in `master_redirection_lets_masters_of_plugins_that_stay_compile`.

## Damaged files: readers checked by fuzzing (21 Nov 2026)

**Test:** `readers_survive_damaged_files` feeds every reader of mod files hundreds of deterministic damaged variants of a valid file: flipped bytes, huge or zero sizes and counts, truncation, repeated chunks. Readers covered: plugins (records, compressed records, subrecords, field layouts), BA2 archives (general, plain and compressed), meshes, textures, materials, scripts, previs files, string tables, crash logs and recorder logs. An error is the expected answer. Running out of memory fails the test and names the reader. It takes about 4 seconds in CI.

**Found and fixed:**
- **BA2.** The file count and each file's offset and sizes came from the archive's own table and were allocated as read. A damaged archive could make the app try to allocate gigabytes. The table must now fit in the file. A file's data must lie inside the archive, and its unpacked size must be one its compressed data can hold (zlib expands at most about 1032:1).
- **Meshes (NIF).** The block count was allocated as read; it must now fit in the file. This allocation was added the same day, for texture sets.
- **Previs files (.uvd).** An ID table offset past the end of the file wrapped the fit check around, so the reader read outside the file: a crash on a damaged previs file. AddressSanitizer found it. The offset is now checked first.

The whole test suite also runs clean under AddressSanitizer and UndefinedBehaviorSanitizer.

## Large load orders: speed (21 Nov 2026)

**Benchmark:** `benchmark_large_load_order`, run only with `FO4MX_BENCH=1`. It generates 1,400 plugins with overrides, conflicts, form lists, cells and references, on a base game of up to 1.17 million records (`FO4MX_BENCH_SCALE=11`), about as large as Fallout 4 with its DLC. `FO4MX_TEST_LOG=info` shows the pipeline's own timing lines.

| Stage (1,400 plugins, 1.17 M records) | Before | After |
|---|---|---|
| Scan | 9.2 s | 7.6 s |
| Analyse | 27.0 s | 2.3 s |
| Compile | 4.7 s | 3.9 s |
| Rescan and analyse, nothing changed | 30.8 s | 3.0 s |

**Changes:**
- **Record references are no longer read for base game records no plugin changes.** They name other base game records, which say nothing about mods, and there are about a million of them. Leveled lists are still read, so a loop through one is still found. Record references counted in the Dependency Report drop accordingly.
- **The record reader** keeps a small pool of open handles per file and takes one per read. Reads of the same file now run in parallel; before, every thread queued on one lock per file. Releasing files (before ghosting plugins on Windows) still closes them all. A record size above 256 MB is refused as damage.
- **Scan results are kept when nothing changed.** When the mod space fingerprint, this app's version, the record definitions and the record, asset and reference counts match what the results database was written for, its record tables are kept and only the plugins are written. Otherwise they are written again, with their indexes rebuilt once after the rows rather than row by row. Test: `rescan_keeps_unchanged_scan_results_and_rewrites_changed_ones`.

### Second pass, with archives, loose files and scripts in the benchmark

`FO4MX_BENCH_ASSETS=1` adds base game archives of 150,000 files and, per mod, an archive of 40 files, a script naming the mod (relinked by the Auto-Merger) and 10 loose files. The F4SE archive loader is on, because 1,400 archives do not fit the INI list.

| Stage (1,400 plugins, 1.17 M records, assets) | Before | After |
|---|---|---|
| Scan (first) | 8.8 s | 7.0–7.9 s |
| Analyse | 2.6 s | 1.5–1.8 s |
| Compile | 5.0 s | 3.4–3.6 s |
| Export | 5.4 s | 1.8–2.3 s |
| Rescan and analyse, nothing changed | 3.3 s | 2.9–3.1 s |

**Changes:**
- **Export: relinked copies** looked up each file in the output folder by listing the folder, and a fresh export lists it in full for every file, which takes quadratic time (4.1 s for 1,400 scripts). The folder is now indexed once (0.7 s). `PathLookup` (util/Text) does the same for Apply's checks of relinked copies and Mod Organizer 2's visibility check, which compared every file against every enabled mod.
- **Build cache:** each lookup and store prepared a new SQL statement (about 82,000 of each per compile). Statements are now prepared once. Entries (conflicts, merges, references, plugin indexes) are encoded and compressed on every thread, then stored in one transaction.
- **Scan: record order.** About a million 64-byte records were sorted directly. Now small (key, position) entries are sorted and each record is moved once.
- **Results database:** the bulk write uses a 128 MB page cache, back to the default afterwards. The two Editor ID indexes are dropped: the app searches Editor IDs by substring, which no index serves, and the Forms lookup scans either way. They cost about a second per million rows. Quick search over a million records takes 100–150 ms per query either way.

## New cells with precombine data, stage PC1 (read only)

The first stage of `docs/PRECOMBINED_CELLS_DESIGN.md`. For every new cell that keeps its plugin out for its precombine or previs data, a **Precombined Cell Check** row (Info) says whether its files could move under an output's name and the cell's new FormID. It reports:
- interior or exterior;
- `- Geometry.csg` or `.cdx` installed;
- the meshes `XCRI` names that are installed, with their physics meshes;
- whether each mesh read names the cell's FormID in its string table (its root node);
- whether the previs file is its own and readable.

A summary row counts the cells and plugins stage PC2 would free. The file-name question is settled by earlier evidence: precombined meshes use the cell's FormID with load order byte 00 under the cell's plugin's folder (P2a). Nothing changes what compiles. The next real build's rows decide PC2.

## Cell offset cache folders

`Data\CellOffsetCache\<plugin>\` counted as an *Unknown* folder named after the plugin, and kept it out. In a real report of December, 292 of the 746 plugins kept out had such a folder, and for 140 it was the only reason. The F4SE plugin Cell Offset Generator makes them while the game runs, for every plugin loaded: its DLL's messages name the steps (cell offsets created per plugin file, saved to a file, checked with a file hash), and all 292 folders lay loose in `Data`, in no mod. They are now **Safe**. The owner, who uses it, confirmed it: the DLL scans the current load order at each start-up and makes the files again when needed, so the folders say nothing about whether a plugin can be compiled. Any other tool's folder named after a plugin still counts as Unknown.

## Long leveled lists

The game keeps a leveled list's length in one byte. Ten functions of 1.10.163 read or write it, and F4SE plugins that edit lists do too, so 255 entries is a limit of the game's data, not a setting. (Decompiled game: `TESLeveledList::CalculateCurrentForm`, `CalculateCurrentFormList`, `InsertLeveledEntry`, `HasObject`.)

**How it picks.** Normally one entry: all entries of the highest level reached are equally likely, or, with *Calculate from all levels*, all entries up to the player's level. An entry that is a leveled list is then asked in turn. *Use All* lists give every entry up to the player's level, in order.

**What is written** (`splitLeveledList`):
- One-entry lists: the entries of a level go into a sub-list, and the main list names it as many times as keeps that level's share. More than 255 in one level: several sub-lists of equal size. Entries in a sub-list have level 1; the main list's entry holds the real level.
- *Use All* lists: the last entries go into *Use All* sub-lists, each named once.
- The main list has about 200 entries. Adding to a list in game (scripts, RobCo Patcher) needs free places: the game does not check for 255.
- The sub-lists are new records of an output. They are in no plugin, so the FormID map names them by their leveled list, in `#sublist` lines that only the next build reads: a rebuild gives them the same FormIDs, and every other record keeps its own. For lists the conflict resolution patch merges, they are in an output that the patch has as a master.

**What differs from one long list:** in lists that use all levels, the levels' shares are whole entries of about 200, so an item's chance moves by 1 to 8% on average (measured on made-up lists of 280 to 340 entries), and one that is alone at its level can come up about half as often again. What a script adds counts for a little more (the main list is shorter), and something that removes an item by name does not find it in a sub-list.

**RobCo Patcher instead?** Its leveled list INIs (source read December 2026) cannot replace the merge: it keeps to 255 entries too and skips the rest; it edits item lists only, not NPC lists; what it adds has no owner or condition (`COED`); and every player would need F4SE and RobCo Patcher for their version of the game. It works on top of a build: it adds to the merged list at start-up.

**An F4SE plugin instead?** It would have to replace those functions for each version of the game, and other plugins would still read one byte.
