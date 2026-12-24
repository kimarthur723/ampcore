cmake_minimum_required(VERSION 3.28)
project(ampcore VERSION 0.1.0 LANGUAGES CXX)

# an empty build type means -O0, which is no good for the DSP
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(miniaudio_headers INTERFACE)
target_include_directories(miniaudio_headers INTERFACE vendor)

option(AMPCORE_BUILD_TESTS "Build ampcore tests" ${PROJECT_IS_TOP_LEVEL})
if(AMPCORE_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(lib)
if(PROJECT_IS_TOP_LEVEL)
    add_subdirectory(demo)
endif()

if(AMPCORE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
