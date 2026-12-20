#include <gtest/gtest.h>

#include <string>

extern "C" {
#include "alarm.h"
#include "skill.h"
#include "fake_alarm.h"
#include "fake_esp_timer.h"
}

namespace {

class TimerSkill : public ::testing::Test {
protected:
    void SetUp() override
    {
        /* timer_skill.c keeps state in statics, so start every test from "idle". */
        invoke("timer__stop", "{}");
        fake_esp_timer_reset();
        fake_alarm_reset();
    }

    bool invoke(const char *tool, const char *args)
    {
        char buf[256];
        bool ok = skill_invoke(tool, args, buf, sizeof(buf));
        out = buf;
        return ok;
    }

    std::string out;
};

constexpr int64_t kSec = 1000000;

}  // namespace

TEST_F(TimerSkill, SetStartsCountdownAndReportsDuration)
{
    EXPECT_TRUE(invoke("timer__set", "{\"duration_sec\":90}"));
    EXPECT_EQ(out, "{\"ok\":true,\"duration_sec\":90}");
    EXPECT_EQ(fake_esp_timer_remaining_us(), 90 * kSec);
    EXPECT_EQ(fake_alarm_start_count(), 0);
}

TEST_F(TimerSkill, AlarmStartsWhenCountdownExpires)
{
    invoke("timer__set", "{\"duration_sec\":90}");
    fake_esp_timer_advance_us(89 * kSec + 900000);
    EXPECT_EQ(fake_alarm_start_count(), 0);
    fake_esp_timer_advance_us(100000);
    EXPECT_EQ(fake_alarm_start_count(), 1);
    EXPECT_EQ(fake_esp_timer_running_count(), 0);
}

TEST_F(TimerSkill, SetReplacesRunningCountdown)
{
    invoke("timer__set", "{\"duration_sec\":10}");
    fake_esp_timer_advance_us(5 * kSec);
    EXPECT_TRUE(invoke("timer__set", "{\"duration_sec\":20}"));
    EXPECT_EQ(fake_esp_timer_running_count(), 1);
    EXPECT_EQ(fake_esp_timer_remaining_us(), 20 * kSec);

    fake_esp_timer_advance_us(10 * kSec);   /* the original 10 s would have expired by now */
    EXPECT_EQ(fake_alarm_start_count(), 0);
    fake_esp_timer_advance_us(10 * kSec);
    EXPECT_EQ(fake_alarm_start_count(), 1);
}

TEST_F(TimerSkill, SetSilencesAlarmThatIsRinging)
{
    fake_alarm_set_ringing(true);
    invoke("timer__set", "{\"duration_sec\":5}");
    EXPECT_FALSE(alarm_is_ringing());
}

TEST_F(TimerSkill, AcceptsBoundaryDurations)
{
    EXPECT_TRUE(invoke("timer__set", "{\"duration_sec\":1}"));
    EXPECT_TRUE(invoke("timer__set", "{\"duration_sec\":86400}"));
}

TEST_F(TimerSkill, RejectsInvalidDurationsWithoutStartingTimer)
{
    for (const char *args : {"{}", "{\"duration_sec\":0}", "{\"duration_sec\":-5}",
                             "{\"duration_sec\":86401}", "{\"duration_sec\":\"90\"}",
                             "{\"duration_sec\":null}"}) {
        EXPECT_FALSE(invoke("timer__set", args)) << args;
        EXPECT_NE(out.find("\"ok\":false"), std::string::npos) << args;
        EXPECT_EQ(fake_esp_timer_running_count(), 0) << args;
    }
}

TEST_F(TimerSkill, StopCancelsRunningCountdown)
{
    invoke("timer__set", "{\"duration_sec\":30}");
    EXPECT_TRUE(invoke("timer__stop", "{}"));
    EXPECT_EQ(out, "{\"ok\":true,\"was_active\":true}");
    fake_esp_timer_advance_us(60 * kSec);
    EXPECT_EQ(fake_alarm_start_count(), 0);
}

TEST_F(TimerSkill, StopSilencesRingingAlarm)
{
    invoke("timer__set", "{\"duration_sec\":1}");
    fake_esp_timer_advance_us(1 * kSec);
    ASSERT_TRUE(alarm_is_ringing());

    EXPECT_TRUE(invoke("timer__stop", "{}"));
    EXPECT_EQ(out, "{\"ok\":true,\"was_active\":true}");
    EXPECT_FALSE(alarm_is_ringing());
}

TEST_F(TimerSkill, StopWhenIdleReportsNothingWasActive)
{
    EXPECT_TRUE(invoke("timer__stop", "{}"));
    EXPECT_EQ(out, "{\"ok\":true,\"was_active\":false}");
}

TEST_F(TimerSkill, ExpiredTimerIsNoLongerActive)
{
    invoke("timer__set", "{\"duration_sec\":1}");
    fake_esp_timer_advance_us(1 * kSec);
    fake_alarm_set_ringing(false);      /* alarm already finished or was stopped elsewhere */
    invoke("timer__stop", "{}");
    EXPECT_EQ(out, "{\"ok\":true,\"was_active\":false}");
}
