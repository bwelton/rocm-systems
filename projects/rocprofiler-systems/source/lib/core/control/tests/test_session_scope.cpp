// Copyright (c) Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "core/control/session.hpp"
#include "core/control/subscriber.hpp"
#include "core/control/trigger.hpp"

#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using rocprofsys::control::scope;
using rocprofsys::control::session;
using rocprofsys::control::subscriber;
using rocprofsys::control::trigger;
using rocprofsys::control::vote;

// Minimal trigger stub: name/scope/initial_vote fixed at construction,
// current_vote published on demand via the owning test.
class mock_trigger : public trigger
{
public:
    mock_trigger(std::string name, scope event_scope, vote initial)
    : m_name{ std::move(name) }
    , m_scope{ event_scope }
    , m_initial{ initial }
    {}

    [[nodiscard]] std::string_view name() const noexcept override { return m_name; }
    [[nodiscard]] vote  initial_vote() const noexcept override { return m_initial; }
    [[nodiscard]] scope event_scope() const noexcept override { return m_scope; }

private:
    std::string m_name;
    scope       m_scope;
    vote        m_initial;
};

class session_scope_test : public ::testing::Test
{
protected:
    session s{};
};
}  // namespace

TEST_F(session_scope_test, subscriber_not_resumed_while_a_listened_scope_is_still_paused)
{
    // Reproduces the scenario a scoped subscriber (e.g. "sampling", which
    // listens to both global and sampling_only) must not be resumed just
    // because ONE of its scopes cleared - it must wait for ALL of them.
    mock_trigger global_trigger{ "global_trigger", scope::global, vote::paused };
    mock_trigger sampling_trigger{ "sampling_trigger", scope::sampling_only,
                                   vote::paused };
    s.register_trigger(global_trigger);
    s.register_trigger(sampling_trigger);

    int resume_count = 0;
    int pause_count  = 0;
    s.subscribe({ [&pause_count]() { ++pause_count; },
                  [&resume_count]() { ++resume_count; },
                  "scoped_sub",
                  { scope::global, scope::sampling_only } });

    // Both scopes paused initially - resuming just the global scope must not
    // fire the subscriber's on_resume, since sampling_only is still paused.
    s.publish_vote(global_trigger, vote::active);
    EXPECT_EQ(resume_count, 0);

    // Once the remaining scope (sampling_only) also clears, the subscriber
    // should resume exactly once.
    s.publish_vote(sampling_trigger, vote::active);
    EXPECT_EQ(resume_count, 1);
}

TEST_F(session_scope_test, subscriber_paused_immediately_when_any_listened_scope_pauses)
{
    mock_trigger global_trigger{ "global_trigger", scope::global, vote::active };
    mock_trigger sampling_trigger{ "sampling_trigger", scope::sampling_only,
                                   vote::active };
    s.register_trigger(global_trigger);
    s.register_trigger(sampling_trigger);

    int pause_count = 0;
    s.subscribe({ [&pause_count]() { ++pause_count; },
                  []() {},
                  "scoped_sub",
                  { scope::global, scope::sampling_only } });

    s.publish_vote(sampling_trigger, vote::paused);
    EXPECT_EQ(pause_count, 1) << "any listened scope pausing must pause the subscriber";
}

TEST_F(session_scope_test, single_scope_subscriber_unaffected_by_other_scope)
{
    // A subscriber listening only to scope::global (the default) must be
    // unaffected by a scope::sampling_only trigger's transitions.
    mock_trigger sampling_trigger{ "sampling_trigger", scope::sampling_only,
                                   vote::active };
    s.register_trigger(sampling_trigger);

    int pause_count  = 0;
    int resume_count = 0;
    s.subscribe({ [&pause_count]() { ++pause_count; },
                  [&resume_count]() { ++resume_count; }, "global_only_sub" });

    s.publish_vote(sampling_trigger, vote::paused);
    s.publish_vote(sampling_trigger, vote::active);

    EXPECT_EQ(pause_count, 0);
    EXPECT_EQ(resume_count, 0);
}

TEST_F(session_scope_test, is_active_is_tracked_independently_per_scope)
{
    mock_trigger global_trigger{ "global_trigger", scope::global, vote::active };
    mock_trigger sampling_trigger{ "sampling_trigger", scope::sampling_only,
                                   vote::active };
    s.register_trigger(global_trigger);
    s.register_trigger(sampling_trigger);

    s.publish_vote(sampling_trigger, vote::paused);

    EXPECT_TRUE(s.is_active(scope::global));
    EXPECT_FALSE(s.is_active(scope::sampling_only));
}
