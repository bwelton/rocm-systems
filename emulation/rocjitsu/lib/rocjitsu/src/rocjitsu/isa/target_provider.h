// Copyright (c) 2026 Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

/// @file target_provider.h
/// @brief Helper for target-owned static ISA provider definitions.

#ifndef ROCJITSU_ISA_TARGET_PROVIDER_H_
#define ROCJITSU_ISA_TARGET_PROVIDER_H_

#include "rocjitsu/isa/decoder.h"
#include "rocjitsu/isa/target_registry.h"

#include <memory>

namespace rocjitsu {

/// @brief Construct a decoder for @p Isa from a descriptor function pointer.
template <typename Isa>
std::unique_ptr<Decoder> make_isa_decoder(const IsaExecutionBackend *execution_backend = nullptr) {
  return std::make_unique<IsaDecoder<Isa>>(execution_backend);
}

} // namespace rocjitsu

#endif // ROCJITSU_ISA_TARGET_PROVIDER_H_
