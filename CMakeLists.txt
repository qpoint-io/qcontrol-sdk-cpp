# Builds the C++ SDK examples and tests.
#
# This file is for the examples and the GoogleTest suite in this tree.
# A plugin author does not use it and does not link an SDK library. The
# headers under include/ are compiled into the plugin's own shared library.

cmake_minimum_required(VERSION 3.20)
project(qcontrol_cpp_sdk LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
message(STATUS "C++ standard: ${CMAKE_CXX_STANDARD}")

# One include root. The C headers and the C++ headers live here together.
set(QCONTROL_CPP_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include")

# CTest looks for a test list in this build directory. The GoogleTest
# discovery in tests/ attaches to that list.
enable_testing()

add_subdirectory(examples)
add_subdirectory(tests)
