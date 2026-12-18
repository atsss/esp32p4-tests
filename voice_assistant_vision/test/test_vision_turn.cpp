#include <gtest/gtest.h>

extern "C" {
#include "vision_turn.h"
}

namespace {

constexpr int64_t kBeep = 300;
constexpr int64_t kWarmup = 1000;

class VisionTurn : public ::testing::Test {
protected:
    void SetUp() override
    {
        vt_config_t cfg = {};
        cfg.idle_timeout_ms = 8000;
        cfg.conversation_limit_ms = 180000;
        cfg.beep_ms = kBeep;
        cfg.warmup_ms = kWarmup;
        vt_init(&vt, &cfg);
        vt_set_session_ready(&vt, true);
    }

    // One question: the server reports the end of the speech at t, the picture is in at t + capture_ms.
    vt_action_t ask(int64_t t, bool picture_ok = true, int64_t capture_ms = 150)
    {
        EXPECT_EQ(vt_on_speech_stopped(&vt, t), VT_ACT_TAKE_PICTURE);
        return vt_on_picture(&vt, t + capture_ms, picture_ok);
    }

    vt_t vt;
};

}  // namespace

// ---- wake word

TEST_F(VisionTurn, StartsIdle)
{
    EXPECT_EQ(vt.state, VT_IDLE);
    EXPECT_FALSE(vt_should_buffer_audio(&vt, 1000));
    EXPECT_FALSE(vt_may_send_audio(&vt));
}

TEST_F(VisionTurn, WakeWordStartsListening)
{
    EXPECT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt.state, VT_LISTENING);
}

TEST_F(VisionTurn, WakeWordBeforeTheSessionIsReadyIsRefused)
{
    vt_set_session_ready(&vt, false);
    EXPECT_EQ(vt_on_wake(&vt, 1000), VT_ACT_NOT_READY);
    EXPECT_EQ(vt.state, VT_IDLE);
}

TEST_F(VisionTurn, WakeWordWhileListeningIsIgnored)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt_on_wake(&vt, 2000), VT_ACT_NONE);
    EXPECT_EQ(vt.state, VT_LISTENING);
}

// ---- audio is not held back by the picture

TEST_F(VisionTurn, AudioIsCollectedFromTheEndOfTheBeep)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_FALSE(vt_should_buffer_audio(&vt, 1000));
    EXPECT_FALSE(vt_should_buffer_audio(&vt, 1000 + kBeep - 1));
    EXPECT_TRUE(vt_should_buffer_audio(&vt, 1000 + kBeep));
}

TEST_F(VisionTurn, AudioMaybeSentRightAfterTheWakeWord)
{
    EXPECT_FALSE(vt_may_send_audio(&vt));
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_TRUE(vt_may_send_audio(&vt));   // no waiting for a picture
}

TEST_F(VisionTurn, NothingIsCollectedWithoutASession)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    vt_set_session_ready(&vt, false);
    EXPECT_FALSE(vt_should_buffer_audio(&vt, 5000));
    EXPECT_FALSE(vt_may_send_audio(&vt));
}

// ---- a picture for every question

TEST_F(VisionTurn, TheEndOfAQuestionTakesAPicture)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt_on_speech_stopped(&vt, 4000), VT_ACT_TAKE_PICTURE);
    EXPECT_TRUE(vt.picture_pending);
}

TEST_F(VisionTurn, TheAnswerIsRequestedOnlyAfterThePicture)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(vt_on_speech_stopped(&vt, 4000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_on_picture(&vt, 4150, true), VT_ACT_RESPOND);
    EXPECT_FALSE(vt.picture_pending);
}

TEST_F(VisionTurn, EveryQuestionGetsItsOwnPicture)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);

    ASSERT_EQ(vt_on_speech_stopped(&vt, 4000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_next_picture(&vt), 1u);
    EXPECT_EQ(vt_picture_to_delete(&vt), 0u);
    ASSERT_EQ(vt_on_picture(&vt, 4150, true), VT_ACT_RESPOND);

    // A follow-up question, no wake word.
    ASSERT_EQ(vt_on_speech_stopped(&vt, 12000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_next_picture(&vt), 2u);
    EXPECT_EQ(vt_picture_to_delete(&vt), 1u);   // the previous picture is replaced
    ASSERT_EQ(vt_on_picture(&vt, 12150, true), VT_ACT_RESPOND);

    ASSERT_EQ(vt_on_speech_stopped(&vt, 20000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_next_picture(&vt), 3u);
    EXPECT_EQ(vt_picture_to_delete(&vt), 2u);
}

TEST_F(VisionTurn, ASecondStopWhileThePictureIsBeingTakenIsIgnored)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(vt_on_speech_stopped(&vt, 4000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_on_speech_stopped(&vt, 4050), VT_ACT_NONE);
    EXPECT_EQ(vt_on_picture(&vt, 4150, true), VT_ACT_RESPOND);
    EXPECT_EQ(vt_on_picture(&vt, 4160, true), VT_ACT_NONE);   // not answered twice
}

TEST_F(VisionTurn, NoPictureIsTakenOutsideAConversation)
{
    EXPECT_EQ(vt_on_speech_stopped(&vt, 1000), VT_ACT_NONE);   // idle
    EXPECT_FALSE(vt.picture_pending);
}

TEST_F(VisionTurn, AFailedPictureStillGetsAnAnswerButNotAStaleOne)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(ask(4000), VT_ACT_RESPOND);

    ASSERT_EQ(vt_on_speech_stopped(&vt, 12000), VT_ACT_TAKE_PICTURE);
    ASSERT_EQ(vt_picture_to_delete(&vt), 1u);   // the firmware deletes it before the new upload
    EXPECT_EQ(vt_on_picture(&vt, 12100, false), VT_ACT_RESPOND_NO_PICTURE);
    EXPECT_EQ(vt.picture_in_session, 0u);       // so no picture is left to delete

    ASSERT_EQ(vt_on_speech_stopped(&vt, 20000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_picture_to_delete(&vt), 0u);   // not deleted twice
    EXPECT_EQ(vt_next_picture(&vt), 3u);        // numbers are never reused
}

TEST_F(VisionTurn, APictureWithoutARequestIsIgnored)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt_on_picture(&vt, 2000, true), VT_ACT_NONE);
    EXPECT_EQ(vt_next_picture(&vt), 1u);
}

