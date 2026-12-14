cmake_minimum_required(VERSION 3.16)
project(cnet VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)

option(CNET_OFFLINE_TEST_ONLY "Build only the offline analogy test harness" OFF)

add_library(cnet_core STATIC
  src/analogy_cmd.cpp
  src/structure.cpp
  src/db.cpp
  src/common.cpp
  src/rules.cpp
)
target_include_directories(cnet_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(BUILD_TESTING OR CNET_OFFLINE_TEST_ONLY)
  add_executable(cnet-local-test tests/local_analogy.cpp)
  target_link_libraries(cnet-local-test PRIVATE cnet_core)

  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(
      NAME regression
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/regression.py
        $<TARGET_FILE:cnet-local-test>
        --report ${CMAKE_CURRENT_BINARY_DIR}/test-report.json
    )
  endif()
endif()

if(NOT CNET_OFFLINE_TEST_ONLY)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SIMDJSON REQUIRED IMPORTED_TARGET simdjson)
  pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
  find_package(ZLIB REQUIRED)
  find_package(Threads REQUIRED)

  add_executable(cnet
    src/main.cpp
    src/graph_cmd.cpp
    src/indexer.cpp
    src/rel_cmd.cpp
    src/remote.cpp
  )
  target_link_libraries(cnet PRIVATE
    cnet_core
    PkgConfig::SIMDJSON
    PkgConfig::CURL
    ZLIB::ZLIB
    Threads::Threads
  )

  install(TARGETS cnet RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
