# Builds Nox with CMake, for an application that uses CMake itself:
#
#   cmake -B build/cmake && cmake --build build/cmake
#   ctest --test-dir build/cmake --output-on-failure
#
# or, from the application's own CMakeLists.txt:
#
#   add_subdirectory(nox)
#   target_link_libraries(game PRIVATE nox::nox)
#
# The makefile stays the build the project itself is developed with; this
# file has to give the same library and the same interpreter.
cmake_minimum_required(VERSION 3.13)

# The version is the one of include/nox.h.
file(STRINGS include/nox.h NOX_VERSION_LINE REGEX "#define NOX_VERSION_STRING")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" NOX_VERSION "${NOX_VERSION_LINE}")

project(nox VERSION ${NOX_VERSION} LANGUAGES C)

# Alone, Nox builds its interpreter and its tests too; inside another
# project it builds the library and nothing else unless asked.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(NOX_STANDALONE ON)
else()
    set(NOX_STANDALONE OFF)
endif()

option(BUILD_SHARED_LIBS "Build Nox as a shared library" OFF)
option(NOX_BUILD_CLI "Build the nox command line interpreter" ${NOX_STANDALONE})
option(NOX_BUILD_TESTS "Build and register the tests" ${NOX_STANDALONE})
option(NOX_INSTALL "Add the install rules" ${NOX_STANDALONE})
set(NOX_FLAGS "" CACHE STRING
    "Build options of the library (docs/building.md), like -DNOX_STACK_MAX=4096")

if(NOX_STANDALONE AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

# On Windows a program finds a DLL beside itself: keep them in one place.
if(NOX_STANDALONE AND NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endif()

file(GLOB NOX_SOURCES CONFIGURE_DEPENDS src/*.c)

add_library(nox ${NOX_SOURCES})
add_library(nox::nox ALIAS nox)
# No multiplication and addition fused into one rounding, which some
# processors offer and others do not: a script's numbers come out the same
# on every system (src/fmath.c). MSVC fuses none unless asked.
if(NOT MSVC)
    target_compile_options(nox PRIVATE -ffp-contract=off)
endif()
target_include_directories(nox PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
set_target_properties(nox PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    # nox.h marks nothing for export: a DLL exports every function.
    WINDOWS_EXPORT_ALL_SYMBOLS ON)
if(NOX_FLAGS)
    separate_arguments(NOX_FLAG_LIST NATIVE_COMMAND "${NOX_FLAGS}")
    target_compile_options(nox PRIVATE ${NOX_FLAG_LIST})
endif()
if(MSVC)
    target_compile_definitions(nox PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# The math library, where it is a library of its own.
find_library(NOX_MATH_LIBRARY m)
if(NOX_MATH_LIBRARY)
    target_link_libraries(nox PUBLIC m)
endif()

if(NOX_BUILD_CLI)
    add_executable(nox_cli cli/main.c cli/line.c cli/host.c cli/lsp.c cli/protocol.c cli/dap.c cli/test.c cli/reducer.c)
    target_link_libraries(nox_cli PRIVATE nox)
    set_target_properties(nox_cli PROPERTIES
        OUTPUT_NAME nox
        C_STANDARD 99
        C_STANDARD_REQUIRED ON)
    if(MSVC)
        target_compile_definitions(nox_cli PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    if(WIN32)
        # The program's icon, as Windows shows it for the file.
        enable_language(RC)
        target_sources(nox_cli PRIVATE cli/icon.rc)
    endif()
endif()

if(NOX_BUILD_TESTS)
    enable_testing()
    find_package(Python3 COMPONENTS Interpreter)

    foreach(name api_test oom_test)
        add_executable(nox_${name} tests/api/${name}.c)
        target_link_libraries(nox_${name} PRIVATE nox)
        set_target_properties(nox_${name} PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
        if(MSVC)
            target_compile_definitions(nox_${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
        endif()
        add_test(NAME ${name} COMMAND nox_${name}
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    endforeach()

    # The unit tests look inside the library: they need the headers of
    # src/ and the same configuration flags.
    add_executable(nox_unit_test tests/unit/unit_test.c)
    target_link_libraries(nox_unit_test PRIVATE nox)
    target_include_directories(nox_unit_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    set_target_properties(nox_unit_test PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
    if(NOX_FLAGS)
        target_compile_options(nox_unit_test PRIVATE ${NOX_FLAG_LIST})
    endif()
    if(MSVC)
        target_compile_definitions(nox_unit_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_test(NAME unit_test COMMAND nox_unit_test
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

    add_executable(nox_embed examples/embed.c)
    target_link_libraries(nox_embed PRIVATE nox)
    add_test(NAME embed COMMAND nox_embed
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

    # The scripts are run by the Python tools the makefile uses, from the
    # top of the source tree, where they expect to be.
    if(NOX_BUILD_CLI AND Python3_FOUND)
        add_test(NAME scripts
            COMMAND Python3::Interpreter tools/test.py $<TARGET_FILE:nox_cli> tests
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        add_test(NAME examples
            COMMAND Python3::Interpreter tools/test.py $<TARGET_FILE:nox_cli> examples
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        add_test(NAME commands
            COMMAND Python3::Interpreter tools/test_cli.py $<TARGET_FILE:nox_cli>
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        add_test(NAME language_server
            COMMAND Python3::Interpreter tools/test_lsp.py $<TARGET_FILE:nox_cli>
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        if(UNIX)
            add_test(NAME repl
                COMMAND Python3::Interpreter tools/test_repl.py $<TARGET_FILE:nox_cli>
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        endif()
    endif()
endif()

if(NOX_INSTALL)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)

    install(TARGETS nox EXPORT noxTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES include/nox.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    if(NOX_BUILD_CLI)
        install(TARGETS nox_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()

    # What find_package(nox) reads in an application built somewhere else.
    install(EXPORT noxTargets NAMESPACE nox:: FILE noxConfig.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nox)
    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/noxConfigVersion.cmake
        COMPATIBILITY SameMinorVersion)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/noxConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nox)
endif()
