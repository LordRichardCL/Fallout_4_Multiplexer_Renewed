# MultiplexerLoadMonitor.dll (Windows only): an F4SE plugin that only observes the game's start-up and
# loads, and logs and shows which stage and file it last saw. Independent of the rest of the project,
# static C runtime, like the Diagnostic Recorder and the archive loader.
#
# Since 0.8 there is one edition: the memory readings (MemoryMonitor.inl) and the in-game overlay for
# exclusive full screen (InGameOverlay.inl, which wraps the swap chain's Present only when the game is set
# to exclusive full screen, or with DrawInGame=1) are both built in. The 0.7 editions
# (MultiplexerLoadMonitorExclusiveFS, ...Memory, ...MemoryExclusiveFS) are no longer built.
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

fo4mx_add_load_monitor(MultiplexerLoadMonitor 1 1 "Multiplexer Load Monitor (F4SE plugin, observation only)")
