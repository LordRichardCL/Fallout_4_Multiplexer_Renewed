# MultiplexerLoadMonitor.dll (Windows only): an F4SE plugin that only observes the game's start-up and
# loads, and logs and shows which stage and file it last saw. Independent of the rest of the project,
# static C runtime, like the Diagnostic Recorder and the archive loader.
#
# MultiplexerLoadMonitorExclusiveFS.dll: the same source with FO4MX_LOADMON_IN_GAME, which also draws the
# overlay into the game's picture in exclusive full screen (InGameOverlay.inl: wraps the swap chain's
# Present). A separate download choice: the standard edition never touches the game's rendering.
#
# MultiplexerLoadMonitorMemory.dll: the same source with FO4MX_LOADMON_MEMORY, which also reads the game's
# and the system's memory from Windows (MemoryMonitor.inl) and puts changes against files and stages.
#
# MultiplexerLoadMonitorMemoryExclusiveFS.dll: both, the Memory edition's readings drawn in exclusive full
# screen.
function(fo4mx_add_load_monitor target in_game memory description)
    add_library(${target} SHARED
        LoadMonitor.cpp
        InGameOverlay.inl
        MemoryMonitor.inl
        MonitorCore.hpp
        ../recorder/F4SEPluginAbi.hpp
    )
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE FO4MX_LOADMON_IN_GAME=${in_game}
        FO4MX_LOADMON_MEMORY=${memory})
    target_link_libraries(${target} PRIVATE shell32 ole32 uuid user32 gdi32)
    set_target_properties(${target} PROPERTIES
        PREFIX ""
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /EHsc)
    endif()
    fo4mx_add_version_info(${target} DESCRIPTION "${description}")
endfunction()

fo4mx_add_load_monitor(MultiplexerLoadMonitor 0 0 "Multiplexer Load Monitor (F4SE plugin)")
fo4mx_add_load_monitor(MultiplexerLoadMonitorExclusiveFS 1 0
    "Multiplexer Load Monitor, ExclusiveFS edition (F4SE plugin, draws in exclusive full screen)")
fo4mx_add_load_monitor(MultiplexerLoadMonitorMemory 0 1
    "Multiplexer Load Monitor, Memory edition (F4SE plugin, also reads memory use)")
fo4mx_add_load_monitor(MultiplexerLoadMonitorMemoryExclusiveFS 1 1
    "Multiplexer Load Monitor, Memory ExclusiveFS edition (F4SE plugin, memory use, draws in exclusive full screen)")
