# fo4mx_fuzz (FuzzMain.cpp): every parser of mod files fed damaged and random input. Meant for a build with
# AddressSanitizer and UndefinedBehaviorSanitizer (the linux-asan preset); CI runs it on every push.
add_executable(fo4mx_fuzz FuzzMain.cpp)
target_link_libraries(fo4mx_fuzz PRIVATE fo4mx_core)
# The test fixtures' writers make the seeds.
target_include_directories(fo4mx_fuzz PRIVATE ${PROJECT_SOURCE_DIR}/tests)
fo4mx_set_warnings(fo4mx_fuzz)
