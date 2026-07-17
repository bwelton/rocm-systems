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
#include <string_view>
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

    /// Register a trigger and seed its initial vote into the trigger's scope.
    /// Subscribers are NOT notified on initial registration.
    void register_trigger(const trigger& trig);

    /// Remove a trigger's vote so it no longer contributes to resolution.
    void unregister_trigger(const trigger& trig);

    /// Called by triggers when their vote changes. Recomputes the resolved
    /// state for the trigger's scope (any-paused-wins) and fires pause/resume
    /// on subscribers whose `scopes` contains that scope, only on transitions.
    /// A subscriber listening to multiple scopes is only resumed once every
    /// scope it listens to is active — one scope clearing must not resume a
    /// subscriber that another of its scopes is still pausing.
    void publish_vote(const trigger& trig, vote new_vote);

    /// If any scope is currently paused, fire pause once on each subscriber
    /// whose `scopes` overlaps a paused scope. Subscribers default to running,
    /// so only the paused-initial case needs broadcasting. Each subscriber
    /// is fired at most once even if multiple of its scopes are paused.
    void force_initial_pause();

    [[nodiscard]] bool is_active(scope event_scope = scope::global) const noexcept
    {
        assert(static_cast<std::size_t>(event_scope) < scope_count);
        return m_active[static_cast<std::size_t>(event_scope)].load(
            std::memory_order_relaxed);
    }

    /// True iff every trigger of @p event_scope except @p name has voted
    /// active or abstain. Used where a trigger's own write decision must
    /// also respect other triggers' votes without double-counting its own.
    [[nodiscard]] bool is_active_excluding_trigger(
        std::string_view name, scope event_scope = scope::global) const noexcept;

private:
    static constexpr std::size_t scope_count = static_cast<std::size_t>(scope::count_);

    std::vector<vote_entry>                    m_votes;
    std::vector<subscriber>                    m_subscribers;
    std::array<std::atomic<bool>, scope_count> m_active{};

    mutable std::mutex m_votes_mutex;
    std::mutex         m_subscribers_mutex;
    std::mutex         m_notify_mutex;

    [[nodiscard]] bool resolve_locked(scope event_scope) const noexcept;
    vote_entry&        find_or_insert_locked(std::string_view name, scope event_scope,
                                             vote v);
    void               update_active_locked(scope event_scope);
    void               notify_pause(scope event_scope);
    void               notify_resume(scope event_scope);
};
}  // namespace rocprofsys::control
