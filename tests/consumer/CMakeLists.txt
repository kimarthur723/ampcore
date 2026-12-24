# Built by CI against an installed ampcore, the way a host project would use it.
cmake_minimum_required(VERSION 3.28)
project(ampcore_consumer LANGUAGES C)
find_package(ampcore REQUIRED)
add_executable(consumer main.c)
target_link_libraries(consumer PRIVATE ampcore::ampcore_capi)
