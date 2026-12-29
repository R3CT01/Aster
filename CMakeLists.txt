cmake_minimum_required(VERSION 3.24)
project(Aster LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
# The package manager reads and writes .asterpkg zips with libdeflate. A host that already provides
# it (the engine) passes its target in instead of fetching another copy.
if(NOT TARGET libdeflate::libdeflate_static)
    FetchContent_Declare(libdeflate
        GIT_REPOSITORY https://github.com/ebiggers/libdeflate.git
        GIT_TAG        v1.18
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(libdeflate)
endif()

# ---- The language: compiler, VM, and the C ABI hosts embed ----------------------------------------
add_library(aster STATIC src/script/aster_script.cpp src/script/aster_abi.cpp)
target_include_directories(aster PUBLIC src)
set_target_properties(aster PROPERTIES OUTPUT_NAME aster_core PDB_NAME aster_core)

# ... and as the shared library a toolchain folder holds (loaded at runtime by the engine).
add_library(aster_shared SHARED src/script/aster_script.cpp src/script/aster_abi.cpp)
target_include_directories(aster_shared PUBLIC src)
target_compile_definitions(aster_shared PRIVATE ASTER_SHARED_BUILD)
# The exe is also called aster: keep their program databases apart.
set_target_properties(aster_shared PROPERTIES OUTPUT_NAME aster PDB_NAME aster_shared)

# ---- The standard library: Io, File, Os and Time as host modules ---------------------------------
add_library(aster_std STATIC src/stdlib/std.cpp)
target_include_directories(aster_std PUBLIC src)
target_link_libraries(aster_std PUBLIC aster)

# ---- The package manager: manifests, versions, zip installs --------------------------------------
add_library(aster_packages STATIC
    src/packages/semver.cpp
    src/packages/package_manifest.cpp
    src/packages/package_roots.cpp
    src/packages/package_resolver.cpp
    src/packages/zip_archive.cpp
    src/packages/package_manager.cpp)
target_include_directories(aster_packages PUBLIC src)
target_link_libraries(aster_packages PUBLIC libdeflate::libdeflate_static)

# ---- The command line: run / test / check, package install / list / check -------------------------
add_executable(aster_cli tools/aster.cpp)
target_link_libraries(aster_cli PRIVATE aster_packages aster_std)
set_target_properties(aster_cli PROPERTIES OUTPUT_NAME aster PDB_NAME aster_cli)

# ---- Examples ------------------------------------------------------------------------------------
# A minimal game-engine host: a Transform module, an attached script, the frame loop and the
# Inspector field dump. It doubles as a smoke test of the C ABI.
add_executable(aster_host_example examples/engine_host.cpp)
target_link_libraries(aster_host_example PRIVATE aster)

# ---- Tests ---------------------------------------------------------------------------------------
option(ASTER_BUILD_TESTS "Build the language's tests" ON)
if (ASTER_BUILD_TESTS)
    enable_testing()
    add_test(NAME host_example COMMAND aster_host_example)
    add_executable(aster_abi_test tests/aster_abi_test.cpp)
    target_link_libraries(aster_abi_test PRIVATE aster)
    add_test(NAME aster_abi COMMAND aster_abi_test)

    add_executable(bool_test tests/bool_test.cpp)
    target_link_libraries(bool_test PRIVATE aster)
    add_test(NAME bools COMMAND bool_test)

    add_executable(const_test tests/const_test.cpp)
    target_link_libraries(const_test PRIVATE aster)
    add_test(NAME const COMMAND const_test)

    add_executable(host_object_test tests/host_object_test.cpp)
    target_link_libraries(host_object_test PRIVATE aster)
    add_test(NAME host_objects COMMAND host_object_test)

    add_executable(package_test tests/package_test.cpp)
    target_link_libraries(package_test PRIVATE aster_packages)
    add_test(NAME packages COMMAND package_test "${CMAKE_CURRENT_BINARY_DIR}/package_test_scratch")

    add_executable(input_package_test tests/input_package_test.cpp)
    target_link_libraries(input_package_test PRIVATE aster aster_packages)
    add_test(NAME input_package COMMAND input_package_test "${CMAKE_CURRENT_SOURCE_DIR}/packages")

    add_executable(std_test tests/std_test.cpp)
    target_link_libraries(std_test PRIVATE aster_std)
    add_test(NAME std COMMAND std_test "${CMAKE_CURRENT_BINARY_DIR}/std_test_scratch")
endif()
