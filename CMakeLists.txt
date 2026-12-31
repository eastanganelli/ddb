cmake_minimum_required(VERSION 3.20)
project(ddb VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
find_package(Threads)

file(GLOB MBEDTLS_SRC CONFIGURE_DEPENDS third_party/mbedtls/library/*.c)
add_library(ddb_common STATIC
  ${MBEDTLS_SRC}
  src/common/util.cpp src/common/net.cpp src/common/channel.cpp
  src/common/trust.cpp src/common/discovery.cpp src/common/relay.cpp)
target_include_directories(ddb_common PUBLIC src/common)
target_include_directories(ddb_common SYSTEM PUBLIC third_party/mbedtls/include third_party/mdns)
target_compile_definitions(ddb_common PUBLIC
  MBEDTLS_USER_CONFIG_FILE="${CMAKE_CURRENT_SOURCE_DIR}/src/common/mbedtls_user_config.h")
target_link_libraries(ddb_common PUBLIC Threads::Threads)
if(WIN32)
  target_compile_definitions(ddb_common PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(ddb_common PUBLIC ws2_32 iphlpapi bcrypt advapi32 shell32)
endif()

# Interfaz de consola del agente.
file(GLOB_RECURSE FTXUI_SRC CONFIGURE_DEPENDS third_party/ftxui/src/*.cpp)
add_library(ftxui STATIC EXCLUDE_FROM_ALL ${FTXUI_SRC})
target_include_directories(ftxui SYSTEM PUBLIC third_party/ftxui/include PRIVATE third_party/ftxui/src)
target_link_libraries(ftxui PUBLIC Threads::Threads)
if(WIN32)
  target_compile_definitions(ftxui PRIVATE UNICODE _UNICODE NOMINMAX)
endif()

add_executable(ddb src/ddb/main.cpp)
add_executable(ddbd src/ddbd/main.cpp src/ddbd/apps.cpp src/ddbd/autostart.cpp src/ddbd/debug_output.cpp
  src/ddbd/process_posix.cpp src/ddbd/process_win.cpp src/ddbd/activity.cpp src/ddbd/pairing.cpp src/ddbd/ui.cpp)
target_link_libraries(ddbd PRIVATE ftxui)
add_executable(ddb-dev src/ddb-dev/main.cpp src/ddb-dev/docker.cpp src/ddb-dev/mcp.cpp
  src/ddb-dev/command_posix.cpp src/ddb-dev/command_win.cpp)
target_include_directories(ddb-dev SYSTEM PRIVATE third_party/nlohmann)
set(DDB_DEV_VERSION "" CACHE STRING "Version que muestra ddb-dev --version; la pone el pipeline de release")
if(DDB_DEV_VERSION)
  target_compile_definitions(ddb-dev PRIVATE DDB_DEV_VERSION="${DDB_DEV_VERSION}")
else()
  target_compile_definitions(ddb-dev PRIVATE DDB_DEV_VERSION="${PROJECT_VERSION}-local")
endif()
foreach(t ddb ddbd ddb-dev)
  target_link_libraries(${t} PRIVATE ddb_common)
  if(NOT MSVC)
    target_compile_options(${t} PRIVATE -Wall -Wextra)
  endif()
endforeach()

option(DDB_TESTS "Compilar las pruebas" OFF)
if(DDB_TESTS)
  add_executable(ddb-hostile tests/hostile.cpp)
  target_link_libraries(ddb-hostile PRIVATE ddb_common)
  add_executable(fake-docker tests/fake_docker.cpp)
  target_link_libraries(fake-docker PRIVATE ddb_common)
endif()
