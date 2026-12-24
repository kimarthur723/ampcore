add_executable(ampcore_demo main.cpp)
target_link_libraries(ampcore_demo PRIVATE ampcore_capi)

# the python module is written into the source tree; keep it out of parent projects
if(PROJECT_IS_TOP_LEVEL)
    add_subdirectory(gui_tk)
endif()
