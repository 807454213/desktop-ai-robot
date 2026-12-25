set(ROBOT_FONT "${CMAKE_BINARY_DIR}/assets.bin")
if(NOT PYTHON)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../.tools/venv/Scripts/python.exe")
        set(PYTHON "${CMAKE_CURRENT_LIST_DIR}/../.tools/venv/Scripts/python.exe")
    else()
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(PYTHON "${Python3_EXECUTABLE}")
    endif()
endif()
add_custom_command(OUTPUT "${ROBOT_FONT}"
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_LIST_DIR}/assets.py" "${ROBOT_FONT}"
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/assets.py"
    VERBATIM)
add_custom_target(robot_assets ALL DEPENDS "${ROBOT_FONT}")
