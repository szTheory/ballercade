if(NOT DEFINED RUNNER OR NOT DEFINED BOOT OR NOT DEFINED CART)
  message(FATAL_ERROR "runner paths were not configured")
endif()

execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${CART}" --ticks 29803 --trace
  RESULT_VARIABLE frame_exit OUTPUT_VARIABLE frame_out ERROR_VARIABLE frame_err TIMEOUT 5)
if(NOT frame_exit EQUAL 0 OR NOT frame_out MATCHES "stop=frame actual_tstates=29803 cumulative_tstates=29803 complete_frames=1")
  message(FATAL_ERROR "expected a completed 29803-T-state frame, exit=${frame_exit}, stdout=${frame_out}, stderr=${frame_err}")
endif()
if(NOT frame_out MATCHES "device=magic kind=magic-write.*address=0x0001.*cpu_pc=0x")
  message(FATAL_ERROR "trace omitted the selected Magic witness or CPU PC: ${frame_out}")
endif()
if(NOT frame_out MATCHES "device=video kind=frame")
  message(FATAL_ERROR "trace omitted the completed frame event: ${frame_out}")
endif()

execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${CART}" --ticks 29802 --trace
  RESULT_VARIABLE budget_exit OUTPUT_VARIABLE budget_out ERROR_VARIABLE budget_err TIMEOUT 5)
if(NOT budget_exit EQUAL 2 OR NOT budget_out MATCHES "stop=budget actual_tstates=29802 cumulative_tstates=29802 complete_frames=0")
  message(FATAL_ERROR "expected the 29802-T-state budget stop, exit=${budget_exit}, stdout=${budget_out}, stderr=${budget_err}")
endif()
if(NOT budget_out MATCHES "event t=[0-9]+ device=magic kind=magic-write.*cpu_pc=0x")
  message(FATAL_ERROR "budget trace omitted bounded guest time, selected device/event or CPU PC")
endif()

execute_process(COMMAND "${RUNNER}" --help RESULT_VARIABLE help_exit OUTPUT_VARIABLE help_out TIMEOUT 5)
if(NOT help_exit EQUAL 0 OR NOT help_out MATCHES "exits 0" OR NOT help_out MATCHES "exits 2")
  message(FATAL_ERROR "runner help did not document exit codes")
endif()

execute_process(COMMAND "${RUNNER}" --firmware "${BOOT}.missing" --cart "${CART}" --ticks 29803
  RESULT_VARIABLE missing_exit OUTPUT_VARIABLE missing_out ERROR_VARIABLE missing_err TIMEOUT 5)
if(NOT missing_exit EQUAL 1 OR NOT missing_err MATCHES "unavailable")
  message(FATAL_ERROR "missing input did not produce an actionable refusal, exit=${missing_exit}, stderr=${missing_err}")
endif()

# The generated boot jumps to 0x2000. A cartridge of Z80 HALT bytes provides
# a small raw image with a fetch witness and no dependency on retail content.
set(short_cart "${CART}.runner-4k")
string(REPEAT "v" 4096 halt_bytes)
file(WRITE "${short_cart}" "${halt_bytes}")
execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${short_cart}" --ticks 32 --trace
  RESULT_VARIABLE short_exit OUTPUT_VARIABLE short_out ERROR_VARIABLE short_err TIMEOUT 5)
file(APPEND "${short_cart}" "v")
execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${short_cart}" --ticks 32
  RESULT_VARIABLE invalid_exit ERROR_VARIABLE invalid_err TIMEOUT 5)
file(REMOVE "${short_cart}")
if(NOT short_exit EQUAL 2 OR NOT short_out MATCHES "kind=fetch address=0x2000.*value=0x76")
  message(FATAL_ERROR "expected a fetch from a 4 KiB cart, exit=${short_exit}, stdout=${short_out}, stderr=${short_err}")
endif()
if(NOT invalid_exit EQUAL 1 OR NOT invalid_err MATCHES "unsupported image extent")
  message(FATAL_ERROR "4 KiB plus one byte must be refused, exit=${invalid_exit}, stderr=${invalid_err}")
endif()
