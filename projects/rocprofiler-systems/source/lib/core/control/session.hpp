// Copyright (c) Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "subscriber.hpp"
#include "trigger.hpp"

#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rocprofsys::control
{
class session
{
public:
    session() noexcept;
    ~session() = default;

    session(const session&)            = delete;
    session& operator=(const session&) = delete;
    session(session&&)                 = delete;
    session& operator=(session&&)      = delete;

    void shutdown();

    void subscribe(subscriber sub);

    /// Register a trigger and seed its initial action. The returned setter
    /// is the only way to update this trigger's action afterward.
    [[nodiscard]] trigger::action_setter register_trigger(const trigger& trig);

    /// Remove a trigger's action so it no longer contributes to resolution.
    void unregister_trigger(const trigger& trig);

    /// If the session is currently paused, fire pause on all subscribers
    /// to reflect the initial state. Subscribers default to "running", so
    /// only the paused-initial case needs to be broadcast.
    void force_initial_pause();

    [[nodiscard]] bool is_active(scope event_scope = scope::global) const noexcept
    {
        assert(static_cast<std::size_t>(event_scope) < scope_count);
        return m_active[static_cast<std::size_t>(event_scope)].load(
            std::memory_order_relaxed);
    }

    /// True iff every trigger of @p event_scope except @p name currently has
    /// a trace/skip action. Used where a trigger's own write decision must
    /// also respect other triggers' actions without double-counting its own.
    [[nodiscard]] bool is_active_excluding_trigger(
        std::string_view name, scope event_scope = scope::global) const noexcept;

private:
    static constexpr std::size_t scope_count = static_cast<std::size_t>(scope::count_);

    struct entry
    {
        action act{ action::trace };
        scope  event_scope{ scope::global };
    };

    std::unordered_map<std::string, entry>     m_actions;
    std::vector<subscriber>                    m_subscribers;
    std::array<std::atomic<bool>, scope_count> m_active{};

    mutable std::mutex m_actions_mutex;
    std::mutex         m_subscribers_mutex;
    std::mutex         m_notify_mutex;

    [[nodiscard]] bool resolve_locked(scope event_scope) const noexcept;
    void               update_active_locked(scope event_scope);
    void               notify_pause(scope event_scope);
    void               notify_resume(scope event_scope);
};
}  // namespace rocprofsys::control
