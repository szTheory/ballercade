# Audit the installed libfuturo package from inside the consumer project.
#
# This runs in CMake script mode (cmake -P) as the
# ballercade_libfuturo_installed_package CTest. Every input is passed
# explicitly, so the audit has no knowledge of the producer build, staging
# directory or checkout. It re-reads the marker, manifest and version file at
# test time and re-hashes the archive that the consumer actually linked.

foreach(_required IN ITEMS
    LF_INSTALL_PREFIX LF_PACKAGE_CONFIG_DIR LF_PACKAGE_VERSION LF_MANIFEST
    LF_MARKER LF_LIBFUTURO_ARCHIVE LF_SDK_COMMIT LF_FORBIDDEN_PATHS
    LF_EXPECTED_PATCH_SHA256 LF_EXPECTED_NESTURBATOR_COMMIT
    LF_EXPECTED_Z80_SHA256)
  if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
    message(FATAL_ERROR "installed package audit: ${_required} is required")
  endif()
endforeach()

function(_audit_fail message)
  message(FATAL_ERROR "installed package audit: ${message}")
endfunction()

# Canonicalize the prefix so containment and relative-path checks agree with
# CMake's normalized paths even when TMPDIR is a symlink (for example
# /var -> /private/var on Darwin).
file(REAL_PATH "${LF_INSTALL_PREFIX}" _install_prefix_real)

# --- marker ---------------------------------------------------------------
if(NOT EXISTS "${LF_MARKER}")
  _audit_fail("the provider marker is missing: ${LF_MARKER}")
endif()
file(STRINGS "${LF_MARKER}" _marker_lines)
list(LENGTH _marker_lines _marker_line_count)
if(NOT _marker_line_count EQUAL 2)
  _audit_fail("the provider marker must contain exactly two key=value lines")
endif()
list(FIND _marker_lines "package_version=${LF_PACKAGE_VERSION}" _marker_version)
if(_marker_version EQUAL -1)
  _audit_fail("the provider marker does not advertise package_version=${LF_PACKAGE_VERSION}")
endif()
list(FIND _marker_lines "provider=ballercade" _marker_provider)
if(_marker_provider EQUAL -1)
  _audit_fail("the provider marker does not identify provider=ballercade")
endif()

# --- manifest parse -------------------------------------------------------
if(NOT EXISTS "${LF_MANIFEST}")
  _audit_fail("the provider manifest is missing: ${LF_MANIFEST}")
endif()
file(STRINGS "${LF_MANIFEST}" _manifest_lines)

set(_manifest_keys)
foreach(_line IN LISTS _manifest_lines)
  if(NOT _line MATCHES "^[a-z0-9_]+=.+$")
    _audit_fail("a manifest line is not key=value: ${_line}")
  endif()
  string(REGEX MATCH "^[a-z0-9_]+" _key "${_line}")
  list(APPEND _manifest_keys "${_key}")
  string(REGEX REPLACE "^[a-z0-9_]+=" "" _value "${_line}")
  set("MANIFEST_${_key}" "${_value}")
endforeach()

list(LENGTH _manifest_keys _manifest_key_count)
if(NOT _manifest_key_count EQUAL 11)
  _audit_fail("the provider manifest must contain exactly eleven key=value lines")
endif()

set(_sorted_keys ${_manifest_keys})
list(SORT _sorted_keys)
if(NOT "${_manifest_keys}" STREQUAL "${_sorted_keys}")
  _audit_fail("the provider manifest keys are not sorted")
endif()

set(_dedup_keys ${_manifest_keys})
list(REMOVE_DUPLICATES _dedup_keys)
list(LENGTH _dedup_keys _dedup_count)
if(NOT _dedup_count EQUAL _manifest_key_count)
  _audit_fail("the provider manifest has a duplicate key")
endif()

set(_expected_keys
  archive_sha256
  behavior_revision_v1
  behavior_revision_v2
  libfuturo_commit
  nesturbator_commit
  notices
  package_version
  patch_sha256
  profile_ids
  provider
  z80_sha256)
if(NOT "${_sorted_keys}" STREQUAL "${_expected_keys}")
  _audit_fail("the provider manifest key set does not match the documented eleven keys")
