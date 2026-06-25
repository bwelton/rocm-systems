# Copyright (c) Advanced Micro Devices, Inc.
# SPDX-License-Identifier: MIT

add_library(control-posix-clock-tests OBJECT test_posix_clock.cpp)

target_link_libraries(
    control-posix-clock-tests
    PRIVATE rocprofiler-systems-googletest-library rocprofiler-systems-core-library
)

target_include_directories(
    control-posix-clock-tests PRIVATE ${PROJECT_SOURCE_DIR}/source/lib
)
