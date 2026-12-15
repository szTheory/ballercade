# The debug snapshot accessor must exist only in the test-only debug machine
# library, and that library may differ from the shipped one by nothing else.
#
# Run: cmake -DNM=<nm> -DSHIPPED=<libballercade_machine.a>
#            -DDEBUG=<libballercade_machine_debug.a> [-DMODULE=<libretro module>]
#            -P tests/check_debug_symbol.cmake
foreach(_required NM SHIPPED DEBUG)
  if(NOT ${_required})
    message(FATAL_ERROR "check_debug_symbol: -D${_required}= is required")
  endif()
endforeach()

set(ACCESSOR "ballercade_debug_snapshot_read")

# Names of defined symbols, excluding compiler-generated Darwin sanitizer
# metadata labels. Undefined entries carry no address and do not match.
function(defined_symbols file out)
  execute_process(COMMAND "${NM}" "${file}"
    RESULT_VARIABLE status OUTPUT_VARIABLE listing ERROR_VARIABLE problem)
  if(NOT status EQUAL 0)
    message(FATAL_ERROR "nm failed on ${file}: ${problem}")
  endif()
  string(REGEX MATCHALL "(^|\n)[0-9a-fA-F]+ [A-Za-z] [^\n]+" lines "${listing}")
  set(names "")
  foreach(line IN LISTS lines)
    if(CMAKE_HOST_APPLE AND line MATCHES " [a-z] l___unnamed_[0-9]+$")
      continue()
    endif()
    string(REGEX REPLACE "^\n?[0-9a-fA-F]+ [A-Za-z] " "" name "${line}")
    list(APPEND names "${name}")
  endforeach()
  list(REMOVE_DUPLICATES names)
  list(SORT names)
  if(NOT names)
    message(FATAL_ERROR "nm listed no defined symbols in ${file}")
  endif()
  set(${out} "${names}" PARENT_SCOPE)
endfunction()

defined_symbols("${SHIPPED}" shipped)
defined_symbols("${DEBUG}" debug)

# The accessor name may carry a platform underscore prefix.
function(accessor_in names out)
  set(found "")
  foreach(name IN LISTS names)
    if(name MATCHES "^_?${ACCESSOR}$")
      list(APPEND found "${name}")
    endif()
  endforeach()
  set(${out} "${found}" PARENT_SCOPE)
endfunction()

accessor_in("${shipped}" shipped_accessor)
if(shipped_accessor)
  message(FATAL_ERROR "The shipped machine library defines ${ACCESSOR}")
endif()

accessor_in("${debug}" debug_accessor)
if(NOT debug_accessor)
  message(FATAL_ERROR "The debug machine library does not define ${ACCESSOR}")
endif()

# The define adds the accessor and nothing else.
set(added "${debug}")
list(REMOVE_ITEM added ${shipped})
set(removed "${shipped}")
list(REMOVE_ITEM removed ${debug})
if(NOT "${added}" STREQUAL "${debug_accessor}" OR NOT "${removed}" STREQUAL "")
  message(FATAL_ERROR
    "BALLERCADE_MACHINE_DEBUG must add only ${ACCESSOR}; added: [${added}] removed: [${removed}]")
endif()

if(MODULE)
  defined_symbols("${MODULE}" module)
  accessor_in("${module}" module_accessor)
  if(module_accessor)
    message(FATAL_ERROR "The libretro module defines ${ACCESSOR}")
  endif()
endif()

message(STATUS "debug accessor is confined to the debug machine library")
