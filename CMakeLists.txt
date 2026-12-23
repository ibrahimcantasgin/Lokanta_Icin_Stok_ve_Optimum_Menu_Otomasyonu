cmake_minimum_required(VERSION 3.16)
project(LokantaMenu VERSION 1.0 LANGUAGES C)
add_executable(lokanta_app
    src/main.c src/timer.c src/hash_table.c src/sorting.c src/search.c
    src/inventory.c src/recipes.c src/optimizer.c src/benchmark.c src/tests.c)
target_include_directories(lokanta_app PRIVATE include)
set_target_properties(lokanta_app PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(lokanta_app PRIVATE /W4 /utf-8)
    target_compile_definitions(lokanta_app PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(lokanta_app PRIVATE -Wall -Wextra -Wpedantic)
    if(MINGW)
        target_compile_options(lokanta_app PRIVATE -finput-charset=UTF-8 -fexec-charset=UTF-8)
    endif()
endif()
# Farklı çalışma dizinlerinde de program kendi verilerine ulaşır.
if(NOT CMAKE_CURRENT_BINARY_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_custom_target(lokanta_veri ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/data" "${CMAKE_CURRENT_BINARY_DIR}/data"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures" "${CMAKE_CURRENT_BINARY_DIR}/tests/fixtures"
        VERBATIM)
    add_dependencies(lokanta_app lokanta_veri)
endif()
include(CTest)
if(BUILD_TESTING)
    add_test(NAME dogrulama COMMAND lokanta_app --test)
    add_test(NAME tek_parti COMMAND lokanta_app --demo)
    add_test(NAME coklu_parti COMMAND lokanta_app --demo --scenario2)
    foreach(s 1 2)
        add_test(NAME kayit_ve_test_${s} COMMAND "${CMAKE_COMMAND}"
            "-DAPP=$<TARGET_FILE:lokanta_app>" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DRUN_DIR=${CMAKE_CURRENT_BINARY_DIR}/ctest-s${s}" "-DSCENARIO=${s}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/kayit.cmake")
    endforeach()
endif()
