cmake_minimum_required(VERSION 3.14)
project(NBSPSC_Queue CXX)

# Header-only library
add_library(NBSPSC_Queue INTERFACE)
target_include_directories(NBSPSC_Queue INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(NBSPSC_Queue INTERFACE cxx_std_11)

# Used through add_subdirectory()/FetchContent: only the library is needed.
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    return()
endif()

option(NBSPSC_BUILD_SAMPLE    "Build the sample"                         ON)
option(NBSPSC_BUILD_TESTS     "Build the tests (downloads GoogleTest)"   ON)
option(NBSPSC_BUILD_BENCHMARK "Build the benchmark"                      ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 11)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

function(nbspsc_add_executable name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE NBSPSC_Queue Threads::Threads)
    if(MSVC)
        # C4324: padding because of alignas, which is intended
        target_compile_options(${name} PRIVATE /W4 /wd4324 /EHsc)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra)
    endif()
endfunction()

if(NBSPSC_BUILD_SAMPLE)
    add_subdirectory(sample)
endif()
if(NBSPSC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(NBSPSC_BUILD_BENCHMARK)
    add_subdirectory(benchmark)
endif()
