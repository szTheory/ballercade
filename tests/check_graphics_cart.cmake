# Checks the generated graphics cart against hex literals written here, not
# against anything taken from tests/graphics_cart.h.
if(NOT DEFINED CART)
  message(FATAL_ERROR "CART was not configured")
endif()

file(SIZE "${CART}" cart_size)
if(NOT cart_size EQUAL 8192)
  message(FATAL_ERROR "graphics cart is ${cart_size} bytes, expected 8192")
endif()
file(READ "${CART}" hex HEX)

# Byte range [first, first+count) as hex digits.
function(cart_bytes out first count)
  math(EXPR digit_first "${first} * 2")
  math(EXPR digit_count "${count} * 2")
  string(SUBSTRING "${hex}" ${digit_first} ${digit_count} part)
  set(${out} "${part}" PARENT_SCOPE)
endfunction()

function(expect_bytes first count expected)
  cart_bytes(actual ${first} ${count})
  if(NOT actual STREQUAL "${expected}")
    message(FATAL_ERROR "graphics cart bytes at ${first}: ${actual}, expected ${expected}")
  endif()
endfunction()

function(expect_zero first count)
  string(REPEAT "00" ${count} zeros)
  expect_bytes(${first} ${count} "${zeros}")
endfunction()

if("${KIND}" STREQUAL "polled")
  expect_bytes(0 1 "f3")                    # DI
  expect_bytes(1 3 "310050")                # LD SP, 0x5000
  expect_bytes(4 4 "3e02d301")
  expect_bytes(8 4 "3e04d302")
  expect_bytes(12 4 "3e07d303")
  expect_bytes(16 4 "3e08d319")
  expect_bytes(20 5 "3ec0320040")
  expect_bytes(25 7 "af320140320240")
  expect_bytes(32 4 "3e69d30c")
  expect_bytes(36 8 "3eb5320000320100")
  expect_bytes(44 4 "af320200")
  expect_bytes(48 5 "db08322840")
  expect_bytes(53 5 "3ea5320440")
  expect_bytes(58 2 "18fe")                 # JR to itself
  expect_zero(60 8132)
  return()
endif()

expect_bytes(0 3 "310050")           # LD SP, 0x5000
expect_bytes(45 4 "fb7618fc")        # EI, HALT, JR back
expect_zero(49 207)                  # 49 to 0xff
expect_bytes(256 2 "8021")           # vector table at 0x100
expect_zero(258 126)                 # 0x102 to 0x17f
expect_bytes(384 4 "21034034")       # handler at 0x180: LD HL,0x4003; INC (HL)
expect_bytes(424 3 "fbed4d")         # handler tail at 0x1a8: EI, RETI
expect_zero(427 7765)                # 0x1ab to the end of the image
