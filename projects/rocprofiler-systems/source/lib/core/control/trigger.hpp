// Copyright (c) Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace rocprofsys::control
{
enum class vote
{
    abstain,
    active,
    paused
};

enum class scope : std::size_t
{
    global = 0,
    sampling_only,
    count_,  // sentinel: number of scopes
};

struct vote_entry
{
    std::string name{};
    scope       event_scope{ scope::global };
    vote        current_vote{ vote::active };
};

class trigger
{
public:
    virtual ~trigger() = default;

    trigger(const trigger&)            = delete;
    trigger& operator=(const trigger&) = delete;
    trigger(trigger&&)                 = delete;
    trigger& operator=(trigger&&)      = delete;

    [[nodiscard]] virtual std::string_view name() const noexcept         = 0;
    [[nodiscard]] virtual vote             initial_vote() const noexcept = 0;

    /// Trigger's blast radius. Default is global (affects all subscribers).
    /// Override to narrow the effect to a specific subscriber set.
    [[nodiscard]] virtual scope event_scope() const noexcept { return scope::global; }

protected:
    trigger() = default;
};
}  // namespace rocprofsys::control
