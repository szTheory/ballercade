cmake_minimum_required(VERSION 3.25)
project(ballercade VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
include(CTest)

set(BALLERCADE_Z80_SHA256 "6ca70ffd91b1bdbaf00f7a41e7092b326145fd1c95dcdd7bb01183370de734f3")
set(BALLERCADE_Z80_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/chips")
set(BALLERCADE_Z80_HEADER "${BALLERCADE_Z80_DIR}/z80.h")
file(MAKE_DIRECTORY "${BALLERCADE_Z80_DIR}")
if(NOT EXISTS "${BALLERCADE_Z80_HEADER}")
  file(DOWNLOAD
    "https://raw.githubusercontent.com/floooh/chips/7ef8776f637a6424ac615da64de6b968b06de791/chips/z80.h"
    "${BALLERCADE_Z80_HEADER}"
    EXPECTED_HASH "SHA256=${BALLERCADE_Z80_SHA256}"
    TLS_VERIFY ON
    STATUS BALLERCADE_Z80_DOWNLOAD_STATUS)
  list(GET BALLERCADE_Z80_DOWNLOAD_STATUS 0 BALLERCADE_Z80_DOWNLOAD_CODE)
  if(NOT BALLERCADE_Z80_DOWNLOAD_CODE EQUAL 0)
    file(REMOVE "${BALLERCADE_Z80_HEADER}")
    message(FATAL_ERROR "Could not acquire the pinned chips/z80.h (${BALLERCADE_Z80_DOWNLOAD_STATUS})")
  endif()
endif()
file(SHA256 "${BALLERCADE_Z80_HEADER}" BALLERCADE_Z80_ACTUAL_SHA256)
if(NOT BALLERCADE_Z80_ACTUAL_SHA256 STREQUAL BALLERCADE_Z80_SHA256)
  message(FATAL_ERROR "Pinned chips/z80.h hash mismatch: ${BALLERCADE_Z80_ACTUAL_SHA256}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/verify_z80.cmake"
  "file(SHA256 \"${BALLERCADE_Z80_HEADER}\" actual)\nif(NOT actual STREQUAL \"${BALLERCADE_Z80_SHA256}\")\n  message(FATAL_ERROR \"Pinned chips/z80.h hash mismatch: \${actual}\")\nendif()\n")
add_custom_target(ballercade_verify_z80 ALL
  COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_BINARY_DIR}/verify_z80.cmake"
  VERBATIM)

add_library(ballercade_machine STATIC src/machine/machine.c)
add_dependencies(ballercade_machine ballercade_verify_z80)
set_target_properties(ballercade_machine PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(ballercade_machine PUBLIC include)
target_include_directories(ballercade_machine SYSTEM PRIVATE "${BALLERCADE_Z80_DIR}")
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(ballercade_machine PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

add_executable(ballercade_fixture_generator tests/generate_fixture.c)
set(BALLERCADE_BOOT_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-boot.bin")
set(BALLERCADE_CART_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-cart.bin")
add_custom_command(OUTPUT "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}"
  COMMAND ballercade_fixture_generator "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}"
  DEPENDS ballercade_fixture_generator
  VERBATIM)
add_custom_target(ballercade_fixture_files DEPENDS "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")

add_executable(ballercade_machine_tests tests/test_machine.c)
add_dependencies(ballercade_machine_tests ballercade_fixture_files)
target_link_libraries(ballercade_machine_tests PRIVATE ballercade_machine)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(ballercade_machine_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

foreach(test_name IN ITEMS magic bus devices boundaries determinism)
  add_test(NAME "ballercade_${test_name}"
    COMMAND ballercade_machine_tests --case "${test_name}"
      --boot "${BALLERCADE_BOOT_FILE}" --cart "${BALLERCADE_CART_FILE}")
  set_tests_properties("ballercade_${test_name}" PROPERTIES LABELS ballercade TIMEOUT 10)
endforeach()

add_executable(ballercade-run tools/ballercade-run.c)
target_link_libraries(ballercade-run PRIVATE ballercade_machine)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(ballercade-run PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

if(BUILD_TESTING)
  add_test(NAME ballercade_runner
    COMMAND "${CMAKE_COMMAND}"
      "-DRUNNER=$<TARGET_FILE:ballercade-run>"
      "-DBOOT=${BALLERCADE_BOOT_FILE}"
      "-DCART=${BALLERCADE_CART_FILE}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_runner.cmake")
  set_tests_properties(ballercade_runner PROPERTIES LABELS ballercade TIMEOUT 10)
  add_custom_target(ballercade_native_gate DEPENDS ballercade-run ballercade_machine_tests ballercade_fixture_files)
endif()
