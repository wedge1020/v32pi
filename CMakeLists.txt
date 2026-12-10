# ----------------------------------------------------------------------------
#   CMake build for v32pi (the HOST side: harness and tests)
#
#   An ALTERNATIVE to the base Makefile, which keeps working as before; the two never share
#   build products. Build out of tree (not ./build, which the Makefile uses):
#
#       cmake -S . -B build-cmake -DCOMPUTERSOFTWARE_DIR=/path/to/ComputerSoftware
#       cmake --build build-cmake
#       ctest --test-dir build-cmake
#
#   ComputerSoftware (vircon32/ComputerSoftware) is read, never modified: at configure time its
#   ConsoleLogic is copied into the build tree and patches/console-storage.patch is applied there.
#   The BIOS compiled into v32pi is -DV32PI_BIOS=<file> (default: that tree's StandardBios.v32).
# ----------------------------------------------------------------------------

cmake_minimum_required(VERSION 3.13...3.31)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "v32pi: build in a separate directory (cmake -S . -B build-cmake): "
                        "the base Makefile owns ./build.")
endif()

set(V32PI_VERSION "20261210-dev")
project(v32pi VERSION 0.0.0 LANGUAGES CXX)

set(COMPUTERSOFTWARE_DIR "" CACHE PATH "a checkout of vircon32/ComputerSoftware")
if(NOT COMPUTERSOFTWARE_DIR)
    foreach(d ../ComputerSoftware ../ComputerSoftware-main)
        if(EXISTS "${CMAKE_SOURCE_DIR}/${d}/DesktopEmulator/ConsoleLogic")
            get_filename_component(COMPUTERSOFTWARE_DIR "${CMAKE_SOURCE_DIR}/${d}" ABSOLUTE)
            break()
        endif()
    endforeach()
endif()
if(NOT EXISTS "${COMPUTERSOFTWARE_DIR}/DesktopEmulator/ConsoleLogic")
    message(FATAL_ERROR "ComputerSoftware not found: set -DCOMPUTERSOFTWARE_DIR=<dir>")
endif()

set(V32PI_BIOS "${COMPUTERSOFTWARE_DIR}/DesktopEmulator/Data/Bios/StandardBios.v32" CACHE FILEPATH "BIOS compiled into v32pi")
if(NOT EXISTS "${V32PI_BIOS}")
    message(FATAL_ERROR "BIOS not found: ${V32PI_BIOS}")
endif()

# ---- stage and patch the console logic (configure time; re-run when the patch changes)
find_program(PATCH_PROGRAM patch REQUIRED)
set(STAGE "${CMAKE_BINARY_DIR}/cs")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/patches/console-storage.patch")
file(REMOVE_RECURSE "${STAGE}")
file(MAKE_DIRECTORY "${STAGE}/DesktopEmulator")
file(COPY "${COMPUTERSOFTWARE_DIR}/DesktopEmulator/ConsoleLogic" DESTINATION "${STAGE}/DesktopEmulator")
file(COPY "${COMPUTERSOFTWARE_DIR}/VirconDefinitions" DESTINATION "${STAGE}")
execute_process(COMMAND "${PATCH_PROGRAM}" -s -p0 INPUT_FILE "${CMAKE_SOURCE_DIR}/patches/console-storage.patch"
                WORKING_DIRECTORY "${STAGE}" RESULT_VARIABLE rc)
if(rc)
    message(FATAL_ERROR "patches/console-storage.patch does not apply to ${COMPUTERSOFTWARE_DIR}")
endif()

file(GLOB CORE_SRC "${STAGE}/DesktopEmulator/ConsoleLogic/*.cpp")
add_library(v32core STATIC ${CORE_SRC})
target_compile_features(v32core PUBLIC cxx_std_11)
target_include_directories(v32core PUBLIC "${STAGE}/DesktopEmulator")
target_compile_options(v32core PRIVATE -Wall -Wno-sign-compare)

function(v32pi_exe name src)
    add_executable(${name} ${src})
    target_compile_features(${name} PRIVATE cxx_std_14)
    target_include_directories(${name} PRIVATE inc src/host)
    target_link_libraries(${name} PRIVATE v32core)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation)
endfunction()

v32pi_exe(v32pi src/host/main.cpp)
find_package(Threads REQUIRED)
target_link_libraries(v32pi PRIVATE Threads::Threads)
target_compile_definitions(v32pi PRIVATE EMBED_BIOS="${V32PI_BIOS}")
set_source_files_properties(src/host/main.cpp PROPERTIES OBJECT_DEPENDS "${V32PI_BIOS}")
v32pi_exe(raster_test tests/raster_test.cpp)
v32pi_exe(storage_test tests/storage_test.cpp)
v32pi_exe(raster_diff_test tests/raster_diff_test.cpp)
target_include_directories(raster_diff_test PRIVATE tests)
v32pi_exe(band_test tests/band_test.cpp)
target_link_libraries(band_test PRIVATE Threads::Threads)
v32pi_exe(input_test tests/input_test.cpp)
v32pi_exe(bench tests/bench.cpp)
target_include_directories(bench PRIVATE tests)

enable_testing()
add_test(NAME suite COMMAND sh ${CMAKE_SOURCE_DIR}/tests/run_tests.sh $<TARGET_FILE_DIR:v32pi>)
