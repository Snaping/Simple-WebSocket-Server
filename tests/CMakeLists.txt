cmake_minimum_required(VERSION 3.5)

# Frame codec test
add_executable(frame_codec_test frame_codec_test.cpp)
target_link_libraries(frame_codec_test PRIVATE simple_websocket)
add_test(NAME frame_codec_test COMMAND frame_codec_test)

# Handshake test
add_executable(handshake_test handshake_test.cpp)
target_link_libraries(handshake_test PRIVATE simple_websocket)
add_test(NAME handshake_test COMMAND handshake_test)

# Crypto test (migrated from original)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/crypto_test.cpp")
  add_executable(crypto_test crypto_test.cpp)
  target_link_libraries(crypto_test PRIVATE simple_websocket)
  add_test(NAME crypto_test COMMAND crypto_test)
endif()

# Parse test (migrated from original)
if(NOT MSVC)
  add_compile_options(-fno-access-control)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/parse_test.cpp")
  add_executable(parse_test parse_test.cpp)
  target_link_libraries(parse_test PRIVATE simple_websocket)
  add_test(NAME parse_test COMMAND parse_test)
endif()

# IO integration test
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/io_test.cpp")
  add_executable(io_test io_test.cpp)
  target_link_libraries(io_test PRIVATE simple_websocket)
  add_test(NAME io_test COMMAND io_test)
endif()
