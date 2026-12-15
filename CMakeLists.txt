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
set_target_properties(ballercade_machine PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  C_VISIBILITY_PRESET hidden)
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

foreach(test_name IN ITEMS magic magic_expand magic_transform intercept ports bus block_io scanline_irq irq_pulse irq_clearing irq_trace reset devices boundaries determinism)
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

option(BALLERCADE_LIBRETRO "Build the Libretro module and its dynamic ABI harness" OFF)
if(BALLERCADE_LIBRETRO)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "BALLERCADE_LIBRETRO is supported only on macOS and Linux")
  endif()

  set(BALLERCADE_LIBRETRO_COMMIT "ae22debd425c33fe355ac2e51d9a140d7e8b3fa6")
  set(BALLERCADE_LIBRETRO_SHA256 "469b0fbe2919ca9f5372b48a94ff8af51f70ee00c364798ec70670ecf6b7f9da")
  set(BALLERCADE_LIBRETRO_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/libretro/include")
  set(BALLERCADE_LIBRETRO_HEADER "${BALLERCADE_LIBRETRO_DIR}/libretro.h")
  file(MAKE_DIRECTORY "${BALLERCADE_LIBRETRO_DIR}")
  if(NOT EXISTS "${BALLERCADE_LIBRETRO_HEADER}")
    file(DOWNLOAD
      "https://raw.githubusercontent.com/libretro/libretro-common/${BALLERCADE_LIBRETRO_COMMIT}/include/libretro.h"
      "${BALLERCADE_LIBRETRO_HEADER}"
      EXPECTED_HASH "SHA256=${BALLERCADE_LIBRETRO_SHA256}"
      TLS_VERIFY ON
      STATUS BALLERCADE_LIBRETRO_DOWNLOAD_STATUS)
    list(GET BALLERCADE_LIBRETRO_DOWNLOAD_STATUS 0 BALLERCADE_LIBRETRO_DOWNLOAD_CODE)
    if(NOT BALLERCADE_LIBRETRO_DOWNLOAD_CODE EQUAL 0)
      file(REMOVE "${BALLERCADE_LIBRETRO_HEADER}")
      message(FATAL_ERROR "Could not acquire the pinned libretro.h (${BALLERCADE_LIBRETRO_DOWNLOAD_STATUS})")
    endif()
  endif()
  file(SHA256 "${BALLERCADE_LIBRETRO_HEADER}" BALLERCADE_LIBRETRO_ACTUAL_SHA256)
  if(NOT BALLERCADE_LIBRETRO_ACTUAL_SHA256 STREQUAL BALLERCADE_LIBRETRO_SHA256)
    message(FATAL_ERROR "Pinned libretro.h hash mismatch: ${BALLERCADE_LIBRETRO_ACTUAL_SHA256}")
  endif()
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/verify_libretro_header.cmake"
    "file(SHA256 \"${BALLERCADE_LIBRETRO_HEADER}\" actual)\nif(NOT actual STREQUAL \"${BALLERCADE_LIBRETRO_SHA256}\")\n  message(FATAL_ERROR \"Pinned libretro.h hash mismatch: \${actual}\")\nendif()\n")
  add_custom_target(ballercade_verify_libretro_header ALL
    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_BINARY_DIR}/verify_libretro_header.cmake"
    VERBATIM)

  add_library(ballercade_libretro MODULE src/host/libretro.c)
  add_dependencies(ballercade_libretro ballercade_verify_libretro_header)
  target_include_directories(ballercade_libretro PRIVATE include "${BALLERCADE_LIBRETRO_DIR}")
  target_link_libraries(ballercade_libretro PRIVATE ballercade_machine)
  set_target_properties(ballercade_libretro PROPERTIES
    PREFIX ""
    OUTPUT_NAME "ballercade_libretro"
    C_VISIBILITY_PRESET hidden)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ballercade_libretro PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  endif()

  if(BUILD_TESTING)
    add_executable(ballercade_libretro_tests tests/test_libretro.c)
    add_dependencies(ballercade_libretro_tests ballercade_fixture_files)
    target_include_directories(ballercade_libretro_tests PRIVATE "${BALLERCADE_LIBRETRO_DIR}")
    target_link_libraries(ballercade_libretro_tests PRIVATE ballercade_machine ${CMAKE_DL_LIBS})
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
      target_compile_options(ballercade_libretro_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()

    add_test(NAME ballercade_libretro COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")
    set_tests_properties(ballercade_libretro PROPERTIES LABELS ballercade TIMEOUT 10)
    add_test(NAME ballercade_libretro_boundaries COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}" --boundaries)
    set_tests_properties(ballercade_libretro_boundaries PROPERTIES LABELS ballercade TIMEOUT 10)
    add_test(NAME ballercade_libretro_graphics COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}" --graphics)
    set_tests_properties(ballercade_libretro_graphics PROPERTIES LABELS ballercade TIMEOUT 10)
    add_custom_target(ballercade_libretro_gate
      DEPENDS ballercade_libretro ballercade_libretro_tests ballercade_fixture_files)
  endif()
endif()

if(BUILD_TESTING)
  add_test(NAME ballercade_runner
    COMMAND "${CMAKE_COMMAND}"
      "-DRUNNER=$<TARGET_FILE:ballercade-run>"
      "-DBOOT=${BALLERCADE_BOOT_FILE}"
      "-DCART=${BALLERCADE_CART_FILE}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_runner.cmake")
  set_tests_properties(ballercade_runner PROPERTIES LABELS ballercade TIMEOUT 10)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME ballercade_public_boundary
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_public_boundary.py")
  set_tests_properties(ballercade_public_boundary PROPERTIES LABELS ballercade TIMEOUT 60)
  add_custom_target(ballercade_native_gate DEPENDS ballercade-run ballercade_machine_tests ballercade_fixture_files)
endif()

option(BALLERCADE_LIBFUTURO_FIT
  "Build the pinned libfuturo source control and Ballercade reference projection" OFF)
option(BALLERCADE_LIBFUTURO_PROVIDER
  "Build the pinned libfuturo SDK with Ballercade's compiled-in provider" OFF)
if(BALLERCADE_LIBFUTURO_FIT AND BALLERCADE_LIBFUTURO_PROVIDER)
  message(FATAL_ERROR
    "BALLERCADE_LIBFUTURO_FIT and BALLERCADE_LIBFUTURO_PROVIDER are separate routes; configure them in different build directories")
endif()
if(BALLERCADE_LIBFUTURO_FIT OR BALLERCADE_LIBFUTURO_PROVIDER)
  include(cmake/LibfuturoFit.cmake)
endif()

if(BALLERCADE_LIBFUTURO_PROVIDER)
  include(GNUInstallDirs)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/THIRD-PARTY-NOTICES.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/ballercade")
endif()

option(BALLERCADE_SANITIZERS
  "Instrument Ballercade and optional host-fit targets with ASan and UBSan" OFF)
if(BALLERCADE_SANITIZERS)
  if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    message(FATAL_ERROR "BALLERCADE_SANITIZERS requires Clang or GCC")
  endif()

  set(_ballercade_sanitizer_targets
    ballercade_machine
    ballercade_fixture_generator
    ballercade_machine_tests
    ballercade-run
    ballercade_libretro
    ballercade_libretro_tests
    libfuturo
    nesturbator
    nesturbator_cpu
    ballercade_libfuturo_tests
    ballercade_libfuturo_provider_consumer)
  foreach(_target IN LISTS _ballercade_sanitizer_targets)
    if(TARGET "${_target}")
      target_compile_options("${_target}" PRIVATE
        -fsanitize=address,undefined -fno-sanitize-recover=undefined
        -fno-omit-frame-pointer)
    endif()
  endforeach()
  set(_ballercade_sanitizer_link_targets
    ballercade_fixture_generator
    ballercade_machine_tests
    ballercade-run
    ballercade_libretro
    ballercade_libretro_tests
    ballercade_libfuturo_tests
    ballercade_libfuturo_provider_consumer)
  foreach(_target IN LISTS _ballercade_sanitizer_link_targets)
    if(TARGET "${_target}")
      target_link_options("${_target}" PRIVATE -fsanitize=address,undefined)
    endif()
  endforeach()
  unset(_ballercade_sanitizer_targets)
  unset(_ballercade_sanitizer_link_targets)
endif()
