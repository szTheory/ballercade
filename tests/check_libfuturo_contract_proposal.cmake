# Proposal guard: the v2 contract proposal is the design of record and must be
# present, placeholder-free and carry the exact ABI tokens the implementation
# and the review checkpoint rely on. A missing token means the proposal no
# longer describes the contract that 19-02 and 19-03 implement.
if(NOT DEFINED SOURCE)
  message(FATAL_ERROR "SOURCE was not configured")
endif()

if(NOT EXISTS "${SOURCE}")
  message(FATAL_ERROR "the v2 contract proposal is missing: ${SOURCE}")
endif()

file(READ "${SOURCE}" text)

foreach(placeholder IN ITEMS TODO TBD)
  string(FIND "${text}" "${placeholder}" placeholder_position)
  if(NOT placeholder_position EQUAL -1)
    message(FATAL_ERROR
      "the v2 contract proposal still contains the ${placeholder} placeholder")
  endif()
endforeach()

set(required_tokens
  LF_TIME_GUEST_TICK
  LF_CAP_DEVICE_INPUT
  LF_CAP_MEDIA_SLOTS
  LF_CAP_GUEST_TICKS
  LF_INPUT_DEVICE_DIGITAL_MASK
  LF_INPUT_DEVICE_ABSOLUTE
  LF_INPUT_DEVICE_BITMAP
  lf_input_device
  lf_input_value
  lf_media_slot
  lf_media_slot_info
  lf_time_info
  lf_get_input_devices
  lf_get_media_slots
  lf_get_time_info
  LF_INPUT_V1_SIZE
  LF_LOAD_REQUEST_V1_SIZE
  ballercade-astrocade-home-v2
  api_revision
  behavior_revision
  LF_BUFFER_TOO_SMALL
  LF_UNSUPPORTED
  LF_INVALID_ARGUMENT
)

foreach(token IN LISTS required_tokens)
  string(FIND "${text}" "${token}" token_position)
  if(token_position EQUAL -1)
    message(FATAL_ERROR
      "the v2 contract proposal is missing the required token: ${token}")
  endif()
endforeach()
