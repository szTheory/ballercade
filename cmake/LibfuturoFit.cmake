include(FetchContent)
include("${CMAKE_CURRENT_LIST_DIR}/BallercadeProviderVersion.cmake")

set(BALLERCADE_LIBFUTURO_COMMIT
  "3fa087b6faada31427d9fd0e1e80ccf378391a80")
set(_ballercade_libfuturo_repository
  "https://github.com/szTheory/libfuturo.git")

FetchContent_Declare(ballercade_libfuturo_source
  GIT_REPOSITORY "${_ballercade_libfuturo_repository}"
  GIT_TAG "${BALLERCADE_LIBFUTURO_COMMIT}"
  GIT_SHALLOW FALSE
  GIT_PROGRESS TRUE
  # LibFuturo keeps its planning in a private submodule. The public tree must
  # build without private data or credentials, so fetch no submodules.
  GIT_SUBMODULES ""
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

set(_ballercade_libfuturo_sdk_source
  "${ballercade_libfuturo_source_SOURCE_DIR}")
if(BALLERCADE_LIBFUTURO_PROVIDER)
  set(_ballercade_provider_overlay
    "${CMAKE_CURRENT_BINARY_DIR}/_deps/ballercade_libfuturo_provider-src")
  get_filename_component(_ballercade_overlay_parent
    "${_ballercade_provider_overlay}" DIRECTORY)
  file(REAL_PATH "${CMAKE_BINARY_DIR}" _ballercade_build_root_real)
  file(REAL_PATH "${_ballercade_overlay_parent}"
    _ballercade_overlay_parent_real)
  cmake_path(IS_PREFIX _ballercade_build_root_real
    "${_ballercade_overlay_parent_real}" NORMALIZE
    _ballercade_overlay_parent_in_build)
  if(NOT _ballercade_overlay_parent_in_build)
    message(FATAL_ERROR
      "Ballercade provider staging parent resolves outside the build root: ${_ballercade_overlay_parent_real}")
  endif()
  file(MAKE_DIRECTORY "${_ballercade_overlay_parent}")
  cmake_path(IS_PREFIX CMAKE_BINARY_DIR
    "${_ballercade_provider_overlay}" NORMALIZE _ballercade_overlay_in_build)
  if(NOT _ballercade_overlay_in_build OR IS_SYMLINK "${_ballercade_provider_overlay}")
    message(FATAL_ERROR
      "Ballercade provider overlay must be a real directory below the build root: ${_ballercade_provider_overlay}")
  endif()

  set(_ballercade_provider_patch
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LibfuturoBallercadeProvider.patch")
  set(_ballercade_provider_sources
    "${CMAKE_CURRENT_SOURCE_DIR}/src/host/libfuturo.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/machine/machine.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/machine/machine_internal.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/ballercade.h"
    "${BALLERCADE_Z80_HEADER}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/host/ballercade_cadence.h")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_ballercade_provider_patch}" ${_ballercade_provider_sources})
  file(SHA256 "${_ballercade_provider_patch}" _ballercade_patch_sha256)
  set(_ballercade_provider_manifest
    "commit=${BALLERCADE_LIBFUTURO_COMMIT}\npatch_sha=${_ballercade_patch_sha256}\n")
  list(GET _ballercade_provider_sources 0 _ballercade_adapter_source)
  list(GET _ballercade_provider_sources 1 _ballercade_machine_source)
  list(GET _ballercade_provider_sources 2 _ballercade_machine_header_source)
  list(GET _ballercade_provider_sources 3 _ballercade_public_header_source)
  list(GET _ballercade_provider_sources 4 _ballercade_z80_source)
  list(GET _ballercade_provider_sources 5 _ballercade_cadence_header_source)
  set(_ballercade_provider_hash_keys
    adapter_sha machine_sha machine_header_sha public_header_sha z80_sha
    cadence_header_sha)
  foreach(_key IN LISTS _ballercade_provider_hash_keys)
    if(_key STREQUAL "adapter_sha")
      set(_input "${_ballercade_adapter_source}")
    elseif(_key STREQUAL "machine_sha")
      set(_input "${_ballercade_machine_source}")
    elseif(_key STREQUAL "machine_header_sha")
      set(_input "${_ballercade_machine_header_source}")
    elseif(_key STREQUAL "public_header_sha")
      set(_input "${_ballercade_public_header_source}")
    elseif(_key STREQUAL "cadence_header_sha")
      set(_input "${_ballercade_cadence_header_source}")
    else()
      set(_input "${_ballercade_z80_source}")
    endif()
    file(SHA256 "${_input}" _input_sha256)
    string(APPEND _ballercade_provider_manifest "${_key}=${_input_sha256}\n")
  endforeach()
  file(SHA256 "${_ballercade_z80_source}" _ballercade_provider_z80_sha256)
  if(NOT _ballercade_provider_z80_sha256 STREQUAL BALLERCADE_Z80_SHA256)
    message(FATAL_ERROR "Ballercade provider overlay input has an unexpected z80.h digest")
  endif()

  # Provenance inputs for the installed package manifest. These are exported so
  # the install-time writer records the same pins the source route verified.
  set(BALLERCADE_PROVIDER_PATCH_SHA256 "${_ballercade_patch_sha256}")
  set(BALLERCADE_NESTURBATOR_COMMIT
    "2338608ab184f040620a30d17756f5e06a42d4e3")
  set(BALLERCADE_PROVIDER_PROFILE_IDS
    "ballercade-astrocade-home-v1,ballercade-astrocade-home-v2")
  set(BALLERCADE_PROVIDER_BEHAVIOR_V1 "5")
  set(BALLERCADE_PROVIDER_BEHAVIOR_V2 "6")

  function(_ballercade_verify_provider_overlay overlay_path)
    if(NOT IS_DIRECTORY "${overlay_path}" OR IS_SYMLINK "${overlay_path}")
      message(FATAL_ERROR "Ballercade provider overlay is not a managed directory: ${overlay_path}")
    endif()
    file(REAL_PATH "${CMAKE_BINARY_DIR}" _build_real)
    file(REAL_PATH "${overlay_path}" _overlay_real)
    cmake_path(IS_PREFIX _build_real "${_overlay_real}" NORMALIZE _inside_build)
    if(NOT _inside_build)
      message(FATAL_ERROR "Ballercade provider overlay resolves outside the build root")
    endif()

    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${overlay_path}" rev-parse --show-toplevel
      RESULT_VARIABLE _root_result OUTPUT_VARIABLE _git_root
      OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_VARIABLE _root_error)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${overlay_path}" remote get-url origin
      RESULT_VARIABLE _origin_result OUTPUT_VARIABLE _origin
      OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_VARIABLE _origin_error)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${overlay_path}" rev-parse HEAD
      RESULT_VARIABLE _revision_result OUTPUT_VARIABLE _revision
      OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_VARIABLE _revision_error)
    if(NOT _root_result EQUAL 0 OR NOT _origin_result EQUAL 0 OR
       NOT _revision_result EQUAL 0)
      message(FATAL_ERROR "Could not verify Ballercade provider overlay Git identity: ${_root_error}${_origin_error}${_revision_error}")
    endif()
    file(REAL_PATH "${_git_root}" _git_root_real)
    if(NOT _git_root_real STREQUAL _overlay_real OR
       NOT _origin STREQUAL _ballercade_libfuturo_repository OR
       NOT _revision STREQUAL BALLERCADE_LIBFUTURO_COMMIT)
      message(FATAL_ERROR "Ballercade provider overlay is a foreign or wrong-revision checkout")
    endif()

    set(_manifest_path "${overlay_path}/.ballercade-provider-manifest")
    set(_stored_patch_path "${overlay_path}/.ballercade-provider.patch")
    if(NOT EXISTS "${_manifest_path}" OR NOT EXISTS "${_stored_patch_path}")
      message(FATAL_ERROR "Ballercade provider overlay is missing its managed-input record")
    endif()
    file(STRINGS "${_manifest_path}" _manifest_lines)
    foreach(_line IN LISTS _manifest_lines)
      if(_line MATCHES "^([a-z0-9_]+)=(.*)$")
        set("_stored_${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}")
      endif()
    endforeach()
    file(SHA256 "${_stored_patch_path}" _actual_stored_patch_sha)
    if(NOT _actual_stored_patch_sha STREQUAL "${_stored_patch_sha}")
      message(FATAL_ERROR "Ballercade provider overlay patch copy drifted")
    endif()
    file(READ "${_stored_patch_path}" _stored_patch_text)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${overlay_path}" diff --binary --abbrev=7 HEAD
      RESULT_VARIABLE _diff_result OUTPUT_VARIABLE _actual_patch
      ERROR_VARIABLE _diff_error)
    # The checked-in patch omits Git's one-space blank context lines. Keep the
    # byte-checked patch digest above, but compare both representations with
    # only those blank context lines normalized.
    string(REPLACE "\n \n" "\n\n" _stored_patch_text "${_stored_patch_text}")
    string(REPLACE "\n \n" "\n\n" _actual_patch "${_actual_patch}")
    if(NOT _diff_result EQUAL 0 OR NOT _actual_patch STREQUAL _stored_patch_text)
      message(FATAL_ERROR "Ballercade provider overlay tracked files drifted: ${_diff_error}")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${overlay_path}" diff --check
      RESULT_VARIABLE _check_result OUTPUT_VARIABLE _check_output
      ERROR_VARIABLE _check_error)
    if(NOT _check_result EQUAL 0)
      message(FATAL_ERROR "Ballercade provider patch has whitespace errors: ${_check_output}${_check_error}")
    endif()

    set(_overlay_file_paths
      src/ballercade_adapter.c
      src/ballercade_cadence.h
      src/machine/machine.c
      src/machine/machine_internal.h
      include/ballercade.h
      src/machine/z80.h)
    set(_overlay_file_expected_sha
      "${_stored_adapter_sha}"
      "${_stored_cadence_header_sha}"
      "${_stored_machine_sha}"
      "${_stored_machine_header_sha}"
      "${_stored_public_header_sha}"
      "${_stored_z80_sha}")
    list(LENGTH _overlay_file_paths _file_count)
    math(EXPR _last_file "${_file_count} - 1")
    foreach(_index RANGE 0 ${_last_file})
      list(GET _overlay_file_paths ${_index} _relative_path)
      list(GET _overlay_file_expected_sha ${_index} _expected_sha)
      file(SHA256 "${overlay_path}/${_relative_path}" _actual_sha)
      if(NOT _actual_sha STREQUAL _expected_sha)
        message(FATAL_ERROR
          "Ballercade provider overlay input drifted: ${_relative_path} (expected ${_expected_sha}, got ${_actual_sha})")
      endif()
    endforeach()

    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${overlay_path}" status
      --porcelain=v1 --untracked-files=all --ignore-submodules=none
      RESULT_VARIABLE _status_result OUTPUT_VARIABLE _actual_status
      OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_VARIABLE _status_error)
    set(_expected_status
      " M CMakeLists.txt\n M include/libfuturo/libfuturo.h\n M src/cogmaster_adapter.c\n M src/colecoloco_adapter.c\n M src/gabbaboy_adapter.c\n M src/genewhip_adapter.c\n M src/libfuturo_internal.h\n M src/muhtari_adapter.c\n M src/nesturbator_adapter.c\n M src/synthetic.c\n M src/twentysixhundo_adapter.c\n?? .ballercade-provider-manifest\n?? .ballercade-provider.patch\n?? include/ballercade.h\n?? src/ballercade_adapter.c\n?? src/ballercade_cadence.h\n?? src/machine/machine.c\n?? src/machine/machine_internal.h\n?? src/machine/z80.h")
    if(NOT _status_result EQUAL 0 OR NOT _actual_status STREQUAL _expected_status)
      message(FATAL_ERROR "Ballercade provider overlay has unexpected files or Git state: ${_actual_status}${_status_error}")
    endif()
  endfunction()

  set(_ballercade_overlay_reuse FALSE)
  if(EXISTS "${_ballercade_provider_overlay}")
    _ballercade_verify_provider_overlay("${_ballercade_provider_overlay}")
    file(READ "${_ballercade_provider_overlay}/.ballercade-provider-manifest"
      _existing_manifest)
    if(_existing_manifest STREQUAL _ballercade_provider_manifest)
      set(_ballercade_overlay_reuse TRUE)
    endif()
  endif()

  if(NOT _ballercade_overlay_reuse)
    string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef _stage_nonce)
    set(_ballercade_provider_staging
      "${_ballercade_overlay_parent}/ballercade_libfuturo_provider-stage-${_stage_nonce}")
    if(EXISTS "${_ballercade_provider_staging}" OR
       IS_SYMLINK "${_ballercade_provider_staging}")
      message(FATAL_ERROR
        "Ballercade provider staging path already exists: ${_ballercade_provider_staging}")
    endif()
    cmake_path(IS_PREFIX CMAKE_BINARY_DIR
      "${_ballercade_provider_staging}" NORMALIZE _ballercade_stage_in_build)
    if(NOT _ballercade_stage_in_build)
      message(FATAL_ERROR "Ballercade provider staging directory escaped the build root")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" clone --no-hardlinks --quiet
      "${ballercade_libfuturo_source_SOURCE_DIR}" "${_ballercade_provider_staging}"
      RESULT_VARIABLE _clone_result ERROR_VARIABLE _clone_error)
    if(NOT _clone_result EQUAL 0)
      file(REMOVE_RECURSE "${_ballercade_provider_staging}")
      message(FATAL_ERROR "Could not stage the verified libfuturo checkout: ${_clone_error}")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_ballercade_provider_staging}"
      checkout --detach "${BALLERCADE_LIBFUTURO_COMMIT}"
      RESULT_VARIABLE _checkout_result ERROR_VARIABLE _checkout_error)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_ballercade_provider_staging}"
      remote set-url origin "${_ballercade_libfuturo_repository}"
      RESULT_VARIABLE _set_origin_result ERROR_VARIABLE _set_origin_error)
    if(NOT _checkout_result EQUAL 0 OR NOT _set_origin_result EQUAL 0)
      file(REMOVE_RECURSE "${_ballercade_provider_staging}")
      message(FATAL_ERROR "Could not pin staged libfuturo checkout: ${_checkout_error}${_set_origin_error}")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_ballercade_provider_staging}"
      apply --check "${_ballercade_provider_patch}"
      RESULT_VARIABLE _patch_check_result ERROR_VARIABLE _patch_check_error)
    if(NOT _patch_check_result EQUAL 0)
      file(REMOVE_RECURSE "${_ballercade_provider_staging}")
      message(FATAL_ERROR "Ballercade provider patch does not apply to the pinned SDK: ${_patch_check_error}")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${_ballercade_provider_staging}"
      apply "${_ballercade_provider_patch}"
      RESULT_VARIABLE _patch_result ERROR_VARIABLE _patch_error)
    if(NOT _patch_result EQUAL 0)
      file(REMOVE_RECURSE "${_ballercade_provider_staging}")
      message(FATAL_ERROR "Could not apply Ballercade provider patch: ${_patch_error}")
    endif()

    file(MAKE_DIRECTORY "${_ballercade_provider_staging}/src/machine"
      "${_ballercade_provider_staging}/include")
    file(COPY_FILE "${_ballercade_adapter_source}"
      "${_ballercade_provider_staging}/src/ballercade_adapter.c")
    file(COPY_FILE "${_ballercade_cadence_header_source}"
      "${_ballercade_provider_staging}/src/ballercade_cadence.h")
    file(COPY_FILE "${_ballercade_machine_source}"
      "${_ballercade_provider_staging}/src/machine/machine.c")
    file(COPY_FILE "${_ballercade_machine_header_source}"
      "${_ballercade_provider_staging}/src/machine/machine_internal.h")
    file(COPY_FILE "${_ballercade_public_header_source}"
      "${_ballercade_provider_staging}/include/ballercade.h")
    file(COPY_FILE "${_ballercade_z80_source}"
      "${_ballercade_provider_staging}/src/machine/z80.h")
    file(COPY_FILE "${_ballercade_provider_patch}"
      "${_ballercade_provider_staging}/.ballercade-provider.patch")
    file(WRITE "${_ballercade_provider_staging}/.ballercade-provider-manifest"
      "${_ballercade_provider_manifest}")
    _ballercade_verify_provider_overlay("${_ballercade_provider_staging}")

    if(EXISTS "${_ballercade_provider_overlay}")
      set(_old_overlay "${_ballercade_provider_overlay}.old-${_stage_nonce}")
      file(RENAME "${_ballercade_provider_overlay}" "${_old_overlay}"
        RESULT _old_overlay_result)
      if(_old_overlay_result)
        file(REMOVE_RECURSE "${_ballercade_provider_staging}")
        message(FATAL_ERROR "Could not replace the prior managed provider overlay: ${_old_overlay_result}")
      endif()
    endif()
    file(RENAME "${_ballercade_provider_staging}" "${_ballercade_provider_overlay}"
      RESULT _new_overlay_result)
    if(_new_overlay_result)
      if(DEFINED _old_overlay AND EXISTS "${_old_overlay}")
        file(RENAME "${_old_overlay}" "${_ballercade_provider_overlay}")
      endif()
      message(FATAL_ERROR "Could not activate the staged provider overlay: ${_new_overlay_result}")
    endif()
    if(DEFINED _old_overlay AND EXISTS "${_old_overlay}")
      file(REMOVE_RECURSE "${_old_overlay}")
    endif()
  endif()
  set(_ballercade_libfuturo_sdk_source "${_ballercade_provider_overlay}")
