cmake_minimum_required(VERSION 3.16)
project(cnet VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)

option(CNET_OFFLINE_TEST_ONLY "Build only the offline analogy test harness" OFF)
option(CNET_ENABLE_REMOTE "Enable https://conceptnet.io remote API fallback (requires libcurl)" ON)
option(CNET_STATIC_DEPS "Prefer static linking for zlib/simdjson and C++ runtime" OFF)

set(CNET_WARNING_FLAGS "")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  list(APPEND CNET_WARNING_FLAGS -Wall -Wextra)
endif()

add_library(cnet_core STATIC
  src/analogy_cmd.cpp
  src/structure.cpp
  src/db.cpp
  src/common.cpp
  src/rules.cpp
)
target_include_directories(cnet_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(cnet_core PRIVATE ${CNET_WARNING_FLAGS})

if(BUILD_TESTING OR CNET_OFFLINE_TEST_ONLY)
  add_executable(cnet-local-test tests/local_analogy.cpp)
  target_link_libraries(cnet-local-test PRIVATE cnet_core)
  target_compile_options(cnet-local-test PRIVATE ${CNET_WARNING_FLAGS})
  if(CNET_STATIC_DEPS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_link_options(cnet-local-test PRIVATE -static-libgcc -static-libstdc++)
  endif()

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
  if(CNET_STATIC_DEPS)
    set(ZLIB_USE_STATIC_LIBS ON)
  endif()

  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SIMDJSON REQUIRED IMPORTED_TARGET simdjson)
  if(CNET_ENABLE_REMOTE)
    pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
  endif()
  find_package(ZLIB REQUIRED)
  find_package(Threads REQUIRED)

  add_executable(cnet
    src/main.cpp
    src/graph_cmd.cpp
    src/indexer.cpp
    src/rel_cmd.cpp
    src/remote.cpp
  )
  target_compile_options(cnet PRIVATE ${CNET_WARNING_FLAGS})
  target_link_libraries(cnet PRIVATE
    cnet_core
    ZLIB::ZLIB
    Threads::Threads
  )

  if(CNET_STATIC_DEPS)
    find_library(SIMDJSON_STATIC_LIB NAMES libsimdjson.a)
    if(SIMDJSON_STATIC_LIB)
      target_include_directories(cnet PRIVATE ${SIMDJSON_INCLUDE_DIRS})
      target_link_libraries(cnet PRIVATE ${SIMDJSON_STATIC_LIB})
    else()
      target_link_libraries(cnet PRIVATE PkgConfig::SIMDJSON)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
      target_link_options(cnet PRIVATE -static-libgcc -static-libstdc++)
    endif()
  else()
    target_link_libraries(cnet PRIVATE PkgConfig::SIMDJSON)
  endif()

  if(CNET_ENABLE_REMOTE)
    target_link_libraries(cnet PRIVATE PkgConfig::CURL)
  else()
    target_compile_definitions(cnet PRIVATE CNET_NO_REMOTE=1)
  endif()

  install(TARGETS cnet RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
