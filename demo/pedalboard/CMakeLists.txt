if(TARGET ampcore AND AMPCORE_BUILD_TESTS)
    add_test(NAME pedalboard_board
        COMMAND ${Python3_EXECUTABLE} -m unittest -v test_board test_params
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(pedalboard_board PROPERTIES
        ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/demo/pybind")
endif()