endif()

# --- manifest values ------------------------------------------------------
if(NOT MANIFEST_provider STREQUAL "ballercade")
  _audit_fail("manifest provider is '${MANIFEST_provider}', expected ballercade")
endif()
if(NOT MANIFEST_package_version STREQUAL "${LF_PACKAGE_VERSION}")
  _audit_fail("manifest package_version is '${MANIFEST_package_version}', expected ${LF_PACKAGE_VERSION}")
endif()
if(NOT MANIFEST_libfuturo_commit STREQUAL "${LF_SDK_COMMIT}")
  _audit_fail("manifest libfuturo_commit does not equal the pinned SDK commit")
endif()
if(NOT MANIFEST_nesturbator_commit STREQUAL "${LF_EXPECTED_NESTURBATOR_COMMIT}")
  _audit_fail("manifest nesturbator_commit does not equal the expected Nesturbator commit")
endif()
if(NOT MANIFEST_patch_sha256 STREQUAL "${LF_EXPECTED_PATCH_SHA256}")
  _audit_fail("manifest patch_sha256 does not equal the expected provider patch digest")
endif()
if(NOT MANIFEST_z80_sha256 STREQUAL "${LF_EXPECTED_Z80_SHA256}")
  _audit_fail("manifest z80_sha256 does not equal the expected Z80 header digest")
endif()
if(NOT MANIFEST_behavior_revision_v1 STREQUAL "5")
  _audit_fail("manifest behavior_revision_v1 is not 5")
endif()
if(NOT MANIFEST_behavior_revision_v2 STREQUAL "6")
  _audit_fail("manifest behavior_revision_v2 is not 6")
endif()
string(FIND "${MANIFEST_profile_ids}" "ballercade-astrocade-home-v1" _profile_v1)
if(_profile_v1 EQUAL -1)
  _audit_fail("manifest profile_ids does not name ballercade-astrocade-home-v1")
endif()
string(FIND "${MANIFEST_profile_ids}" "ballercade-astrocade-home-v2" _profile_v2)
if(_profile_v2 EQUAL -1)
  _audit_fail("manifest profile_ids does not name ballercade-astrocade-home-v2")
endif()

# --- notices, two-way -----------------------------------------------------
string(REPLACE "," ";" _notice_paths "${MANIFEST_notices}")
if(NOT _notice_paths)
  _audit_fail("manifest notices is empty")
endif()
foreach(_notice IN LISTS _notice_paths)
  if(_notice STREQUAL "")
    _audit_fail("manifest notices contains an empty path")
  endif()
  if(IS_ABSOLUTE "${_notice}")
    set(_notice_path "${_notice}")
  else()
    set(_notice_path "${LF_INSTALL_PREFIX}/${_notice}")
  endif()
  if(NOT EXISTS "${_notice_path}")
    _audit_fail("manifest notices names a missing installed file: ${_notice}")
  endif()
endforeach()

file(GLOB_RECURSE _installed_files LIST_DIRECTORIES false "${LF_INSTALL_PREFIX}/*")
set(_installed_notice_count 0)
foreach(_installed_file IN LISTS _installed_files)
  get_filename_component(_basename "${_installed_file}" NAME)
  string(TOUPPER "${_basename}" _basename_upper)
  # Match any basename that looks like a license or notice, not just LICENSE
  # and THIRD-PARTY-NOTICES*, because optional upstream components install
  # notices under other names (THIRD_PARTY_NOTICES.md, SingleStepTests-LICENSE,
  # THIRD-PARTY-ymfm.txt, NOTICE).
  if(_basename_upper MATCHES "(LICENSE|NOTICE|COPYING|THIRD[-_]PARTY)")
    math(EXPR _installed_notice_count "${_installed_notice_count} + 1")
    file(REAL_PATH "${_installed_file}" _installed_file_real)
    file(RELATIVE_PATH _relative "${_install_prefix_real}" "${_installed_file_real}")
    list(FIND _notice_paths "${_relative}" _listed)
    if(_listed EQUAL -1)
      list(FIND _notice_paths "${_installed_file_real}" _listed_absolute)
      if(_listed_absolute EQUAL -1)
        _audit_fail("an installed notice is absent from manifest notices: ${_relative}")
      endif()
    endif()
  endif()
