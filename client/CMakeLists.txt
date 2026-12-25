cmake_minimum_required(VERSION 3.21)
project(LedBridgeClient VERSION 2.0.0 LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)
endif()

include(CTest)
add_subdirectory(LedBridgeClient)
