# The Windows package's libraries: everything static, with the static C runtime, release only, so the
# programs need no DLL beside them (Qt included). Used as the host triplet too: nothing is built twice.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)
