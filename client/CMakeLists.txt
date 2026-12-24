cmake_minimum_required(VERSION 3.21)
# The static runtime, like everything else, so that the exe needs nothing installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(LedBridgeClient VERSION 2.0.0 LANGUAGES C CXX RC)

include(CTest)
add_subdirectory(LedBridgeClient)
