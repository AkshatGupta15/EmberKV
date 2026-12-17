cmake_minimum_required(VERSION 3.16)
project(EmberKV CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra)

find_package(Threads REQUIRED)

# The store, eviction, commands and server, shared by the programs below.
add_library(ember src/eviction.cpp src/store.cpp src/commands.cpp src/server.cpp)
target_include_directories(ember PUBLIC src)
target_link_libraries(ember PUBLIC Threads::Threads)

add_executable(emberkv-server src/main.cpp)
target_link_libraries(emberkv-server ember)

add_executable(emberkv-bench bench/bench.cpp)
target_link_libraries(emberkv-bench ember)

add_executable(ember-tests tests/tests.cpp)
target_link_libraries(ember-tests ember)
