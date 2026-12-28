cmake_minimum_required(VERSION 3.25)
project(ballercade VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
include(CTest)

# Project-owned targets share one warning policy. GNU on non-Windows treats any
# new warning as an error so the Linux CI compiler fails closed; Windows MinGW
# and pinned third-party targets keep their current policy.
set(BALLERCADE_WARNING_FLAGS)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  set(BALLERCADE_WARNING_FLAGS -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
    list(APPEND BALLERCADE_WARNING_FLAGS -Werror)
  endif()
endif()

set(BALLERCADE_Z80_SHA256 "6ca70ffd91b1bdbaf00f7a41e7092b326145fd1c95dcdd7bb01183370de734f3")
# One pinned header serves every build directory instead of one download per
# configure. These are plain variables, not cache entries: the environment must
# take effect on every configure, and a cached empty value would silently win
# after the first run.
if(DEFINED ENV{BALLERCADE_DEPS_CACHE})
  set(BALLERCADE_DEPS_CACHE "$ENV{BALLERCADE_DEPS_CACHE}")
elseif(DEFINED ENV{XDG_CACHE_HOME})
  set(BALLERCADE_DEPS_CACHE "$ENV{XDG_CACHE_HOME}/ballercade/deps")
elseif(WIN32 AND DEFINED ENV{LOCALAPPDATA})
  set(BALLERCADE_DEPS_CACHE "$ENV{LOCALAPPDATA}/ballercade/deps")
else()
  set(BALLERCADE_DEPS_CACHE "$ENV{HOME}/.cache/ballercade/deps")
endif()
set(BALLERCADE_Z80_DIR "${BALLERCADE_DEPS_CACHE}/chips")
set(BALLERCADE_Z80_HEADER "${BALLERCADE_Z80_DIR}/z80.h")
# The acquisition runs in its own `cmake -P` process so its file(LOCK) covers
# only the check-download-rename; a lock in this file would serialize two
# concurrent configures for their whole duration.
execute_process(
  COMMAND "${CMAKE_COMMAND}"
    "-DHEADER=${BALLERCADE_Z80_HEADER}"
    "-DSHA256=${BALLERCADE_Z80_SHA256}"
    "-DURL=https://raw.githubusercontent.com/floooh/chips/7ef8776f637a6424ac615da64de6b968b06de791/chips/z80.h"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/fetch_z80.cmake"
  RESULT_VARIABLE BALLERCADE_Z80_FETCH_RESULT)
if(NOT BALLERCADE_Z80_FETCH_RESULT EQUAL 0)
  message(FATAL_ERROR "Could not acquire the pinned chips/z80.h (exit ${BALLERCADE_Z80_FETCH_RESULT})")
endif()
# The cache is shared and survives a build directory, so every configure proves
# the bytes again rather than trusting whoever wrote them first.
file(SHA256 "${BALLERCADE_Z80_HEADER}" BALLERCADE_Z80_ACTUAL_SHA256)
if(NOT BALLERCADE_Z80_ACTUAL_SHA256 STREQUAL BALLERCADE_Z80_SHA256)
  message(FATAL_ERROR "Pinned chips/z80.h hash mismatch: ${BALLERCADE_Z80_ACTUAL_SHA256}")
endif()
# The path is passed as a -D argument instead of being baked into the script:
# on Windows the LOCALAPPDATA fallback yields a backslash path, and CMake does
# not escape backslashes when it writes file contents, so an embedded path would
# make `cmake -P` fail with "Invalid character escape '\U'". An argument is
# never re-parsed, so the path survives verbatim.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/verify_z80.cmake"
  "if(NOT DEFINED HEADER)\n  message(FATAL_ERROR \"HEADER was not configured\")\nendif()\nfile(SHA256 \"\${HEADER}\" actual)\nif(NOT actual STREQUAL \"${BALLERCADE_Z80_SHA256}\")\n  message(FATAL_ERROR \"Pinned chips/z80.h hash mismatch: \${actual}\")\nendif()\n")
add_custom_target(ballercade_verify_z80 ALL
  COMMAND "${CMAKE_COMMAND}"
    "-DHEADER=${BALLERCADE_Z80_HEADER}"
    -P "${CMAKE_CURRENT_BINARY_DIR}/verify_z80.cmake"
  VERBATIM)

add_library(ballercade_machine STATIC src/machine/machine.c)
add_dependencies(ballercade_machine ballercade_verify_z80)
set_target_properties(ballercade_machine PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  C_VISIBILITY_PRESET hidden)
target_include_directories(ballercade_machine PUBLIC include)
target_include_directories(ballercade_machine SYSTEM PRIVATE "${BALLERCADE_Z80_DIR}")
target_compile_options(ballercade_machine PRIVATE ${BALLERCADE_WARNING_FLAGS})

add_library(ballercade_machine_debug STATIC src/machine/machine.c)
add_dependencies(ballercade_machine_debug ballercade_verify_z80)
set_target_properties(ballercade_machine_debug PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  C_VISIBILITY_PRESET hidden)
target_compile_definitions(ballercade_machine_debug PRIVATE BALLERCADE_MACHINE_DEBUG=1)
target_include_directories(ballercade_machine_debug PUBLIC include src/machine)
target_include_directories(ballercade_machine_debug SYSTEM PRIVATE "${BALLERCADE_Z80_DIR}")
target_compile_options(ballercade_machine_debug PRIVATE ${BALLERCADE_WARNING_FLAGS})

add_library(ballercade_content STATIC
  src/content/sha1.c
  src/content/identity.c
  src/content/control_table.c
  src/content/presets.c
  src/content/control_map.c)
set_target_properties(ballercade_content PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  C_VISIBILITY_PRESET hidden)
target_include_directories(ballercade_content PUBLIC include src/content)
target_compile_options(ballercade_content PRIVATE ${BALLERCADE_WARNING_FLAGS})

add_executable(ballercade_fixture_generator tests/generate_fixture.c)
target_compile_options(ballercade_fixture_generator PRIVATE ${BALLERCADE_WARNING_FLAGS})
set(BALLERCADE_BOOT_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-boot.bin")
set(BALLERCADE_CART_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-cart.bin")
add_custom_command(OUTPUT "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}"
  COMMAND ballercade_fixture_generator "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}"
  DEPENDS ballercade_fixture_generator
  VERBATIM)
add_custom_target(ballercade_fixture_files DEPENDS "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")

add_executable(ballercade_graphics_cart_generator tests/generate_graphics_cart.c)
target_compile_options(ballercade_graphics_cart_generator PRIVATE ${BALLERCADE_WARNING_FLAGS})
set(BALLERCADE_GRAPHICS_CART_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-graphics-cart.bin")
add_custom_command(OUTPUT "${BALLERCADE_GRAPHICS_CART_FILE}"
  COMMAND ballercade_graphics_cart_generator "${BALLERCADE_GRAPHICS_CART_FILE}"
  DEPENDS ballercade_graphics_cart_generator
  VERBATIM)
add_custom_target(ballercade_graphics_cart_file DEPENDS "${BALLERCADE_GRAPHICS_CART_FILE}")

set(BALLERCADE_POLLED_CART_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-polled-cart.bin")
add_custom_command(OUTPUT "${BALLERCADE_POLLED_CART_FILE}"
  COMMAND ballercade_graphics_cart_generator --polled "${BALLERCADE_POLLED_CART_FILE}"
  DEPENDS ballercade_graphics_cart_generator
  VERBATIM)
add_custom_target(ballercade_polled_cart_file DEPENDS "${BALLERCADE_POLLED_CART_FILE}")

add_executable(ballercade_machine_tests tests/test_machine.c)
add_dependencies(ballercade_machine_tests ballercade_fixture_files)
target_link_libraries(ballercade_machine_tests PRIVATE ballercade_machine_debug
                          $<$<NOT:$<BOOL:${MSVC}>>:m>)
target_compile_options(ballercade_machine_tests PRIVATE ${BALLERCADE_WARNING_FLAGS})

foreach(test_name IN ITEMS magic magic_expand magic_transform intercept ports bus block_io palette_rgb sound_tones sound_noise sound_modulation sound_reset sound_volume scanline_irq irq_pulse irq_clearing irq_trace reset devices keypad_columns boundaries determinism port08_dump)
  add_test(NAME "ballercade_${test_name}"
    COMMAND ballercade_machine_tests --case "${test_name}"
      --boot "${BALLERCADE_BOOT_FILE}" --cart "${BALLERCADE_CART_FILE}")
  set_tests_properties("ballercade_${test_name}" PROPERTIES LABELS ballercade TIMEOUT 60)
endforeach()

add_executable(ballercade_content_tests tests/test_content.c)
add_dependencies(ballercade_content_tests ballercade_fixture_files)
target_link_libraries(ballercade_content_tests PRIVATE ballercade_content
                          $<$<NOT:$<BOOL:${MSVC}>>:m>)
target_compile_options(ballercade_content_tests PRIVATE ${BALLERCADE_WARNING_FLAGS})

add_executable(ballercade-run tools/ballercade-run.c)
target_link_libraries(ballercade-run PRIVATE ballercade_machine_debug)
target_compile_options(ballercade-run PRIVATE ${BALLERCADE_WARNING_FLAGS})

option(BALLERCADE_LIBRETRO "Build the Libretro module and its dynamic ABI harness" OFF)
if(BALLERCADE_LIBRETRO)
  if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux|Windows)$")
    message(FATAL_ERROR "BALLERCADE_LIBRETRO is supported on macOS, Linux and Windows")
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
  target_include_directories(ballercade_libretro PRIVATE include)
  target_include_directories(ballercade_libretro SYSTEM PRIVATE "${BALLERCADE_LIBRETRO_DIR}")
  target_link_libraries(ballercade_libretro PRIVATE ballercade_machine ballercade_content)
  target_compile_options(ballercade_libretro PRIVATE ${BALLERCADE_WARNING_FLAGS})
  set_target_properties(ballercade_libretro PROPERTIES
    PREFIX ""
    OUTPUT_NAME "ballercade_libretro"
    C_VISIBILITY_PRESET hidden)

  if(BUILD_TESTING)
    add_executable(ballercade_libretro_tests tests/test_libretro.c)
    add_dependencies(ballercade_libretro_tests ballercade_fixture_files)
    target_include_directories(ballercade_libretro_tests SYSTEM PRIVATE "${BALLERCADE_LIBRETRO_DIR}")
    target_link_libraries(ballercade_libretro_tests PRIVATE ballercade_machine ballercade_content ${CMAKE_DL_LIBS})
    target_compile_options(ballercade_libretro_tests PRIVATE ${BALLERCADE_WARNING_FLAGS})

    add_test(NAME ballercade_libretro COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")
    set_tests_properties(ballercade_libretro PROPERTIES LABELS ballercade TIMEOUT 60)
    add_test(NAME ballercade_libretro_boundaries COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}" --boundaries)
    set_tests_properties(ballercade_libretro_boundaries PROPERTIES LABELS ballercade TIMEOUT 60)
    add_test(NAME ballercade_libretro_graphics COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_GRAPHICS_CART_FILE}" --graphics)
    set_tests_properties(ballercade_libretro_graphics PROPERTIES LABELS ballercade TIMEOUT 60)
    add_test(NAME ballercade_libretro_options COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}" --options)
    set_tests_properties(ballercade_libretro_options PROPERTIES LABELS ballercade TIMEOUT 60)
    add_test(NAME ballercade_libretro_players COMMAND ballercade_libretro_tests
      "$<TARGET_FILE:ballercade_libretro>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}" --players)
    set_tests_properties(ballercade_libretro_players PROPERTIES LABELS ballercade TIMEOUT 60)
    add_custom_target(ballercade_libretro_gate
      DEPENDS ballercade_libretro ballercade_libretro_tests ballercade_fixture_files ballercade_graphics_cart_file)
  endif()
endif()

if(BUILD_TESTING)
  add_test(NAME ballercade_runner
    COMMAND "${CMAKE_COMMAND}"
      "-DRUNNER=$<TARGET_FILE:ballercade-run>"
      "-DBOOT=${BALLERCADE_BOOT_FILE}"
      "-DCART=${BALLERCADE_CART_FILE}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_runner.cmake")
  set_tests_properties(ballercade_runner PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_identity_once
    COMMAND "${CMAKE_COMMAND}"
      "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/host/libretro.c"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_identity_once.cmake")
  set_tests_properties(ballercade_identity_once PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_identity_once_bypass
    COMMAND "${CMAKE_COMMAND}"
      "-DGUARD=${CMAKE_CURRENT_SOURCE_DIR}/tests/check_identity_once.cmake"
      "-DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/identity_once_bypass.c"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_identity_once_negative.cmake")
  set_tests_properties(ballercade_identity_once_bypass PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_identity_once_star_comment_bypass
    COMMAND "${CMAKE_COMMAND}"
      "-DGUARD=${CMAKE_CURRENT_SOURCE_DIR}/tests/check_identity_once.cmake"
      "-DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/identity_once_star_comment_bypass.c"
      "-DEXPECT_COUNT=2"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_identity_once_negative.cmake")
  set_tests_properties(ballercade_identity_once_star_comment_bypass PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_libfuturo_contract_proposal
    COMMAND "${CMAKE_COMMAND}"
      "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/docs/libfuturo-contract-v2-proposal.md"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_libfuturo_contract_proposal.cmake")
  set_tests_properties(ballercade_libfuturo_contract_proposal PROPERTIES LABELS ballercade TIMEOUT 60)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME ballercade_control_table
    COMMAND "${Python3_EXECUTABLE}" -I
      "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate-control-table.py"
      --mame "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/astrocde.xml"
      --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt"
      --assignments "${CMAKE_CURRENT_SOURCE_DIR}/data/controls/assignments.tsv"
      --generated "${CMAKE_CURRENT_SOURCE_DIR}/data/controls/generated_fixtures.tsv"
      --check "${CMAKE_CURRENT_SOURCE_DIR}/src/content/control_table.inc"
      --check-doc "${CMAKE_CURRENT_SOURCE_DIR}/docs/control-profiles.md")
  set_tests_properties(ballercade_control_table PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_control_table_generator
    COMMAND "${Python3_EXECUTABLE}" -I
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_control_table_generator.py")
  set_tests_properties(ballercade_control_table_generator PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_claims
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_claims.py")
  set_tests_properties(ballercade_claims PROPERTIES LABELS ballercade TIMEOUT 180
    ENVIRONMENT "BALLERCADE_GRAPHICS_CART=${BALLERCADE_GRAPHICS_CART_FILE};BALLERCADE_REQUIRE_GRAPHICS_CART=1")
  add_test(NAME ballercade_reference_pin
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_pin.py")
  set_tests_properties(ballercade_reference_pin PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_identity_fixtures
    COMMAND ballercade_content_tests --case identity_fixtures --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_identity_fixtures PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_sha1
    COMMAND ballercade_content_tests --case sha1 --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_sha1 PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_identity
    COMMAND ballercade_content_tests --case identity --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_identity PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_table_provenance
    COMMAND ballercade_content_tests --case table_provenance --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_table_provenance PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_preset_default
    COMMAND ballercade_content_tests --case preset_default --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_preset_default PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_preset_validate
    COMMAND ballercade_content_tests --case preset_validate --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_preset_validate PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_preset_port
    COMMAND ballercade_content_tests --case preset_port --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_preset_port PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_control_map
    COMMAND ballercade_content_tests --case control_map_parse --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_control_map PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_control_map_reject
    COMMAND ballercade_content_tests --case control_map_reject --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_control_map_reject PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_content_control_resolve
    COMMAND ballercade_content_tests --case control_resolve --cart "${BALLERCADE_CART_FILE}" --pin "${CMAKE_CURRENT_SOURCE_DIR}/data/mame/PIN.txt")
  set_tests_properties(ballercade_content_control_resolve PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_public_boundary
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_public_boundary.py")
  # The boundary suite builds and inspects several temporary repositories; it
  # measured ~24-29 s on a warm machine after the shared-class refactor, so the
  # 180 s ceiling leaves room for a loaded CI host.
  set_tests_properties(ballercade_public_boundary PROPERTIES LABELS ballercade TIMEOUT 180)
  add_test(NAME ballercade_eol
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_eol.py")
  set_tests_properties(ballercade_eol PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_runner_dump
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_runner_dump.py"
      "$<TARGET_FILE:ballercade-run>" "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_GRAPHICS_CART_FILE}"
      "${BALLERCADE_POLLED_CART_FILE}")
  set_tests_properties(ballercade_runner_dump PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_reference_compare
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reference_compare.py" -v)
  set_tests_properties(ballercade_reference_compare PROPERTIES LABELS ballercade TIMEOUT 60
    ENVIRONMENT "BALLERCADE_REQUIRE_RUNNER=1;BALLERCADE_RUNNER=$<TARGET_FILE:ballercade-run>;BALLERCADE_BOOT=${BALLERCADE_BOOT_FILE};BALLERCADE_GRAPHICS_CART=${BALLERCADE_GRAPHICS_CART_FILE}")
  add_test(NAME ballercade_compare_audio
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compare_audio.py")
  set_tests_properties(ballercade_compare_audio PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_graphics_cart
    COMMAND "${CMAKE_COMMAND}"
      "-DCART=${BALLERCADE_GRAPHICS_CART_FILE}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_graphics_cart.cmake")
  set_tests_properties(ballercade_graphics_cart PROPERTIES LABELS ballercade TIMEOUT 60)
  add_test(NAME ballercade_polled_cart
    COMMAND "${CMAKE_COMMAND}"
      "-DCART=${BALLERCADE_POLLED_CART_FILE}"
      -DKIND=polled
      -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_graphics_cart.cmake")
  set_tests_properties(ballercade_polled_cart PROPERTIES LABELS ballercade TIMEOUT 60)
  set(BALLERCADE_DEBUG_SYMBOL_ARGS
    "-DNM=${CMAKE_NM}"
    "-DSHIPPED=$<TARGET_FILE:ballercade_machine>"
    "-DDEBUG=$<TARGET_FILE:ballercade_machine_debug>")
  set(BALLERCADE_DEBUG_SYMBOL_DEPENDS ballercade_machine ballercade_machine_debug)
  if(TARGET ballercade_libretro)
    list(APPEND BALLERCADE_DEBUG_SYMBOL_ARGS "-DMODULE=$<TARGET_FILE:ballercade_libretro>")
    list(APPEND BALLERCADE_DEBUG_SYMBOL_DEPENDS ballercade_libretro)
  endif()
  if(CMAKE_NM)
    add_test(NAME ballercade_debug_symbol
      COMMAND "${CMAKE_COMMAND}" ${BALLERCADE_DEBUG_SYMBOL_ARGS}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_debug_symbol.cmake")
    set_tests_properties(ballercade_debug_symbol PROPERTIES LABELS ballercade TIMEOUT 60)
  else()
    message(WARNING "CMAKE_NM not found; the debug accessor symbol check is not registered")
  endif()
  add_custom_target(ballercade_native_gate DEPENDS ballercade-run ballercade_machine_tests ballercade_content_tests ballercade_fixture_files
    ballercade_graphics_cart_file ballercade_polled_cart_file ${BALLERCADE_DEBUG_SYMBOL_DEPENDS})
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
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
      "${CMAKE_CURRENT_SOURCE_DIR}/THIRD-PARTY-NOTICES.md"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/ballercade")

  # Install-time exact-version overlay: the pinned SDK installs a 0.4.0
  # ConfigVersion file, so this rule runs after it and replaces it with a
  # Ballercade one. The SDK source and its build fingerprint are untouched, so
  # the v1 report stays byte-identical.
  include(CMakePackageConfigHelpers)
  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/libfuturoConfigVersion-${BALLERCADE_PROVIDER_PACKAGE_VERSION}.cmake"
    VERSION "${BALLERCADE_PROVIDER_PACKAGE_VERSION}"
    COMPATIBILITY ExactVersion)
  # GNUInstallDirs permits absolute LIBDIR/DATADIR values. Join the prefix only
  # when the value is relative, and resolve it in the install script against the
  # prefix the install is actually using, so `cmake --install --prefix` works.
  cmake_path(IS_ABSOLUTE CMAKE_INSTALL_LIBDIR _lf_libdir_absolute)
  cmake_path(IS_ABSOLUTE CMAKE_INSTALL_DATADIR _lf_datadir_absolute)
  set(BALLERCADE_PROVIDER_LIBDIR "${CMAKE_INSTALL_LIBDIR}")
  set(BALLERCADE_PROVIDER_DATADIR "${CMAKE_INSTALL_DATADIR}")
  set(BALLERCADE_PROVIDER_LIBDIR_ABSOLUTE "${_lf_libdir_absolute}")
  set(BALLERCADE_PROVIDER_DATADIR_ABSOLUTE "${_lf_datadir_absolute}")
  set(BALLERCADE_PROVIDER_NOTICE_DIR "${CMAKE_INSTALL_DATADIR}")
  # file(INSTALL) skips a destination it considers up to date, and the upstream
  # 0.4.0 file was just installed with a newer timestamp. Remove it first so the
  # overlay is copied unconditionally.
  if(_lf_libdir_absolute)
    install(CODE "file(REMOVE \"\$ENV{DESTDIR}${CMAKE_INSTALL_LIBDIR}/cmake/libfuturo/libfuturoConfigVersion.cmake\")")
  else()
    install(CODE "file(REMOVE \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/cmake/libfuturo/libfuturoConfigVersion.cmake\")")
  endif()
  install(FILES
      "${CMAKE_CURRENT_BINARY_DIR}/libfuturoConfigVersion-${BALLERCADE_PROVIDER_PACKAGE_VERSION}.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/libfuturo"
    RENAME libfuturoConfigVersion.cmake)

  # The marker is the cheap identity a consumer can inspect without CMake.
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-provider.marker"
    "package_version=${BALLERCADE_PROVIDER_PACKAGE_VERSION}\nprovider=ballercade\n")
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/ballercade-provider.marker"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/libfuturo")

  # The manifest writer runs after the upstream archive install so it hashes
  # the archive that actually landed in the prefix.
  configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BallercadeProviderManifest.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/BallercadeProviderManifest.cmake"
    @ONLY)
  install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/BallercadeProviderManifest.cmake")
endif()

# The web module itself is built by tools/build-web-module.sh. This option only
# compiles its adapter natively and checks the reference behind its hashes.
# Everything stays inside the if(): the mutation scripts configure a partial
# source copy.
option(BALLERCADE_WEB_ADAPTER
  "Build the web module's LibFuturo adapter and its native reference" OFF)
if(BALLERCADE_WEB_ADAPTER)
  include(cmake/WebModulePins.cmake)
  # One directory per pinned commit, on the include path of the web targets
  # only: the FIT route brings an older header of the same name into this tree.
  set(BALLERCADE_WEB_LIBFUTURO_DIR
    "${BALLERCADE_DEPS_CACHE}/libfuturo/${BALLERCADE_WEB_LIBFUTURO_COMMIT}/include")
  set(BALLERCADE_WEB_LIBFUTURO_HEADER
    "${BALLERCADE_WEB_LIBFUTURO_DIR}/libfuturo/libfuturo.h")
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
      "-DHEADER=${BALLERCADE_WEB_LIBFUTURO_HEADER}"
      "-DSHA256=${BALLERCADE_WEB_LIBFUTURO_HEADER_SHA256}"
      "-DURL=https://raw.githubusercontent.com/szTheory/libfuturo/${BALLERCADE_WEB_LIBFUTURO_COMMIT}/include/libfuturo/libfuturo.h"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/fetch_z80.cmake"
    RESULT_VARIABLE BALLERCADE_WEB_HEADER_FETCH_RESULT)
  if(NOT BALLERCADE_WEB_HEADER_FETCH_RESULT EQUAL 0)
    message(FATAL_ERROR "Could not acquire the pinned libfuturo.h (exit ${BALLERCADE_WEB_HEADER_FETCH_RESULT})")
  endif()
  file(SHA256 "${BALLERCADE_WEB_LIBFUTURO_HEADER}" BALLERCADE_WEB_HEADER_ACTUAL_SHA256)
  if(NOT BALLERCADE_WEB_HEADER_ACTUAL_SHA256 STREQUAL BALLERCADE_WEB_LIBFUTURO_HEADER_SHA256)
    message(FATAL_ERROR "Pinned libfuturo.h hash mismatch: ${BALLERCADE_WEB_HEADER_ACTUAL_SHA256}")
  endif()

  add_library(ballercade_libfuturo_web_adapter STATIC src/host/libfuturo_web.c)
  target_include_directories(ballercade_libfuturo_web_adapter PRIVATE include src/machine src/host)
  target_include_directories(ballercade_libfuturo_web_adapter SYSTEM PRIVATE
    "${BALLERCADE_WEB_LIBFUTURO_DIR}")
  target_compile_definitions(ballercade_libfuturo_web_adapter PRIVATE
    "LF_BUILD_ID=\"${BALLERCADE_WEB_BUILD_ID}\"")
  target_compile_options(ballercade_libfuturo_web_adapter PRIVATE ${BALLERCADE_WARNING_FLAGS})
  target_link_libraries(ballercade_libfuturo_web_adapter PRIVATE ballercade_machine)

  # Public machine header only, so the reference cannot borrow from the adapter.
  add_executable(ballercade_web_reference tests/libfuturo_web_reference.c)
  target_link_libraries(ballercade_web_reference PRIVATE ballercade_machine)
  target_compile_options(ballercade_web_reference PRIVATE ${BALLERCADE_WARNING_FLAGS})

  # Contract tests of the adapter, told the same build ID it was compiled with.
  add_executable(ballercade_web_adapter_tests tests/libfuturo_web_tests.c)
  target_include_directories(ballercade_web_adapter_tests PRIVATE include src/host)
  target_include_directories(ballercade_web_adapter_tests SYSTEM PRIVATE
    "${BALLERCADE_WEB_LIBFUTURO_DIR}")
  target_compile_definitions(ballercade_web_adapter_tests PRIVATE
    "LF_BUILD_ID=\"${BALLERCADE_WEB_BUILD_ID}\"")
  target_compile_options(ballercade_web_adapter_tests PRIVATE ${BALLERCADE_WARNING_FLAGS})
  target_link_libraries(ballercade_web_adapter_tests PRIVATE
    ballercade_libfuturo_web_adapter ballercade_machine)

  add_executable(ballercade_web_witness_cart_generator tests/generate_web_witness_cart.c)
  target_compile_options(ballercade_web_witness_cart_generator PRIVATE ${BALLERCADE_WARNING_FLAGS})
  set(BALLERCADE_WEB_WITNESS_2K_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-web-witness-2k.bin")
  set(BALLERCADE_WEB_WITNESS_4K_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-web-witness-4k.bin")
  set(BALLERCADE_WEB_WITNESS_8K_FILE "${CMAKE_CURRENT_BINARY_DIR}/ballercade-web-witness-8k.bin")
  add_custom_command(OUTPUT "${BALLERCADE_WEB_WITNESS_2K_FILE}"
    COMMAND ballercade_web_witness_cart_generator 2048 "${BALLERCADE_WEB_WITNESS_2K_FILE}"
    DEPENDS ballercade_web_witness_cart_generator
    VERBATIM)
  add_custom_command(OUTPUT "${BALLERCADE_WEB_WITNESS_4K_FILE}"
    COMMAND ballercade_web_witness_cart_generator 4096 "${BALLERCADE_WEB_WITNESS_4K_FILE}"
    DEPENDS ballercade_web_witness_cart_generator
    VERBATIM)
  add_custom_command(OUTPUT "${BALLERCADE_WEB_WITNESS_8K_FILE}"
    COMMAND ballercade_web_witness_cart_generator 8192 "${BALLERCADE_WEB_WITNESS_8K_FILE}"
    DEPENDS ballercade_web_witness_cart_generator
    VERBATIM)

  # One BCPK container for each fixture in tests/libfuturo_web/expected.json,
  # all with the generated boot program.
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(BALLERCADE_WEB_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/web-fixtures")
  set(BALLERCADE_WEB_CONTAINERS)
  macro(ballercade_web_container name cart)
    set(container "${BALLERCADE_WEB_FIXTURE_DIR}/${name}.bcpk")
    add_custom_command(OUTPUT "${container}"
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack-web-content.py"
        --firmware "${BALLERCADE_BOOT_FILE}" --cart "${cart}"
        --output "${container}"
      DEPENDS "${BALLERCADE_BOOT_FILE}" "${cart}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/pack-web-content.py"
      VERBATIM)
    list(APPEND BALLERCADE_WEB_CONTAINERS "${container}")
  endmacro()
  ballercade_web_container(tone "${BALLERCADE_CART_FILE}")
  ballercade_web_container(graphics "${BALLERCADE_GRAPHICS_CART_FILE}")
  ballercade_web_container(witness-2k "${BALLERCADE_WEB_WITNESS_2K_FILE}")
  ballercade_web_container(witness-4k "${BALLERCADE_WEB_WITNESS_4K_FILE}")
  ballercade_web_container(witness-8k "${BALLERCADE_WEB_WITNESS_8K_FILE}")

  if(BUILD_TESTING)
    add_test(NAME ballercade_web_adapter COMMAND ballercade_web_adapter_tests)
    set_tests_properties(ballercade_web_adapter PROPERTIES LABELS ballercade TIMEOUT 60)
    add_test(NAME ballercade_web_reference
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_reference.py"
        --reference "$<TARGET_FILE:ballercade_web_reference>"
        --fixtures "${BALLERCADE_WEB_FIXTURE_DIR}")
    set_tests_properties(ballercade_web_reference PROPERTIES LABELS ballercade TIMEOUT 60)
  endif()

  add_custom_target(ballercade_web_gate DEPENDS ${BALLERCADE_WEB_CONTAINERS})
  # Ordering on the fixture targets keeps a parallel build from generating the
  # boot and cartridge files twice.
  add_dependencies(ballercade_web_gate
    ballercade_libfuturo_web_adapter ballercade_web_adapter_tests
    ballercade_web_reference ballercade_web_witness_cart_generator
    ballercade_fixture_files ballercade_graphics_cart_file)
endif()

option(BALLERCADE_SANITIZERS
  "Instrument Ballercade and optional host-fit targets with ASan and UBSan" OFF)
if(BALLERCADE_SANITIZERS)
  if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    message(FATAL_ERROR "BALLERCADE_SANITIZERS requires Clang or GCC")
  endif()

  set(_ballercade_sanitizer_targets
    ballercade_machine
    ballercade_machine_debug
    ballercade_content
    ballercade_fixture_generator
    ballercade_graphics_cart_generator
    ballercade_machine_tests
    ballercade_content_tests
    ballercade-run
    ballercade_libretro
    ballercade_libretro_tests
    ballercade_libfuturo_web_adapter
    ballercade_web_adapter_tests
    ballercade_web_reference
    ballercade_web_witness_cart_generator
    libfuturo
    nesturbator
    nesturbator_cpu
    ballercade_libfuturo_tests
    ballercade_libfuturo_provider_consumer
    ballercade_libfuturo_cadence
    ballercade_libfuturo_v1_caller
    ballercade_libfuturo_v2_consumer
    ballercade_libfuturo_long_session)
  foreach(_target IN LISTS _ballercade_sanitizer_targets)
    if(TARGET "${_target}")
      target_compile_options("${_target}" PRIVATE
        -fsanitize=address,undefined -fno-sanitize-recover=undefined
        -fno-omit-frame-pointer)
    endif()
  endforeach()
  set(_ballercade_sanitizer_link_targets
    ballercade_fixture_generator
    ballercade_graphics_cart_generator
    ballercade_machine_tests
    ballercade_content_tests
    ballercade-run
    ballercade_libretro
    ballercade_libretro_tests
    ballercade_libfuturo_web_adapter
    ballercade_web_adapter_tests
    ballercade_web_reference
    ballercade_web_witness_cart_generator
    ballercade_libfuturo_tests
    ballercade_libfuturo_provider_consumer
    ballercade_libfuturo_cadence
    ballercade_libfuturo_v1_caller
    ballercade_libfuturo_v2_consumer
    ballercade_libfuturo_long_session)
  foreach(_target IN LISTS _ballercade_sanitizer_link_targets)
    if(TARGET "${_target}")
      target_link_options("${_target}" PRIVATE -fsanitize=address,undefined)
    endif()
  endforeach()
  unset(_ballercade_sanitizer_targets)
  unset(_ballercade_sanitizer_link_targets)
endif()
