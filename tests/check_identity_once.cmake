# Structural guard: the Libretro adapter's only hashing path is the single
# load-time identity call. String and character literals, block comments and
# line comments are neutralized in one pass so header prose cannot satisfy or
# break a count, and a "//" or "/*" inside a string cannot hide a real call.
# The block-comment alternative ends with \*+/ (not \*/) so a comment terminated
# by extra stars (e.g. "**/") is still stripped; otherwise an apostrophe inside
# such a comment pairs with a later apostrophe and the character-literal
# alternative swallows a real call between them.
if(NOT DEFINED SOURCE)
  message(FATAL_ERROR "SOURCE was not configured")
endif()

file(READ "${SOURCE}" text)
string(REGEX REPLACE
  "\"([^\"\\\\]|\\\\.)*\"|'([^'\\\\]|\\\\.)*'|/\\*([^*]|\\*+[^*/])*\\*+/|//[^\n]*"
  "" text "${text}")

string(REGEX MATCHALL "ballercade_identity_compute\\(" identity_calls "${text}")
list(LENGTH identity_calls identity_count)
if(NOT identity_count EQUAL 1)
  message(FATAL_ERROR
    "expected exactly one ballercade_identity_compute( call in the adapter, found ${identity_count}")
endif()

string(REGEX MATCHALL "ballercade_sha1\\(" sha1_calls "${text}")
list(LENGTH sha1_calls sha1_count)
if(NOT sha1_count EQUAL 0)
  message(FATAL_ERROR
    "expected zero direct ballercade_sha1( calls in the adapter, found ${sha1_count}")
endif()

# Extract each lifecycle function by its RETRO_API signature, ending at the next
# RETRO_API declaration. That is enough to prove where the identity call lives.
function(extract_body signature out_var)
  string(FIND "${text}" "${signature}" start)
  if(start EQUAL -1)
    message(FATAL_ERROR "missing adapter signature: ${signature}")
  endif()
  math(EXPR after "${start} + 1")
  string(SUBSTRING "${text}" ${after} -1 rest)
  string(FIND "${rest}" "RETRO_API" next)
  if(next EQUAL -1)
    set(body "${rest}")
  else()
    string(SUBSTRING "${rest}" 0 ${next} body)
  endif()
  set(${out_var} "${body}" PARENT_SCOPE)
endfunction()

extract_body("RETRO_API bool retro_load_game(" load_body)
string(FIND "${load_body}" "ballercade_identity_compute(" in_load)
if(in_load EQUAL -1)
  message(FATAL_ERROR
    "the single ballercade_identity_compute( call is not inside retro_load_game")
endif()

foreach(signature IN ITEMS
    "RETRO_API void retro_run(void)"
    "RETRO_API void retro_reset(void)"
    "RETRO_API void retro_unload_game(void)"
    "RETRO_API void retro_deinit(void)")
  extract_body("${signature}" body)
  string(FIND "${body}" "ballercade_identity_compute(" found)
  if(NOT found EQUAL -1)
    message(FATAL_ERROR
      "ballercade_identity_compute( appears in ${signature}; identity must be computed only in retro_load_game")
  endif()
endforeach()
