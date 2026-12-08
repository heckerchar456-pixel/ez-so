cmake_minimum_required(VERSION 3.22)
project(dse4_android)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# strip unused code, enable LTO, arm64 tuning
add_compile_options(
    -O3
    -fvisibility=default
    -ffunction-sections
    -fdata-sections
    -flto
    -Wno-unused-result
    -Wno-format
)
add_link_options(
    -Wl,--gc-sections
    -Wl,-s
    -flto
)

add_library(dse4 SHARED
    dse4.cpp
    dse4_ddi.cpp
    dse4_ddb.cpp
    dse4_synth.cpp
)

target_link_libraries(dse4
    android
    log
    m
)
