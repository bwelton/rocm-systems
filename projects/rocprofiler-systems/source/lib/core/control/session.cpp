// Copyright (c) Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "session.hpp"

#include "logger/debug.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace rocprofsys::control
{
session::session() noexcept
{
    for(auto& a : m_active)
        a.store(true, std::memory_order_relaxed);
}

void
session::shutdown()
{
    {
        std::scoped_lock const lk{ m_subscribers_mutex };
        m_subscribers.clear();
    }
    {
        std::scoped_lock const lk{ m_votes_mutex };
        m_votes.clear();
        for(auto& a : m_active)
            a.store(true, std::memory_order_relaxed);
    }
}

void
session::subscribe(subscriber sub)
{
    std::scoped_lock const lk{ m_subscribers_mutex };
    m_subscribers.push_back(std::move(sub));
}

void
session::register_trigger(const trigger& trig)
{
    const auto event_scope = trig.event_scope();

    std::scoped_lock const lk{ m_votes_mutex };
    find_or_insert_locked(trig.name(), event_scope, trig.initial_vote());
    update_active_locked(event_scope);
}

void
session::unregister_trigger(const trigger& trig)
{
    const auto             name        = trig.name();
    const auto             event_scope = trig.event_scope();
    std::scoped_lock const lk{ m_votes_mutex };
    m_votes.erase(std::remove_if(m_votes.begin(), m_votes.end(),
                                 [name, event_scope](const vote_entry& e) {
                                     return e.name == name &&
                                            e.event_scope == event_scope;
                                 }),
                  m_votes.end());
    update_active_locked(event_scope);
}

void
session::force_initial_pause()
{
    std::scoped_lock const lk{ m_subscribers_mutex };
    for(const auto& sub : m_subscribers)
    {
        const bool any_paused_for_sub =
            std::any_of(sub.scopes.begin(), sub.scopes.end(),
                        [this](scope s) { return !is_active(s); });

        if(any_paused_for_sub && sub.on_pause) sub.on_pause();
    }
}

void
session::publish_vote(const trigger& trig, vote new_vote)
{
    // Serializes compute-then-notify across concurrent publish_vote() callers
    // so subscribers observe transitions in the same order they were
    // computed. Deliberately a separate mutex from m_votes_mutex (released
    // below, before notify_pause()/notify_resume() run) so a subscriber
    // callback that re-enters is_active()/is_active_excluding_trigger()
    // cannot deadlock.
    std::scoped_lock const notify_lk{ m_notify_mutex };

    const auto event_scope = trig.event_scope();
    const auto scope_idx   = static_cast<std::size_t>(event_scope);
    assert(scope_idx < scope_count);
    bool was_active = false;
    bool now_active = false;
    {
        std::scoped_lock const lk{ m_votes_mutex };
        was_active = m_active[scope_idx].load(std::memory_order_relaxed);
        find_or_insert_locked(trig.name(), event_scope, new_vote);
        now_active = resolve_locked(event_scope);
        m_active[scope_idx].store(now_active, std::memory_order_relaxed);
    }

    if(was_active == now_active) return;
    if(now_active)
        notify_resume(event_scope);
    else
        notify_pause(event_scope);
}

vote_entry&
session::find_or_insert_locked(std::string_view name, scope event_scope, vote v)
{
    auto it = std::find_if(m_votes.begin(), m_votes.end(),
                           [name, event_scope](const vote_entry& e) {
                               return e.name == name && e.event_scope == event_scope;
                           });
    if(it == m_votes.end())
    {
        m_votes.push_back({ std::string{ name }, event_scope, v });
        return m_votes.back();
    }
    it->current_vote = v;
    return *it;
}

void
session::update_active_locked(scope event_scope)
{
    const auto idx = static_cast<std::size_t>(event_scope);
    assert(idx < scope_count);
    m_active[idx].store(resolve_locked(event_scope), std::memory_order_relaxed);
}

// Any paused vote (within the given scope) pauses the scope. Abstain is
// ignored. With no votes for the scope, the scope is active by default.
bool
session::resolve_locked(scope event_scope) const noexcept
{
    return std::none_of(
        m_votes.begin(), m_votes.end(), [event_scope](const vote_entry& e) {
            return e.event_scope == event_scope && e.current_vote == vote::paused;
        });
}

bool
session::is_active_excluding_trigger(std::string_view name,
                                     scope            event_scope) const noexcept
{
    std::scoped_lock const lk{ m_votes_mutex };
    return std::none_of(m_votes.begin(), m_votes.end(),
                        [name, event_scope](const vote_entry& e) {
                            return e.event_scope == event_scope && e.name != name &&
                                   e.current_vote == vote::paused;
                        });
}

namespace
{
bool
listens_to(const subscriber& sub, scope event_scope)
{
    return std::find(sub.scopes.begin(), sub.scopes.end(), event_scope) !=
           sub.scopes.end();
}
}  // namespace

void
session::notify_pause(scope event_scope)
{
    std::scoped_lock const lk{ m_subscribers_mutex };
    for(const auto& sub : m_subscribers)
    {
        if(!listens_to(sub, event_scope)) continue;
        LOG_DEBUG("session: pausing subscriber '{}'", sub.name);
        if(sub.on_pause) sub.on_pause();
    }
}

void
session::notify_resume(scope event_scope)
{
    std::scoped_lock const lk{ m_subscribers_mutex };
    for(const auto& sub : m_subscribers)
    {
        if(!listens_to(sub, event_scope)) continue;
        // One scope clearing must not resume a subscriber that another of
        // its scopes is still pausing - only fire once every scope it
        // listens to is active.
        const bool all_active = std::all_of(sub.scopes.begin(), sub.scopes.end(),
                                            [this](scope s) { return is_active(s); });
        if(!all_active) continue;
        LOG_DEBUG("session: resuming subscriber '{}'", sub.name);
        if(sub.on_resume) sub.on_resume();
    }
}
}  // namespace rocprofsys::control
