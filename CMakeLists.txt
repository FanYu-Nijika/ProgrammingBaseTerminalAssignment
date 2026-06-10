cmake_minimum_required(VERSION 3.20)

project(factory_tool_manager C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT WIN32)
    message(FATAL_ERROR "This project targets Windows 10/11.")
endif()

add_library(tms_core
    src/core.c
    src/mlp.c
)
target_include_directories(tms_core PUBLIC include)
target_compile_definitions(tms_core PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_compile_options(tms_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(tms_core PUBLIC bcrypt shlwapi)

add_executable(factory_tool_manager WIN32
    src/main.c
    src/gui.c
    resources/app.rc
)
target_include_directories(factory_tool_manager PRIVATE include)
target_compile_definitions(factory_tool_manager PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_compile_options(factory_tool_manager PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(factory_tool_manager PRIVATE -static -static-libgcc -municode)
target_link_libraries(factory_tool_manager PRIVATE
    tms_core
    comctl32
    comdlg32
    gdi32
    user32
    shell32
    uxtheme
)
set_target_properties(factory_tool_manager PROPERTIES
    OUTPUT_NAME "工厂工具管理系统"
)

enable_testing()
add_executable(tms_tests tests/test_core.c)
target_include_directories(tms_tests PRIVATE include)
target_compile_definitions(tms_tests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_compile_options(tms_tests PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(tms_tests PRIVATE -static -static-libgcc)
target_link_libraries(tms_tests PRIVATE tms_core)
add_test(NAME core_tests COMMAND tms_tests)