endforeach()
if(_installed_notice_count EQUAL 0)
  _audit_fail("the installed prefix contains no notice files (vacuous notices check)")
endif()

# --- archive digest -------------------------------------------------------
if(NOT EXISTS "${LF_LIBFUTURO_ARCHIVE}")
  _audit_fail("the selected LibFuturo archive is missing: ${LF_LIBFUTURO_ARCHIVE}")
endif()
file(SHA256 "${LF_LIBFUTURO_ARCHIVE}" _archive_sha256)
if(NOT MANIFEST_archive_sha256 STREQUAL "${_archive_sha256}")
  _audit_fail("manifest archive_sha256 does not equal the installed archive digest")
endif()

# --- package config version file -----------------------------------------
set(_version_file "${LF_PACKAGE_CONFIG_DIR}/libfuturoConfigVersion.cmake")
if(NOT EXISTS "${_version_file}")
  _audit_fail("the package config version file is missing: ${_version_file}")
endif()
file(READ "${_version_file}" _version_text)
string(REPLACE "." "\\." _version_regex "${LF_PACKAGE_VERSION}")
if(NOT _version_text MATCHES "PACKAGE_VERSION \"${_version_regex}\"")
  _audit_fail("the package config version file does not declare PACKAGE_VERSION \"${LF_PACKAGE_VERSION}\"")
endif()

# --- forbidden producer paths --------------------------------------------
string(REPLACE "|" ";" _forbidden_paths "${LF_FORBIDDEN_PATHS}")
file(READ "${LF_MANIFEST}" _manifest_text)
file(READ "${LF_MARKER}" _marker_text)
set(_forbidden_hexes)
foreach(_forbidden IN LISTS _forbidden_paths)
  if(_forbidden STREQUAL "")
    continue()
  endif()
  string(HEX "${_forbidden}" _forbidden_hex)
  list(APPEND _forbidden_hexes "${_forbidden_hex}")
  string(FIND "${_manifest_text}" "${_forbidden}" _found_manifest)
  if(NOT _found_manifest EQUAL -1)
    _audit_fail("the installed manifest refers to a removed producer path")
  endif()
  string(FIND "${_marker_text}" "${_forbidden}" _found_marker)
  if(NOT _found_marker EQUAL -1)
    _audit_fail("the installed marker refers to a removed producer path")
  endif()
  string(FIND "${_version_text}" "${_forbidden}" _found_version)
  if(NOT _found_version EQUAL -1)
    _audit_fail("the installed package config version file refers to a removed producer path")
  endif()
endforeach()

# Scan every installed file, not only the three metadata files above, so the
# standalone audit also covers exported CMake target/config files, headers and
# the archive. HEX keeps the comparison binary-safe.
#
# Sanitizer instrumentation embeds source paths in binary metadata, so an
# instrumented archive is not a shipped artifact and is skipped here; the
# digest and symbol gates still cover it. Every text file is always scanned.
if(NOT DEFINED LF_SANITIZERS OR LF_SANITIZERS STREQUAL "")
  set(LF_SANITIZERS OFF)
endif()
set(_scanned_file_count 0)
foreach(_installed_file IN LISTS _installed_files)
  file(READ "${_installed_file}" _installed_hex HEX)
  if(LF_SANITIZERS)
    string(FIND "${_installed_hex}" "00" _nul_position)
    if(NOT _nul_position EQUAL -1)
      continue()
    endif()
  endif()
  math(EXPR _scanned_file_count "${_scanned_file_count} + 1")
  foreach(_forbidden_hex IN LISTS _forbidden_hexes)
    string(FIND "${_installed_hex}" "${_forbidden_hex}" _found_installed)
    if(NOT _found_installed EQUAL -1)
      _audit_fail("an installed file refers to a removed producer path: ${_installed_file}")
    endif()
  endforeach()
endforeach()
if(_scanned_file_count EQUAL 0)
  _audit_fail("the installed prefix contains no files to scan (vacuous path scan)")
endif()

message(STATUS "installed package audit: marker, manifest, version file, notices, archive digest and every installed file verified")
