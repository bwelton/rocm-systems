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

// Owning translation unit for the dispatch-log UAPI ABI. It includes ONLY
// kfd_dlog_uapi.h (never details/kfd_ioctl.h, which is TU-exclusive with it), so
// the request layout the kernel reads and the firmware record stride are pinned
// here at compile time. Adding a field to kfd_ioctl_dlog_args, growing the union
// past its reserved 32 bytes, or reordering op/pad silently changes the _IOWR
// size baked into AMDKFD_IOC_PROFILER and breaks the handshake; these asserts
// turn that into a build failure instead. This is also the only place the drain's
// kFwRecBytes and the UAPI's KFD_DISPATCH_LOG_FW_RECORD_BYTES are simultaneously
// visible, so their agreement is checked here.

#include "lib/rocprofiler-sdk/kfd/dlog_drain.hpp"  // kFwRecBytes
#include "lib/rocprofiler-sdk/kfd/kfd_dlog_uapi.h"

#include <cstddef>

namespace rocprofiler
{
namespace kfd
{
// op (offset 0) and pad (offset 4) precede the union the kernel reads before
// dispatching; the union is 32 bytes (reserved[8]) and 8-aligned (_align), so the
// whole request is 8 + 32 = 40 bytes. 40 is the _IOWR size in AMDKFD_IOC_PROFILER.
static_assert(sizeof(kfd_ioctl_profiler_args) == 40, "profiler request ABI size changed");
static_assert(alignof(kfd_ioctl_profiler_args) == 8, "profiler request alignment changed");
static_assert(offsetof(kfd_ioctl_profiler_args, op) == 0, "profiler request op moved");
static_assert(offsetof(kfd_ioctl_profiler_args, pad) == 4, "profiler request pad moved");
static_assert(offsetof(kfd_ioctl_profiler_args, version) == 8, "profiler request union moved");

// gpu_id at offset 4 and dlog_op at offset 0 are read before the op dispatches;
// the whole dlog args must fit the union's reserved 32 bytes.
static_assert(sizeof(kfd_ioctl_dlog_args) == 24, "dlog request ABI size changed");
static_assert(sizeof(kfd_ioctl_dlog_args) <= 32, "dlog request no longer fits the union");
static_assert(offsetof(kfd_ioctl_dlog_args, dlog_op) == 0, "dlog request dlog_op moved");
static_assert(offsetof(kfd_ioctl_dlog_args, gpu_id) == 4, "dlog request gpu_id moved");

// The firmware record stride the drain assumes must equal the UAPI constant.
static_assert(kFwRecBytes == KFD_DISPATCH_LOG_FW_RECORD_BYTES,
              "firmware record stride disagrees with the UAPI");
}  // namespace kfd
}  // namespace rocprofiler
