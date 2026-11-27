#
# LFMM - Lock-Free Memory Manager
#

cmake_minimum_required(VERSION 3.16)

project(LFMM LANGUAGES CXX)

include(CTest)

#
# Platform
#

if (WIN32)
  option(LFMM_USE_MOCKS "Use mock platform implementation" ON)
else()
  option(LFMM_USE_MOCKS "Use mock platform implementation" OFF)
endif()

if (LFMM_USE_MOCKS)
  set(LFMM_PLATFORM_SOURCE platform/mock/Platform.cpp)
else()
  set(LFMM_PLATFORM_SOURCE platform/linux/Platform.cpp)
endif()

#
# Object Library
#

add_library(
  LFMMObj OBJECT
  source/LFMM.cpp
  ${LFMM_PLATFORM_SOURCE}
)

target_include_directories(
  LFMMObj
  PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/platform
)

target_compile_features(LFMMObj PUBLIC cxx_std_17)

find_package(Threads REQUIRED)
target_link_libraries(LFMMObj PUBLIC Threads::Threads)

#
# Library
#

add_library(
  LFMMLib STATIC
  $<TARGET_OBJECTS:LFMMObj>
)

target_link_libraries(
  LFMMLib
  PUBLIC
  LFMMObj
)

#
# Test
#

if (BUILD_TESTING)

  #
  # LFMMTest
  #

  add_executable(
    LFMMTest
    test/LFMMTest.cpp
  )

  target_link_libraries(
    LFMMTest
    PRIVATE
    LFMMLib
  )

  add_test(
    NAME LFMMTest
    COMMAND LFMMTest
  )

  #
  # LFMMSmokeTest
  #

  add_executable(
    LFMMSmokeTest
     test/LFMMSmokeTest.cpp
  )

  target_link_libraries(
    LFMMSmokeTest
    PRIVATE
    LFMMLib
  )

  add_test(
    NAME LFMMSmokeTest
    COMMAND LFMMSmokeTest
  )

  set_tests_properties(LFMMTest LFMMSmokeTest PROPERTIES TIMEOUT 60)

endif()
