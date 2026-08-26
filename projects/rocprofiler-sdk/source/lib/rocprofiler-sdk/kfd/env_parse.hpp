// MIT License
//
// Copyright (c) 2026 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#pragma once

#include "lib/common/environment.hpp"
#include "lib/common/logging.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <string>

// D8's shared env-parse contract: reject-and-default, never clamp. First
// consumer is D9's hub cap; D5/D8 reuse it. A value that is unset takes the
// default silently; a value that is SET but negative, zero, has trailing junk,
// exceeds `long`, or falls outside [lo, hi] is rejected with a one-time warning
// and the default used. Nothing is clamped: a typo must not silently become a
// boundary value the caller would then treat as intentional.

namespace rocprofiler
{
namespace kfd
{
inline size_t
parse_env_size_in_range(const char* name, size_t lo, size_t hi, size_t dflt)
{
    auto _raw = common::get_env_optional(name);
    if(!_raw || _raw->empty()) return dflt;

    errno       = 0;
    char* _end  = nullptr;
    long  _val  = std::strtol(_raw->c_str(), &_end, 10);
    // Reject trailing junk, over-long, and any non-positive value in one branch.
    const bool _bad = (errno != 0) || (_end == _raw->c_str()) || (*_end != '\0') || (_val <= 0) ||
                      (static_cast<size_t>(_val) < lo) || (static_cast<size_t>(_val) > hi);
    if(_bad)
    {
        ROCP_WARNING << "KFD dispatch-log: " << name << "='" << *_raw
                     << "' is not an integer in [" << lo << ", " << hi << "]; using default "
                     << dflt;
        return dflt;
    }
    return static_cast<size_t>(_val);
}
}  // namespace kfd
}  // namespace rocprofiler
