# Acquire a pinned single header (chips/z80.h, or the web adapter's
# libfuturo.h) into a shared, hash-verified cache.
#
# Run as its own process so the lock covers only this check-download-rename:
#
#   cmake -DHEADER=<path> -DSHA256=<hex> -DURL=<url> -P cmake/fetch_z80.cmake
#
# A lock held in the including CMakeLists.txt would serialize two concurrent
# configures for their whole duration; here it is released when this script
# exits. The download lands on a unique temporary name and is renamed into
# place only when the destination is absent, so a reader never sees a partial
# file and two racing configures cannot both install one.
if(NOT DEFINED HEADER OR NOT DEFINED SHA256 OR NOT DEFINED URL)
  message(FATAL_ERROR "HEADER, SHA256 and URL were not configured")
endif()

get_filename_component(header_directory "${HEADER}" DIRECTORY)
file(MAKE_DIRECTORY "${header_directory}")

# GUARD PROCESS releases the lock if this process dies, so a killed configure
# cannot wedge the cache for every later build.
file(LOCK "${HEADER}.lock" GUARD PROCESS TIMEOUT 120)

if(NOT EXISTS "${HEADER}")
  string(RANDOM LENGTH 12 unique)
  set(temporary "${HEADER}.tmp-${unique}")
  # EXPECTED_HASH makes CMake delete a mismatched download itself; TLS_VERIFY
  # keeps the transport authenticated.
  file(DOWNLOAD "${URL}" "${temporary}"
    EXPECTED_HASH "SHA256=${SHA256}"
    TLS_VERIFY ON
    STATUS download_status)
  list(GET download_status 0 download_code)
  if(NOT download_code EQUAL 0)
    file(REMOVE "${temporary}")
    message(FATAL_ERROR "Could not acquire the pinned ${HEADER} (${download_status})")
  endif()
  # Atomic on POSIX; on Windows it fails if the destination exists, which cannot
  # happen under the lock because this branch only runs when it is absent.
  file(RENAME "${temporary}" "${HEADER}")
endif()
