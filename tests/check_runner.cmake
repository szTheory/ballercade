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

# A 2 KiB image maps at 0x2000..0x27ff and reads 0xff above it, so the same
# HALT bytes still fetch at 0x2000 and one extra byte is refused.
set(short_2k_cart "${CART}.runner-2k")
string(REPEAT "v" 2048 halt_2k_bytes)
file(WRITE "${short_2k_cart}" "${halt_2k_bytes}")
execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${short_2k_cart}" --ticks 32 --trace
  RESULT_VARIABLE short_2k_exit OUTPUT_VARIABLE short_2k_out ERROR_VARIABLE short_2k_err TIMEOUT 5)
file(APPEND "${short_2k_cart}" "v")
execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${short_2k_cart}" --ticks 32
  RESULT_VARIABLE invalid_2k_exit ERROR_VARIABLE invalid_2k_err TIMEOUT 5)
file(REMOVE "${short_2k_cart}")
if(NOT short_2k_exit EQUAL 2 OR NOT short_2k_out MATCHES "kind=fetch address=0x2000.*value=0x76")
  message(FATAL_ERROR "expected a fetch from a 2 KiB cart, exit=${short_2k_exit}, stdout=${short_2k_out}, stderr=${short_2k_err}")
endif()
if(NOT invalid_2k_exit EQUAL 1 OR NOT invalid_2k_err MATCHES "unsupported image extent")
  message(FATAL_ERROR "2 KiB plus one byte must be refused, exit=${invalid_2k_exit}, stderr=${invalid_2k_err}")
endif()

# A cartridge that writes the Magic window in a loop fills the runner's trace
# long before the line-40 interrupt. CMake cannot write a NUL byte, so the
# program and its tables have none:
#   0x000 LD SP,0x4ff0; I=0x22; IM 2; vector 0x02; line 40; enable IRQ
#         LD HL,0x0101; EI; store to (HL) and loop
#   0x121 EI; RETI
#   0x202 vector table entry, read from the 0x21 padding as 0x2121
set(irq_cart "${CART}.runner-irq")
string(ASCII 49 240 79 62 34 237 71 237 94 62 2 211 13 62 40 211 15
  62 8 211 14 33 1 1 251 119 24 253 irq_program)
string(ASCII 251 237 77 irq_handler)
string(LENGTH "${irq_program}" irq_program_bytes)
math(EXPR gap_bytes "289 - ${irq_program_bytes}")
math(EXPR tail_bytes "4096 - 289 - 3")
string(REPEAT "!" ${gap_bytes} irq_gap)
string(REPEAT "!" ${tail_bytes} irq_tail)
file(WRITE "${irq_cart}" "${irq_program}${irq_gap}${irq_handler}${irq_tail}")
execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${irq_cart}" --ticks 29803 --trace
  RESULT_VARIABLE irq_exit OUTPUT_VARIABLE irq_out ERROR_VARIABLE irq_err TIMEOUT 5)
file(REMOVE "${irq_cart}")
if(NOT irq_exit EQUAL 0 OR NOT irq_out MATCHES "stop=frame")
  message(FATAL_ERROR "expected a completed interrupt frame, exit=${irq_exit}, stdout=${irq_out}, stderr=${irq_err}")
endif()
if(NOT irq_out MATCHES "kind=magic-write.*device=cpu kind=interrupt-ack address=0x0000 destination=0x0000 value=0x02")
  message(FATAL_ERROR "a trace full of Magic writes omitted the interrupt-ack: ${irq_out}")
endif()
string(REGEX MATCHALL "kind=magic-write" irq_magic_lines "${irq_out}")
list(LENGTH irq_magic_lines irq_magic_count)
if(NOT irq_out MATCHES "trace_written=64 trace_truncated=yes" OR NOT irq_magic_count EQUAL 63)
  message(FATAL_ERROR "expected 63 Magic writes and one acknowledge: ${irq_out}")
endif()

# The runner makes one bounded advance, so an acknowledge first taken after
# frame 1 is not shown.
execute_process(
  COMMAND "${RUNNER}" --firmware "${BOOT}" --cart "${CART}" --ticks 29804 --trace
  RESULT_VARIABLE limit_exit ERROR_VARIABLE limit_err TIMEOUT 5)
if(NOT limit_exit EQUAL 1 OR NOT limit_err MATCHES "exceeds the per-call limit")
  message(FATAL_ERROR "expected the per-call limit refusal, exit=${limit_exit}, stderr=${limit_err}")
endif()
