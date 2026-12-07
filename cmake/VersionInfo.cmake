# fo4mx_add_version_info(<target> DESCRIPTION <text> [MANIFEST])
#
# Windows only (does nothing elsewhere). Compiles a version resource into the program or DLL: product name,
# description, version (the project's, with the hotfix number as the fourth part), original file name and
# copyright, which Windows shows under Properties -> Details and virus scanners read; a file without them looks
# anonymous. MANIFEST (programs only) also embeds an application manifest with the program's identity, the
# Windows versions it supports and asInvoker (it never asks for admin rights, as before). Nothing here changes
# what the program does.
if(WIN32 AND MSVC)
    enable_language(RC)
endif()

function(fo4mx_add_version_info target)
    cmake_parse_arguments(VI "MANIFEST" "DESCRIPTION" "" ${ARGN})
    if(NOT WIN32)
        return()
    endif()
    get_target_property(type ${target} TYPE)
    get_target_property(name ${target} OUTPUT_NAME)
    if(NOT name)
        set(name ${target})
    endif()
    if(type STREQUAL "EXECUTABLE")
        set(FO4MX_RC_FILETYPE "VFT_APP")
        set(FO4MX_RC_FILENAME "${name}.exe")
    else()
        set(FO4MX_RC_FILETYPE "VFT_DLL")
        set(FO4MX_RC_FILENAME "${name}.dll")
    endif()
    set(FO4MX_RC_DESCRIPTION "${VI_DESCRIPTION}")
    set(FO4MX_RC_INTERNAL "${name}")
    set(v ${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},${FO4MX_HOTFIX})
    set(FO4MX_RC_VERSION_COMMAS "${v}")
    set(FO4MX_RC_VERSION_DOTS "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}.${FO4MX_HOTFIX}")
    set(FO4MX_RC_VERSION_TEXT "${PROJECT_VERSION} alpha")
    if(FO4MX_HOTFIX)
        string(APPEND FO4MX_RC_VERSION_TEXT ", hotfix ${FO4MX_HOTFIX}")
    endif()
    if(VI_MANIFEST)
        set(manifest "${CMAKE_CURRENT_BINARY_DIR}/${target}.manifest")
        configure_file("${PROJECT_SOURCE_DIR}/cmake/App.manifest.in" "${manifest}" @ONLY)
        # Merged by the linker with the one it makes itself (MSVC: /MANIFESTINPUT, embedded).
        target_sources(${target} PRIVATE "${manifest}")
    endif()
    set(rc "${CMAKE_CURRENT_BINARY_DIR}/${target}_version.rc")
    configure_file("${PROJECT_SOURCE_DIR}/cmake/VersionInfo.rc.in" "${rc}" @ONLY)
    target_sources(${target} PRIVATE "${rc}")
endfunction()