endif()

set(_ballercade_previous_build_testing "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
set(LIBFUTURO_ENABLE_MUHTARI OFF)
set(LIBFUTURO_ENABLE_GABBABOY OFF)
set(LIBFUTURO_BUILD_WEB OFF)
set(LIBFUTURO_NESTURBATOR_EXPERIMENTAL_PACKAGE OFF)
add_subdirectory(
  "${_ballercade_libfuturo_sdk_source}"
  "${ballercade_libfuturo_source_BINARY_DIR}")
set(BUILD_TESTING "${_ballercade_previous_build_testing}")
unset(_ballercade_previous_build_testing)

if(NOT TARGET libfuturo::libfuturo)
  message(FATAL_ERROR "Pinned libfuturo did not provide libfuturo::libfuturo")
endif()

if(BUILD_TESTING AND BALLERCADE_LIBFUTURO_FIT)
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

if(BUILD_TESTING AND BALLERCADE_LIBFUTURO_PROVIDER)
  add_executable(ballercade_libfuturo_provider_consumer
    tests/libfuturo_provider_consumer.c)
  add_dependencies(ballercade_libfuturo_provider_consumer
    ballercade_fixture_files)
  target_link_libraries(ballercade_libfuturo_provider_consumer PRIVATE
    libfuturo::libfuturo)
  target_compile_definitions(ballercade_libfuturo_provider_consumer PRIVATE
    "BALLERCADE_LIBFUTURO_COMMIT=\"${BALLERCADE_LIBFUTURO_COMMIT}\"")
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ballercade_libfuturo_provider_consumer PRIVATE
      -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  endif()
  add_test(NAME ballercade_libfuturo_provider_source
    COMMAND ballercade_libfuturo_provider_consumer
      "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}"
      "${CMAKE_CURRENT_BINARY_DIR}/ballercade-libfuturo-source.report")
  set_tests_properties(ballercade_libfuturo_provider_source PROPERTIES
    LABELS ballercade TIMEOUT 60)

  add_executable(ballercade_libfuturo_cadence
    tests/libfuturo_cadence.c)
  target_include_directories(ballercade_libfuturo_cadence PRIVATE
    include src/host)
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ballercade_libfuturo_cadence PRIVATE
      ${BALLERCADE_WARNING_FLAGS})
  endif()
  add_test(NAME ballercade_libfuturo_cadence
    COMMAND ballercade_libfuturo_cadence)
  set_tests_properties(ballercade_libfuturo_cadence PROPERTIES
    LABELS ballercade TIMEOUT 30)

  add_executable(ballercade_libfuturo_v1_caller
    tests/libfuturo_v1_caller.c)
  add_dependencies(ballercade_libfuturo_v1_caller ballercade_fixture_files)
  target_include_directories(ballercade_libfuturo_v1_caller PRIVATE include)
  target_link_libraries(ballercade_libfuturo_v1_caller PRIVATE
    libfuturo::libfuturo)
  target_compile_definitions(ballercade_libfuturo_v1_caller PRIVATE
    "BALLERCADE_LIBFUTURO_COMMIT=\"${BALLERCADE_LIBFUTURO_COMMIT}\"")
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ballercade_libfuturo_v1_caller PRIVATE
      ${BALLERCADE_WARNING_FLAGS})
  endif()
  add_test(NAME ballercade_libfuturo_v1_caller
    COMMAND ballercade_libfuturo_v1_caller
      "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")
  set_tests_properties(ballercade_libfuturo_v1_caller PROPERTIES
    LABELS ballercade TIMEOUT 60)

  add_executable(ballercade_libfuturo_v2_consumer
    tests/libfuturo_v2_consumer.c)
  add_dependencies(ballercade_libfuturo_v2_consumer ballercade_fixture_files)
  target_include_directories(ballercade_libfuturo_v2_consumer PRIVATE
    tests)
  target_link_libraries(ballercade_libfuturo_v2_consumer PRIVATE
    libfuturo::libfuturo)
  target_compile_definitions(ballercade_libfuturo_v2_consumer PRIVATE
    "BALLERCADE_LIBFUTURO_COMMIT=\"${BALLERCADE_LIBFUTURO_COMMIT}\"")
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ballercade_libfuturo_v2_consumer PRIVATE
      ${BALLERCADE_WARNING_FLAGS})
  endif()
  add_test(NAME ballercade_libfuturo_v2_consumer
    COMMAND ballercade_libfuturo_v2_consumer
      "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")
  set_tests_properties(ballercade_libfuturo_v2_consumer PROPERTIES
    LABELS ballercade TIMEOUT 60)

  add_executable(ballercade_libfuturo_long_session
    tests/libfuturo_long_session.c)
  add_dependencies(ballercade_libfuturo_long_session ballercade_fixture_files)
  target_link_libraries(ballercade_libfuturo_long_session PRIVATE
    libfuturo::libfuturo)
  target_compile_definitions(ballercade_libfuturo_long_session PRIVATE
    "BALLERCADE_LIBFUTURO_COMMIT=\"${BALLERCADE_LIBFUTURO_COMMIT}\"")
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ballercade_libfuturo_long_session PRIVATE
      ${BALLERCADE_WARNING_FLAGS})
  endif()
  add_test(NAME ballercade_libfuturo_long_session
    COMMAND ballercade_libfuturo_long_session
      "${BALLERCADE_BOOT_FILE}" "${BALLERCADE_CART_FILE}")
  set_tests_properties(ballercade_libfuturo_long_session PROPERTIES
    LABELS ballercade TIMEOUT 300)

  add_custom_target(ballercade_libfuturo_provider_gate
    DEPENDS ballercade_libfuturo_provider_consumer
      ballercade_libfuturo_cadence
      ballercade_libfuturo_v1_caller ballercade_libfuturo_v2_consumer
      ballercade_libfuturo_long_session
      ballercade_fixture_files libfuturo)
endif()
