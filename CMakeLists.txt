cmake_minimum_required(VERSION 3.24)

project(OpenPCIDriverTests LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED YES)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
include(CTest)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
