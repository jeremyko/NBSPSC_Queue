include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# 1.12.1 is the last GoogleTest release that supports C++11.
# Offline: -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=<path to a googletest checkout>
FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/refs/tags/release-1.12.1.tar.gz
    URL_HASH SHA256=81964fe578e9bd7c94dfdb09c8e4d6e6759e19967e397dbea48d1c10e45d0df2
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

nbspsc_add_executable(nbspsc_tests queue_test.cpp include_twice.cpp)
target_link_libraries(nbspsc_tests PRIVATE gtest_main)

# "vcpkg integrate install" makes MSBuild inject vcpkg's own GoogleTest headers
# and libraries, which clash with the version fetched above.
set_target_properties(gtest gtest_main nbspsc_tests PROPERTIES
    VS_GLOBAL_VcpkgEnabled false)

include(GoogleTest)
gtest_discover_tests(nbspsc_tests)
