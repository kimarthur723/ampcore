# pybind11 extension for ampcore_gui.py; skipped if pybind11 isn't installed

# use the python3 on PATH so tkinter and the extension come from one interpreter
if(NOT Python3_EXECUTABLE)
    find_program(AMPCORE_PYTHON3 NAMES python3)
    if(AMPCORE_PYTHON3)
        set(Python3_EXECUTABLE ${AMPCORE_PYTHON3})
    endif()
endif()

find_package(Python3 COMPONENTS Interpreter Development QUIET)
find_package(pybind11 CONFIG QUIET)

if(NOT Python3_FOUND OR NOT pybind11_FOUND)
    message(STATUS "gui_tk: skipping (need Python3 dev headers + pybind11)")
    return()
endif()

# NO_EXTRAS: the default LTO leaves unresolved .localalias symbols with GCC 14 modules
pybind11_add_module(ampcore NO_EXTRAS bindings.cpp)
target_link_libraries(ampcore PRIVATE ampcore_core)

set_target_properties(ampcore PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
)

if(AMPCORE_BUILD_TESTS)
    add_test(NAME pybind_smoke
        COMMAND ${Python3_EXECUTABLE} -m unittest -v test_bindings
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()
