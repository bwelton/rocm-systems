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
        std::scoped_lock const lk{ m_actions_mutex };
        m_actions.clear();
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

trigger::action_setter
session::register_trigger(const trigger& trig)
{
    const auto  event_scope = trig.event_scope();
    std::string name{ trig.name() };
    {
        std::scoped_lock const lk{ m_actions_mutex };
        m_actions[name] = entry{ trig.initial_action(), event_scope };
        update_active_locked(event_scope);
    }

    return [this, name, event_scope](action new_action) {
        // Serializes compute-then-notify across concurrent setter calls so
        // subscribers observe transitions in the same order they were
        // computed. Deliberately a separate mutex from m_actions_mutex
        // (released below, before notify_pause()/notify_resume() run) so a
        // subscriber callback that re-enters is_active()/
        // is_active_excluding_trigger() cannot deadlock.
        std::scoped_lock const notify_lk{ m_notify_mutex };

        const auto scope_idx  = static_cast<std::size_t>(event_scope);
        bool       was_active = false;
        bool       now_active = false;
        {
            std::scoped_lock const lk{ m_actions_mutex };
            was_active          = m_active[scope_idx].load(std::memory_order_relaxed);
            m_actions[name].act = new_action;
            now_active          = resolve_locked(event_scope);
            m_active[scope_idx].store(now_active, std::memory_order_relaxed);
        }

        if(was_active == now_active) return;
        if(now_active)
            notify_resume(event_scope);
        else
            notify_pause(event_scope);
    };
}

void
session::unregister_trigger(const trigger& trig)
{
    const auto             event_scope = trig.event_scope();
    std::scoped_lock const lk{ m_actions_mutex };
    m_actions.erase(std::string{ trig.name() });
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
session::update_active_locked(scope event_scope)
{
    const auto idx = static_cast<std::size_t>(event_scope);
    assert(idx < scope_count);
    m_active[idx].store(resolve_locked(event_scope), std::memory_order_relaxed);
}

// Any pause action within the given scope pauses that scope. Skip is
// ignored. With no actions for the scope, the scope is active by default.
bool
session::resolve_locked(scope event_scope) const noexcept
{
    return std::none_of(
        m_actions.begin(), m_actions.end(), [event_scope](const auto& kv) {
            return kv.second.event_scope == event_scope && kv.second.act == action::pause;
        });
}

bool
session::is_active_excluding_trigger(std::string_view name,
                                     scope            event_scope) const noexcept
{
    std::scoped_lock const lk{ m_actions_mutex };
    return std::none_of(m_actions.begin(), m_actions.end(),
                        [name, event_scope](const auto& kv) {
                            return kv.second.event_scope == event_scope &&
                                   kv.first != name && kv.second.act == action::pause;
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
        const bool all_active = std::all_of(sub.scopes.begin(), sub.scopes.end(),
                                            [this](scope s) { return is_active(s); });
        if(!all_active) continue;
        LOG_DEBUG("session: resuming subscriber '{}'", sub.name);
        if(sub.on_resume) sub.on_resume();
    }
}
}  // namespace rocprofsys::control
