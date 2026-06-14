cmake_minimum_required(VERSION 3.5)

project(Simple-WebSocket-Server LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT MSVC)
  add_compile_options(-Wall -Wextra -Wsign-conversion)
else()
  add_compile_options(/W1)
endif()

# ── Options ──────────────────────────────────────────────────────────────────
option(USE_STANDALONE_ASIO "Use standalone Asio instead of Boost.Asio" OFF)
option(BUILD_SHARED_LIBS "Build shared library instead of static" OFF)
option(ENABLE_COMPRESSION "Enable permessage-deflate compression support" OFF)
option(BUILD_EXAMPLES "Build example programs" ON)
option(BUILD_TESTING "Build tests" ON)

# ── Library sources ──────────────────────────────────────────────────────────
file(GLOB_RECURSE LIB_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

# If no sources yet (initial skeleton), create a placeholder
if(NOT LIB_SOURCES)
  file(WRITE "${CMAKE_CURRENT_SOURCE_DIR}/src/placeholder.cpp" "// placeholder\n")
  set(LIB_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/placeholder.cpp")
endif()

add_library(simple_websocket ${LIB_SOURCES})

target_include_directories(simple_websocket
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# ── Threading ────────────────────────────────────────────────────────────────
find_package(Threads REQUIRED)
target_link_libraries(simple_websocket PUBLIC Threads::Threads)

# ── Asio ─────────────────────────────────────────────────────────────────────
if(USE_STANDALONE_ASIO)
  target_compile_definitions(simple_websocket PUBLIC USE_STANDALONE_ASIO)
  include(CheckIncludeFileCXX)
  check_include_file_cxx(asio.hpp HAVE_ASIO)
  if(NOT HAVE_ASIO)
    message(FATAL_ERROR "Standalone Asio not found")
  endif()
else()
  find_package(Boost 1.54.0 COMPONENTS system thread REQUIRED)
  target_link_libraries(simple_websocket PUBLIC Boost::system Boost::thread)
  if("${CMAKE_CXX_COMPILER_ID}" STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 4.9)
    target_compile_definitions(simple_websocket PUBLIC USE_BOOST_REGEX)
    find_package(Boost 1.54.0 COMPONENTS regex REQUIRED)
    target_link_libraries(simple_websocket PUBLIC Boost::regex)
  endif()
endif()

# ── Windows sockets ──────────────────────────────────────────────────────────
if(WIN32)
  target_link_libraries(simple_websocket PUBLIC ws2_32 wsock32)
endif()

# ── OpenSSL ──────────────────────────────────────────────────────────────────
if(APPLE)
  set(OPENSSL_ROOT_DIR "/usr/local/opt/openssl")
endif()
find_package(OpenSSL REQUIRED)
target_link_libraries(simple_websocket PUBLIC OpenSSL::SSL OpenSSL::Crypto)

# ── Compression (optional) ───────────────────────────────────────────────────
if(ENABLE_COMPRESSION)
  find_package(ZLIB REQUIRED)
  target_compile_definitions(simple_websocket PUBLIC SWPP_ENABLE_COMPRESSION)
  target_link_libraries(simple_websocket PUBLIC ZLIB::ZLIB)
endif()

# ── Examples ─────────────────────────────────────────────────────────────────
if(BUILD_EXAMPLES AND "${CMAKE_SOURCE_DIR}" STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}")
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/ws_examples.cpp")
    add_executable(ws_examples examples/ws_examples.cpp)
    target_link_libraries(ws_examples PRIVATE simple_websocket)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/wss_examples.cpp" AND OPENSSL_FOUND)
    add_executable(wss_examples examples/wss_examples.cpp)
    target_link_libraries(wss_examples PRIVATE simple_websocket)
  endif()
endif()

# ── Tests ────────────────────────────────────────────────────────────────────
if(BUILD_TESTING)
  enable_testing()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    add_subdirectory(tests)
  endif()
endif()

# ── Install ──────────────────────────────────────────────────────────────────
install(TARGETS simple_websocket
  EXPORT simple_websocket-targets
  LIBRARY DESTINATION lib
  ARCHIVE DESTINATION lib
  RUNTIME DESTINATION bin
)
install(DIRECTORY include/simple_websocket DESTINATION include)
