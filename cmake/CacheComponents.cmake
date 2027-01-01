# What each build-cache component's results depend on, for its code fingerprint (cmake/CacheFingerprint.cmake).
#
# A cached result is reused only while the code that produced it is unchanged: the fingerprint of the files
# listed here is part of the component's version, so editing any of them invalidates that component (and only
# it). Paths are relative to src/core. A file in a list that includes another project file which is neither
# listed nor a boundary stops the build: add the file (when its code can change the result) or a boundary
# (when it cannot, with the reason).

# Every component: reading plugins and records, the record definitions, the session, what the cache stores and
# how its entries are keyed (CacheCodec).
# Listed file by file (not every file in esp/ and util/), so an app update that changes only what the cached work
# never runs (logging, the version, zip packages, file replacement, writing plugins) keeps the cache.
set(FO4MX_CACHE_COMMON
    esp/FieldDecoder.cpp esp/FieldDecoder.hpp esp/GroupLayout.cpp esp/GroupLayout.hpp esp/FieldValues.cpp esp/FieldValues.hpp esp/FormId.hpp
    esp/PluginFile.cpp esp/PluginFile.hpp esp/PluginHeader.cpp esp/PluginHeader.hpp
    esp/Record.cpp esp/Record.hpp esp/RecordCatalogue.cpp esp/RecordCatalogue.hpp
    esp/RecordDefinitions.cpp esp/RecordDefinitions.hpp
    esp/Signature.hpp esp/StringTables.cpp esp/StringTables.hpp esp/SubrecordOrder.cpp esp/SubrecordOrder.inc
    util/Binary.hpp util/Compression.cpp util/Compression.hpp util/Text.cpp util/Text.hpp util/StringPool.hpp
    engine/Session.cpp engine/Session.hpp
    engine/CacheCodec.cpp engine/CacheCodec.hpp
    engine/CacheVersions.cpp engine/CacheVersions.hpp
    engine/ParallelFor.hpp
    ../../resources/record_catalogue.csv)

# Headers Session.hpp includes for state the cached work never reads: the asset view, the virtual Data folder
# and the records of earlier builds. Which file is read for a plugin is in every key (path, size, date and a
# sampled hash; for chains, each plugin's name, masters and record hashes).
set(FO4MX_CACHE_COMMON_BOUNDARIES
    util/Progress.hpp # progress and cancelling only
    # The definition data (esp/RecordLayoutsPart1-3.cpp, RecordValues*.cpp, ValueDefinitions.inc,
    # ConditionFunctions.inc, built through RecordDefinitionsBuild.hpp): what it builds is in the fingerprint of
    # each record type (RecordDefinitions::typeFingerprint), which every cached entry's key includes
    # (chainSignature), so a definition change recomputes the records of the types it changed and keeps the rest.
    # RecordDefinitions.cpp (looking definitions up, and the fingerprints) counts.
    esp/RecordDefinitionsBuild.hpp
    # The cache store: SQLite tables of the encoded entries (CacheCodec), found by key. A change to how it stores
    # them raises the formats in CacheVersions.cpp instead (a faster read or write keeps every entry).
    engine/BuildCache.hpp db/Database.hpp
    assets/AssetIndex.hpp engine/EarlierBuilds.hpp vfs/GameInstall.hpp vfs/VirtualFileSystem.hpp)

# Plugin record index (PluginScanner::indexRecords, BuildCache plugin index format).
set(FO4MX_CACHE_PLUGINS engine/PluginScanner.cpp engine/PluginScanner.hpp)
set(FO4MX_CACHE_PLUGINS_BOUNDARIES
    # BuildCache.hpp names the other components' types to serialise them; the index uses none of them.
    engine/ConflictEngine.hpp engine/FieldModel.hpp
    # PluginScanner.cpp: which file a redirected plugin is read from (in the key), not how it is read; and how many
    # slots the load order takes, with medium plugins counted as the game does.
    engine/Redirection.hpp engine/SlotUsage.hpp engine/MediumPlugins.hpp)

