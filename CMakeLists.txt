cmake_minimum_required(VERSION 3.14)
project(mini_kv CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(Threads REQUIRED)

add_library(store src/store.cpp src/command.cpp)
target_link_libraries(store PUBLIC Threads::Threads)

add_executable(kv_cli src/cli.cpp)
target_link_libraries(kv_cli store)

add_executable(kv_bench bench/bench.cpp)
target_link_libraries(kv_bench store)

enable_testing()
add_executable(store_test tests/store_test.cpp)
target_link_libraries(store_test store)
add_test(NAME store_test COMMAND store_test)

# The server uses POSIX sockets, so on Windows build it inside WSL.
if(UNIX)
  add_executable(kv_server src/server.cpp)
  target_link_libraries(kv_server store)
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    add_test(NAME server_test
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/server_test.py $<TARGET_FILE:kv_server>)
  endif()
endif()
