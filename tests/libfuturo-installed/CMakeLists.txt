cmake_minimum_required(VERSION 3.25)
project(ballercade_installed_libfuturo_consumer LANGUAGES C)

foreach(_required IN ITEMS
    LF_PACKAGE_CONFIG_DIR LF_PACKAGE_VERSION LF_INSTALL_PREFIX LF_BOOT_FIXTURE
    LF_CART_FIXTURE LF_REPORT LF_TARGET_REPORT LF_SDK_COMMIT
    LF_MANIFEST LF_MARKER LF_EXPECTED_PATCH_SHA256
    LF_EXPECTED_NESTURBATOR_COMMIT LF_EXPECTED_Z80_SHA256)
  if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
    message(FATAL_ERROR "${_required} is required")
  endif()
endforeach()

if(NOT EXISTS "${LF_BOOT_FIXTURE}" OR NOT EXISTS "${LF_CART_FIXTURE}")
  message(FATAL_ERROR "The generated provider fixtures are required")
endif()

find_package(libfuturo ${LF_PACKAGE_VERSION} EXACT CONFIG REQUIRED NO_DEFAULT_PATH
  PATHS "${LF_PACKAGE_CONFIG_DIR}")

if(NOT TARGET libfuturo::libfuturo OR NOT TARGET nesturbator::nesturbator)
  message(FATAL_ERROR
    "The installed package must export libfuturo::libfuturo and nesturbator::nesturbator")
endif()

file(REAL_PATH "${LF_INSTALL_PREFIX}" _lf_prefix_real)

function(_check_not_forbidden value)
  foreach(_forbidden IN LISTS LF_FORBIDDEN_PATHS)
    if(_forbidden STREQUAL "")
      continue()
    endif()
    string(FIND "${value}" "${_forbidden}" _forbidden_position)
    if(NOT _forbidden_position EQUAL -1)
      message(FATAL_ERROR
        "Installed package metadata refers to a removed producer path: ${_forbidden}")
    endif()
  endforeach()
endfunction()

function(_check_imported_target target out_archive out_includes)
  get_target_property(_type "${target}" TYPE)
  get_target_property(_imported "${target}" IMPORTED)
  if(NOT _imported OR NOT _type STREQUAL "STATIC_LIBRARY")
    message(FATAL_ERROR "${target} must be an imported static archive")
  endif()

  get_target_property(_configs "${target}" IMPORTED_CONFIGURATIONS)
  set(_locations)
  foreach(_config IN LISTS _configs)
    string(TOUPPER "${_config}" _config_upper)
    get_target_property(_location "${target}" "IMPORTED_LOCATION_${_config_upper}")
    if(_location AND NOT _location MATCHES "-NOTFOUND$")
      list(APPEND _locations "${_location}")
    endif()
  endforeach()
  if(NOT _locations)
    get_target_property(_location "${target}" IMPORTED_LOCATION)
    if(_location AND NOT _location MATCHES "-NOTFOUND$")
      list(APPEND _locations "${_location}")
    endif()
  endif()
  if(NOT _locations)
    message(FATAL_ERROR "${target} has no installed archive location")
  endif()

  set(_selected_archive "")
  foreach(_location IN LISTS _locations)
    _check_not_forbidden("${_location}")
    if(NOT IS_ABSOLUTE "${_location}" OR NOT EXISTS "${_location}")
      message(FATAL_ERROR "${target} archive does not resolve to an existing file: ${_location}")
    endif()
    file(REAL_PATH "${_location}" _archive_real)
    cmake_path(IS_PREFIX _lf_prefix_real "${_archive_real}" NORMALIZE _inside_prefix)
    if(NOT _inside_prefix)
      message(FATAL_ERROR "${target} archive is outside the moved prefix: ${_archive_real}")
    endif()
    if(NOT _selected_archive)
      set(_selected_archive "${_archive_real}")
    endif()
  endforeach()

  get_target_property(_include_dirs "${target}" INTERFACE_INCLUDE_DIRECTORIES)
  if(NOT _include_dirs)
    message(FATAL_ERROR "${target} has no exported interface include directories")
  endif()
  set(_real_include_dirs)
  foreach(_include_dir IN LISTS _include_dirs)
    _check_not_forbidden("${_include_dir}")
    if(_include_dir MATCHES "^\\$<" OR NOT IS_ABSOLUTE "${_include_dir}" OR
       NOT IS_DIRECTORY "${_include_dir}")
      message(FATAL_ERROR "${target} has an unresolved interface include path: ${_include_dir}")
    endif()
    file(REAL_PATH "${_include_dir}" _include_real)
    cmake_path(IS_PREFIX _lf_prefix_real "${_include_real}" NORMALIZE _include_inside)
    if(NOT _include_inside)
      message(FATAL_ERROR
        "${target} interface include directory is outside the moved prefix: ${_include_real}")
    endif()
    list(APPEND _real_include_dirs "${_include_real}")
  endforeach()

  set(${out_archive} "${_selected_archive}" PARENT_SCOPE)
  set(${out_includes} "${_real_include_dirs}" PARENT_SCOPE)