# References of each winning record (DependencyEngine: normalise, split fields, collect references).
set(FO4MX_CACHE_EDGES
    engine/DependencyEngine.cpp engine/DependencyEngine.hpp
    engine/Normalizer.cpp engine/Normalizer.hpp
    engine/FieldModel.cpp engine/FieldModel.hpp)
set(FO4MX_CACHE_EDGES_BOUNDARIES
    engine/ConflictEngine.hpp # BuildCache.hpp, for serialising conflicts
    # DependencyEngine.cpp: eligibility and reference classification, after the cached step.
    engine/Diagnosis.hpp engine/ReferenceScanner.hpp)

# Conflict analysis of each override chain (ConflictEngine::analyseGroup and what it calls).
set(FO4MX_CACHE_CONFLICTS
    engine/ConflictEngine.cpp engine/ConflictEngine.hpp
    engine/Normalizer.cpp engine/Normalizer.hpp
    engine/FieldModel.cpp engine/FieldModel.hpp
    engine/LeveledLists.cpp engine/LeveledLists.hpp
    engine/MergeEngine.cpp engine/MergeEngine.hpp
    engine/WholeTypeMerge.cpp engine/WholeTypeMerge.hpp
    engine/Compatibility.cpp engine/Compatibility.hpp
    engine/Provenance.cpp engine/Provenance.hpp)
set(FO4MX_CACHE_CONFLICTS_BOUNDARIES)

# Merge of each override chain (CompilationEngine's merge step: normalise, split fields, MergeEngine::merge).
# The whole of CompilationEngine.cpp counts: any change to it invalidates the merges.
set(FO4MX_CACHE_MERGES
    engine/CompilationEngine.cpp engine/CompilationEngine.hpp
    engine/Normalizer.cpp engine/Normalizer.hpp
    engine/FieldModel.cpp engine/FieldModel.hpp
    engine/LeveledLists.cpp engine/LeveledLists.hpp
    engine/MergeEngine.cpp engine/MergeEngine.hpp
    engine/WholeTypeMerge.cpp engine/WholeTypeMerge.hpp)
set(FO4MX_CACHE_MERGES_BOUNDARIES
    engine/ConflictEngine.hpp # BuildCache.hpp, for serialising conflicts; and the conflict types the compiler reads
    # CompilationEngine.cpp: allocation, redirection, previs and asset checks, after the cached merge.
    engine/Redirection.hpp engine/PrevisCheck.hpp engine/Diagnosis.hpp assets/AssetScanner.hpp)

# The scan's tables in the results database (records, assets, references...). They are kept while a hash of every
# row the scan would write is unchanged (DatabaseWriter::scanContentHash, built from the same list of rows the
# writer writes), so only the code that turns those rows into tables counts here, not the code that finds them.
set(FO4MX_CACHE_SCAN_TABLES
    db/DatabaseWriter.cpp db/DatabaseWriter.hpp db/Schema.hpp db/Database.cpp db/Database.hpp)
# DatabaseWriter.hpp names the types of every stage it writes; the scan's rows come from the session alone.
set(FO4MX_CACHE_SCAN_TABLES_NO_GUARD ON)

# What meshes and materials name inside them (the materials and textures the asset trace follows), kept by the
# file each was read from (path, size and date of the loose file or archive). Only the readers count, not the
# plugin code: what is cached comes from the asset's bytes alone. AssetTracer.cpp also says how the names found are
# turned into game paths (underRoot). Its header names the compiler's types, which the cached step does not use.
set(FO4MX_CACHE_ASSET_CONTENTS
    assets/AssetPreview.cpp assets/AssetPreview.hpp engine/AssetTracer.cpp engine/AssetTracer.hpp)
set(FO4MX_CACHE_ASSET_CONTENTS_NO_GUARD ON)
set(FO4MX_CACHE_ASSET_CONTENTS_NO_COMMON ON)

set(FO4MX_CACHE_COMPONENTS PLUGINS EDGES CONFLICTS MERGES SCAN_TABLES ASSET_CONTENTS)
