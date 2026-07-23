// Copyright (c) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#ifndef ROCJITSU_ISA_ARCH_AMDGPU_CDNA2_TARGET_PROVIDER_H_
#define ROCJITSU_ISA_ARCH_AMDGPU_CDNA2_TARGET_PROVIDER_H_

#include "rocjitsu/code/amdgpu_elf.h"
#include "rocjitsu/isa/target_registry.h"

#include <array>

namespace rocjitsu::cdna2 {

std::unique_ptr<rocjitsu::Decoder> create_target_decoder();

inline constexpr std::array<std::string_view, 1> target_aliases{"gfx90a"};
inline constexpr std::array<IsaGpuTargetDescription, 1> target_gpu_targets{{
    {ROCJITSU_CODE_TARGET_GFX90A, "gfx90a", EF_AMDGPU_MACH_AMDGCN_GFX90A},
}};
inline constexpr IsaTargetDescriptor target_descriptor{
    .id = "cdna2",
    .aliases = target_aliases,
    .architecture_id = ROCJITSU_CODE_ARCH_CDNA2,
    .gpu_targets = target_gpu_targets,
    .decoder_factory = &create_target_decoder,
    .supports_execution = true,
};

} // namespace rocjitsu::cdna2

#endif // ROCJITSU_ISA_ARCH_AMDGPU_CDNA2_TARGET_PROVIDER_H_

#ifdef ROCJITSU_GET_ISA_TARGET_DESCRIPTOR
ROCJITSU_GET_ISA_TARGET_DESCRIPTOR(rocjitsu::cdna2::target_descriptor)
#endif
