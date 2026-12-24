add_executable(ampcore_demo main.cpp)
target_link_libraries(ampcore_demo PRIVATE ampcore_capi)

# the python module is written into the source tree; keep it out of parent projects
if(NOT PROJECT_IS_TOP_LEVEL)
    return()
endif()

# use the python3 on PATH so the extension matches the interpreter that runs the demo
if(NOT Python3_EXECUTABLE)
    find_program(AMPCORE_PYTHON3 NAMES python3)
    if(AMPCORE_PYTHON3)
        set(Python3_EXECUTABLE ${AMPCORE_PYTHON3})
    endif()
endif()
find_package(Python3 COMPONENTS Interpreter Development QUIET)
find_package(pybind11 CONFIG QUIET)

add_subdirectory(pybind)
add_subdirectory(pedalboard)