// ---- camera warm-up

TEST_F(VisionTurn, ThePictureWaitsForTheCameraToWarmUp)
{
    ASSERT_EQ(vt_on_wake(&vt, 10000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt_warmup_remaining_ms(&vt, 10000), kWarmup);
    EXPECT_EQ(vt_warmup_remaining_ms(&vt, 10400), 600);   // a very short question
    EXPECT_EQ(vt_warmup_remaining_ms(&vt, 11000), 0);
    EXPECT_EQ(vt_warmup_remaining_ms(&vt, 15000), 0);     // never negative
}

// ---- timeouts

TEST_F(VisionTurn, TheConversationEndsAfterTheIdleTimeout)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt_tick(&vt, 9000, false), VT_ACT_NONE);   // exactly 8000 ms: not over yet
    EXPECT_EQ(vt_tick(&vt, 9001, false), VT_ACT_IDLE_TIMEOUT);
    EXPECT_EQ(vt.state, VT_IDLE);
}

TEST_F(VisionTurn, ActivityRestartsTheIdleTimer)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    vt_on_activity(&vt, 9000);
    EXPECT_EQ(vt_tick(&vt, 17000, false), VT_ACT_NONE);
    EXPECT_EQ(vt_tick(&vt, 17001, false), VT_ACT_IDLE_TIMEOUT);
}

TEST_F(VisionTurn, AQuestionAndItsAnswerRestartTheIdleTimer)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(ask(7000), VT_ACT_RESPOND);              // picture in at 7150
    EXPECT_EQ(vt_tick(&vt, 15000, false), VT_ACT_NONE);
    EXPECT_EQ(vt_tick(&vt, 15151, false), VT_ACT_IDLE_TIMEOUT);
}

TEST_F(VisionTurn, BusyKeepsTheConversationOpen)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt_tick(&vt, 60000, true), VT_ACT_NONE);   // user speaking / reply playing
    EXPECT_EQ(vt.state, VT_LISTENING);
}

TEST_F(VisionTurn, APendingPictureKeepsTheConversationOpen)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(vt_on_speech_stopped(&vt, 4000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_tick(&vt, 100000, false), VT_ACT_NONE);
    EXPECT_EQ(vt.state, VT_LISTENING);
}

TEST_F(VisionTurn, TheConversationLimitCapsABusyConversation)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    EXPECT_EQ(vt_tick(&vt, 1000 + 180000, true), VT_ACT_NONE);
    EXPECT_EQ(vt_tick(&vt, 1000 + 180001, true), VT_ACT_CONVERSATION_LIMIT);
    EXPECT_EQ(vt.state, VT_IDLE);
}

TEST_F(VisionTurn, TickInIdleDoesNothing)
{
    EXPECT_EQ(vt_tick(&vt, 1000000, false), VT_ACT_NONE);
    EXPECT_EQ(vt.state, VT_IDLE);
}

TEST_F(VisionTurn, TheNextWakeWordStartsANewConversationWithTheLastPicture)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(ask(4000), VT_ACT_RESPOND);
    ASSERT_EQ(vt_tick(&vt, 20000, false), VT_ACT_IDLE_TIMEOUT);

    ASSERT_EQ(vt_on_wake(&vt, 30000), VT_ACT_START_LISTENING);
    ASSERT_EQ(vt_on_speech_stopped(&vt, 33000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_picture_to_delete(&vt), 1u);   // still in the (same) session
    EXPECT_EQ(vt_next_picture(&vt), 2u);
}

// ---- losing the session

TEST_F(VisionTurn, ADisconnectEndsTheConversationAndForgetsThePicture)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(ask(4000), VT_ACT_RESPOND);
    vt_on_disconnect(&vt);
    EXPECT_EQ(vt.state, VT_IDLE);
    EXPECT_FALSE(vt.session_ready);

    vt_set_session_ready(&vt, true);              // reconnected: a new, empty conversation
    ASSERT_EQ(vt_on_wake(&vt, 50000), VT_ACT_START_LISTENING);
    ASSERT_EQ(vt_on_speech_stopped(&vt, 53000), VT_ACT_TAKE_PICTURE);
    EXPECT_EQ(vt_picture_to_delete(&vt), 0u);     // nothing to delete in the new session
    EXPECT_EQ(vt_next_picture(&vt), 2u);          // ids still never repeat
}

TEST_F(VisionTurn, ADisconnectWhileTakingAPictureDropsIt)
{
    ASSERT_EQ(vt_on_wake(&vt, 1000), VT_ACT_START_LISTENING);
    ASSERT_EQ(vt_on_speech_stopped(&vt, 4000), VT_ACT_TAKE_PICTURE);
    vt_on_disconnect(&vt);
    EXPECT_EQ(vt_on_picture(&vt, 4100, true), VT_ACT_NONE);   // no answer into a dead session
    EXPECT_EQ(vt.state, VT_IDLE);
}