endfunction()

_check_imported_target(libfuturo::libfuturo _libfuturo_archive _libfuturo_includes)
_check_imported_target(nesturbator::nesturbator _nesturbator_archive _nesturbator_includes)

get_target_property(_libfuturo_links libfuturo::libfuturo INTERFACE_LINK_LIBRARIES)
if(NOT _libfuturo_links MATCHES "nesturbator::nesturbator")
  message(FATAL_ERROR "libfuturo's exported static target must retain Nesturbator linkage")
endif()
_check_not_forbidden("${_libfuturo_links}")

file(WRITE "${LF_TARGET_REPORT}"
  "libfuturo_archive=${_libfuturo_archive}\n"
  "nesturbator_archive=${_nesturbator_archive}\n"
  "libfuturo_includes=${_libfuturo_includes}\n"
  "nesturbator_includes=${_nesturbator_includes}\n"
  "package_version=${libfuturo_VERSION}\n"
  "package_config_dir=${libfuturo_DIR}\n")

add_executable(ballercade_libfuturo_installed_consumer
  tests/libfuturo_provider_consumer.c)
target_link_libraries(ballercade_libfuturo_installed_consumer PRIVATE
  libfuturo::libfuturo)
target_compile_definitions(ballercade_libfuturo_installed_consumer PRIVATE
  "BALLERCADE_LIBFUTURO_COMMIT=\"${LF_SDK_COMMIT}\"")
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(ballercade_libfuturo_installed_consumer PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

option(LF_SANITIZERS "Use ASan and UBSan with the instrumented test SDK" OFF)
if(LF_SANITIZERS)
  target_compile_options(ballercade_libfuturo_installed_consumer PRIVATE
    -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
  target_link_options(ballercade_libfuturo_installed_consumer PRIVATE -fsanitize=address,undefined)
endif()

enable_testing()
add_test(NAME ballercade_libfuturo_relocated
  COMMAND ballercade_libfuturo_installed_consumer
    "${LF_BOOT_FIXTURE}" "${LF_CART_FIXTURE}" "${LF_REPORT}")
set_tests_properties(ballercade_libfuturo_relocated PROPERTIES
  LABELS ballercade TIMEOUT 60)

# The installed-package audit runs in CMake script mode and re-reads every
# provenance file at test time. The semicolon-separated forbidden-path list is
# converted to a pipe-separated string so it survives the -D argument as one
# value.
string(REPLACE ";" "|" _lf_forbidden_paths "${LF_FORBIDDEN_PATHS}")
add_test(NAME ballercade_libfuturo_installed_package
  COMMAND ${CMAKE_COMMAND}
    "-DLF_INSTALL_PREFIX=${LF_INSTALL_PREFIX}"
    "-DLF_PACKAGE_CONFIG_DIR=${LF_PACKAGE_CONFIG_DIR}"
    "-DLF_PACKAGE_VERSION=${LF_PACKAGE_VERSION}"
    "-DLF_MANIFEST=${LF_MANIFEST}"
    "-DLF_MARKER=${LF_MARKER}"
    "-DLF_LIBFUTURO_ARCHIVE=${_libfuturo_archive}"
    "-DLF_SDK_COMMIT=${LF_SDK_COMMIT}"
    "-DLF_FORBIDDEN_PATHS=${_lf_forbidden_paths}"
    "-DLF_EXPECTED_PATCH_SHA256=${LF_EXPECTED_PATCH_SHA256}"
    "-DLF_EXPECTED_NESTURBATOR_COMMIT=${LF_EXPECTED_NESTURBATOR_COMMIT}"
    "-DLF_EXPECTED_Z80_SHA256=${LF_EXPECTED_Z80_SHA256}"
    "-DLF_SANITIZERS=${LF_SANITIZERS}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/check_installed_package.cmake")
set_tests_properties(ballercade_libfuturo_installed_package PROPERTIES
  LABELS ballercade TIMEOUT 60)
