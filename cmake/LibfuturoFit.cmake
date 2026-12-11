include(FetchContent)

set(BALLERCADE_LIBFUTURO_COMMIT
  "784e6295262390b7d3d45006604e3fbb9a09c95a")
set(_ballercade_libfuturo_repository
  "https://github.com/szTheory/libfuturo.git")

FetchContent_Declare(ballercade_libfuturo_source
  GIT_REPOSITORY "${_ballercade_libfuturo_repository}"
  GIT_TAG "${BALLERCADE_LIBFUTURO_COMMIT}"
  GIT_SHALLOW FALSE
  GIT_PROGRESS TRUE
  GIT_CONFIG
    http.connectTimeout=15
    http.lowSpeedLimit=1024
    http.lowSpeedTime=30
)
FetchContent_GetProperties(ballercade_libfuturo_source)
if(NOT ballercade_libfuturo_source_POPULATED)
  cmake_policy(PUSH)
  if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
  endif()
  FetchContent_Populate(ballercade_libfuturo_source)
  cmake_policy(POP)
endif()

cmake_path(IS_PREFIX CMAKE_BINARY_DIR
  "${ballercade_libfuturo_source_SOURCE_DIR}" NORMALIZE
  _ballercade_libfuturo_in_build_tree)
if(NOT _ballercade_libfuturo_in_build_tree)
  message(FATAL_ERROR
    "libfuturo source must be acquired inside the local build tree: ${ballercade_libfuturo_source_SOURCE_DIR}")
endif()

find_package(Git REQUIRED)
execute_process(
  COMMAND "${GIT_EXECUTABLE}" -C "${ballercade_libfuturo_source_SOURCE_DIR}"
    remote get-url origin
  RESULT_VARIABLE _ballercade_libfuturo_origin_result
  OUTPUT_VARIABLE _ballercade_libfuturo_origin
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_VARIABLE _ballercade_libfuturo_origin_error
)
if(NOT _ballercade_libfuturo_origin_result EQUAL 0 OR
   NOT _ballercade_libfuturo_origin STREQUAL
     _ballercade_libfuturo_repository)
  message(FATAL_ERROR
    "Expected public libfuturo origin ${_ballercade_libfuturo_repository}; got '${_ballercade_libfuturo_origin}': ${_ballercade_libfuturo_origin_error}")
endif()

execute_process(
  COMMAND "${GIT_EXECUTABLE}" -C "${ballercade_libfuturo_source_SOURCE_DIR}"
    rev-parse HEAD
  RESULT_VARIABLE _ballercade_libfuturo_revision_result
  OUTPUT_VARIABLE _ballercade_libfuturo_revision
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_VARIABLE _ballercade_libfuturo_revision_error
)
if(NOT _ballercade_libfuturo_revision_result EQUAL 0 OR
   NOT _ballercade_libfuturo_revision STREQUAL
     BALLERCADE_LIBFUTURO_COMMIT)
  message(FATAL_ERROR
    "Expected libfuturo ${BALLERCADE_LIBFUTURO_COMMIT}; got '${_ballercade_libfuturo_revision}': ${_ballercade_libfuturo_revision_error}")
endif()

execute_process(
  COMMAND "${GIT_EXECUTABLE}" -C "${ballercade_libfuturo_source_SOURCE_DIR}"
    status --porcelain=v1 --untracked-files=all --ignore-submodules=none
  RESULT_VARIABLE _ballercade_libfuturo_status_result
  OUTPUT_VARIABLE _ballercade_libfuturo_status
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_VARIABLE _ballercade_libfuturo_status_error
)
if(NOT _ballercade_libfuturo_status_result EQUAL 0)
  message(FATAL_ERROR
    "Could not inspect libfuturo source status: ${_ballercade_libfuturo_status_error}")
endif()
if(NOT _ballercade_libfuturo_status STREQUAL "")
  message(FATAL_ERROR
    "Pinned libfuturo source must be clean, including untracked files:\n${_ballercade_libfuturo_status}")
endif()

set(_ballercade_previous_build_testing "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
set(LIBFUTURO_ENABLE_MUHTARI OFF)
set(LIBFUTURO_ENABLE_GABBABOY OFF)
set(LIBFUTURO_BUILD_WEB OFF)
set(LIBFUTURO_NESTURBATOR_EXPERIMENTAL_PACKAGE OFF)
add_subdirectory(
  "${ballercade_libfuturo_source_SOURCE_DIR}"
  "${ballercade_libfuturo_source_BINARY_DIR}")
set(BUILD_TESTING "${_ballercade_previous_build_testing}")
unset(_ballercade_previous_build_testing)

if(NOT TARGET libfuturo::libfuturo)
  message(FATAL_ERROR "Pinned libfuturo did not provide libfuturo::libfuturo")
endif()

if(BUILD_TESTING)
  add_executable(ballercade_libfuturo_tests
    tests/libfuturo_projection.c
    tests/test_libfuturo_fit.c)
  add_dependencies(ballercade_libfuturo_tests ballercade_fixture_files)
  target_include_directories(ballercade_libfuturo_tests PRIVATE include)
  target_link_libraries(ballercade_libfuturo_tests PRIVATE
    ballercade_machine libfuturo::libfuturo)
  target_compile_definitions(ballercade_libfuturo_tests PRIVATE
    "BALLERCADE_LIBFUTURO_COMMIT=\"${BALLERCADE_LIBFUTURO_COMMIT}\"")
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ballercade_libfuturo_tests PRIVATE
      -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  endif()

  add_test(NAME ballercade_libfuturo_fit
    COMMAND ballercade_libfuturo_tests fit
      "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")
  set_tests_properties(ballercade_libfuturo_fit PROPERTIES
    LABELS ballercade TIMEOUT 30)
  add_test(NAME ballercade_libfuturo_boundaries
    COMMAND ballercade_libfuturo_tests boundaries
      "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")
  set_tests_properties(ballercade_libfuturo_boundaries PROPERTIES
    LABELS ballercade TIMEOUT 30)
  add_custom_target(ballercade_libfuturo_gate
    DEPENDS ballercade_libfuturo_tests ballercade_fixture_files libfuturo)
endif()
