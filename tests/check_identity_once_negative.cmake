# Negative control: a string literal containing "//" or "/*" must not hide a
# second ballercade_identity_compute( call from the structural guard.
if(NOT DEFINED GUARD OR NOT DEFINED FIXTURE)
  message(FATAL_ERROR "GUARD and FIXTURE were not configured")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${FIXTURE}" -P "${GUARD}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE error)

if(result EQUAL 0)
  message(FATAL_ERROR "the identity guard accepted a file with two real calls")
endif()
if(NOT error MATCHES "expected exactly one ballercade_identity_compute\\( call")
  message(FATAL_ERROR "the guard failed for an unexpected reason: ${error}${output}")
endif()
