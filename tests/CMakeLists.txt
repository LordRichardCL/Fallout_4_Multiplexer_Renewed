add_executable(fo4mx_tests
    TestMain.cpp
    test_catalogue.cpp
    test_diagnostics.cpp
    test_formats.cpp
    test_merge.cpp
    test_pipeline_core.cpp
    test_pipeline_compile.cpp
    test_pipeline_world.cpp
    test_pipeline_references.cpp
    test_pipeline_apply.cpp
    test_pipeline_exports.cpp
    test_pipeline_checks.cpp
    test_provenance.cpp
    test_loadmonitor.cpp
)
target_link_libraries(fo4mx_tests PRIVATE fo4mx_core)
target_include_directories(fo4mx_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(fo4mx_tests PRIVATE FO4MX_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fo4mx_set_warnings(fo4mx_tests)
add_test(NAME fo4mx_tests COMMAND fo4mx_tests)

# The command line reads the file it is given, not the default one.
if (TARGET fo4mx)
    foreach (command papyrus-log check-save)
        add_test(NAME cli_${command}_reads_the_file_given
                 COMMAND fo4mx ${command} no-such-file-here --game "${CMAKE_CURRENT_BINARY_DIR}")
        set_tests_properties(cli_${command}_reads_the_file_given PROPERTIES PASS_REGULAR_EXPRESSION "no-such-file-here")
    endforeach ()
endif ()

# GUI: settings state across pages (offscreen, no display needed).
if(FO4MX_BUILD_GUI)
    # Gui, Widgets and Sql too: their plug-in targets (a static Qt links them in) are only visible in the
    # folders that load them.
    find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Sql Test)
    set(CMAKE_AUTOMOC ON)
    add_executable(fo4mx_gui_tests test_gui_settings.cpp)
    target_link_libraries(fo4mx_gui_tests PRIVATE fo4mx_gui Qt6::Test)
    fo4mx_set_warnings(fo4mx_gui_tests)
    add_test(NAME fo4mx_gui_tests COMMAND fo4mx_gui_tests)
    # The GUI tests draw nothing on screen: the offscreen platform, where Qt has it. A static Qt without it
    # (only the plug-ins linked in are there) uses the Windows platform, which also runs on CI machines.
    set(FO4MX_TEST_QPA offscreen)
    if(FO4MX_STATIC_QT AND NOT TARGET Qt6::QOffscreenIntegrationPlugin)
        set(FO4MX_TEST_QPA windows)
    endif()
    message(STATUS "GUI tests run on the Qt platform: ${FO4MX_TEST_QPA}")
    set_tests_properties(fo4mx_gui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=${FO4MX_TEST_QPA}")
    add_executable(fo4mx_gui_widget_tests test_gui_widgets.cpp)
    target_link_libraries(fo4mx_gui_widget_tests PRIVATE fo4mx_gui Qt6::Test)
    fo4mx_set_warnings(fo4mx_gui_widget_tests)
    add_test(NAME fo4mx_gui_widget_tests COMMAND fo4mx_gui_widget_tests)
    set_tests_properties(fo4mx_gui_widget_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=${FO4MX_TEST_QPA}")
    # The app's own steps end to end on a small install: scan to Apply, Switch Off, Crash Search, the bundle.
    add_executable(fo4mx_gui_flow_tests test_gui_flow.cpp)
    target_link_libraries(fo4mx_gui_flow_tests PRIVATE fo4mx_gui Qt6::Test)
    fo4mx_set_warnings(fo4mx_gui_flow_tests)
    add_test(NAME fo4mx_gui_flow_tests COMMAND fo4mx_gui_flow_tests)
    set_tests_properties(fo4mx_gui_flow_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=${FO4MX_TEST_QPA}")
    # A static Qt: the plug-ins linked in, with the offscreen platform the tests run on.
    if(COMMAND fo4mx_import_qt_plugins)
        fo4mx_import_qt_plugins(fo4mx_gui_tests Qt6::QOffscreenIntegrationPlugin)
        fo4mx_import_qt_plugins(fo4mx_gui_widget_tests Qt6::QOffscreenIntegrationPlugin)
        fo4mx_import_qt_plugins(fo4mx_gui_flow_tests Qt6::QOffscreenIntegrationPlugin)
    endif()
endif()
