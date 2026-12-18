#include <gtest/gtest.h>

#include <cstdlib>
#include <string>

extern "C" {
#include "cJSON.h"
#include "turn_record.h"
}

namespace {

tr_usage_t usage(int in = 686, int img = 323, int aud = 80, int txt = 283, int out = 284)
{
    return tr_usage_t{ in, img, aud, txt, out };
}

class TurnRecordTest : public ::testing::Test {
protected:
    void SetUp() override { tr_init(&tr); }

    // One full turn: question ends, picture, reply streamed, done.
    unsigned run_turn(const char *item, const char *answer, int64_t t0)
    {
        tr_turn_t *t = tr_begin(&tr, item, t0);
        unsigned n = t->turn;
        tr_set_picture(&tr, n, true, n, 50000, 127);
        tr_on_response_created(&tr);
        tr_on_first_audio(&tr, t0 + 900);
        tr_on_answer_delta(&tr, answer);
        tr_on_response_done(&tr, "completed", nullptr, t0 + 5000);
        return n;
    }

    tr_t tr;
};

cJSON *parse(char *json)
{
    cJSON *o = cJSON_Parse(json);
    free(json);
    return o;
}

TEST_F(TurnRecordTest, TurnNumbersCountUpFromOne)
{
    EXPECT_EQ(tr_begin(&tr, "a", 0)->turn, 1u);
    EXPECT_EQ(tr_begin(&tr, "b", 0)->turn, 2u);
}

TEST_F(TurnRecordTest, NothingFinishedWhileReplyIsRunning)
{
    tr_begin(&tr, "item_1", 1000);
    tr_on_response_created(&tr);
    tr_turn_t out;
    EXPECT_FALSE(tr_take_finished(&tr, 2000, &out));
}

TEST_F(TurnRecordTest, FinishedWhenReplyDoneAndQuestionArrived)
{
    run_turn("item_1", "I see a plant.", 1000);
    tr_turn_t out;
    EXPECT_FALSE(tr_take_finished(&tr, 6100, &out));   // still waiting for the question text
    tr_on_question(&tr, "item_1", "What is that?");
    ASSERT_TRUE(tr_take_finished(&tr, 6100, &out));
    EXPECT_STREQ(out.question, "What is that?");
    EXPECT_STREQ(out.answer, "I see a plant.");
    EXPECT_STREQ(out.status, "completed");
    EXPECT_EQ(out.first_audio_ms, 900);
    EXPECT_FALSE(tr_take_finished(&tr, 6100, &out));   // slot was freed
}

TEST_F(TurnRecordTest, QuestionArrivingBeforeTheReplyEnds)
{
    tr_begin(&tr, "item_1", 1000);
    tr_on_question(&tr, "item_1", "Hello");
    tr_on_response_created(&tr);
    tr_on_answer_delta(&tr, "Hi");
    tr_turn_t out;
    EXPECT_FALSE(tr_take_finished(&tr, 3000, &out));
    tr_on_response_done(&tr, "completed", nullptr, 4000);
    ASSERT_TRUE(tr_take_finished(&tr, 4000, &out));
    EXPECT_STREQ(out.question, "Hello");
}

TEST_F(TurnRecordTest, GivesUpWaitingForTheQuestionText)
{
    run_turn("item_1", "ok", 1000);   // done at 6000
    tr_turn_t out;
    EXPECT_FALSE(tr_take_finished(&tr, 6000 + TR_QUESTION_WAIT_MS - 1, &out));
    ASSERT_TRUE(tr_take_finished(&tr, 6000 + TR_QUESTION_WAIT_MS, &out));
    EXPECT_FALSE(out.question_known);
}

TEST_F(TurnRecordTest, FailedTranscriptionCountsAsKnown)
{
    run_turn("item_1", "ok", 1000);
    tr_on_question(&tr, "item_1", nullptr);
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 6000, &out));
    EXPECT_TRUE(out.question_failed);
}

TEST_F(TurnRecordTest, QuestionsAreMatchedByItemId)
{
    run_turn("item_1", "first", 1000);
    run_turn("item_2", "second", 10000);
    tr_on_question(&tr, "item_2", "Second question");
    tr_on_question(&tr, "item_1", "First question");
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 20000, &out));
    EXPECT_STREQ(out.question, "First question");
    EXPECT_STREQ(out.answer, "first");
    ASSERT_TRUE(tr_take_finished(&tr, 20000, &out));
    EXPECT_STREQ(out.question, "Second question");
}

TEST_F(TurnRecordTest, UnknownQuestionItemIsIgnored)
{
    tr_begin(&tr, "item_1", 0);
    tr_on_question(&tr, "other", "x");
    tr_on_question(&tr, nullptr, "x");
    tr_on_question(&tr, "", "x");
    tr_turn_t out;
    tr_on_response_created(&tr);
    tr_on_response_done(&tr, "completed", nullptr, 100);
    EXPECT_FALSE(tr_take_finished(&tr, 100, &out));
}

TEST_F(TurnRecordTest, AnswerDeltasAreConcatenated)
{
    tr_begin(&tr, "item_1", 0);
    tr_on_response_created(&tr);
    tr_on_answer_delta(&tr, "I see ");
    tr_on_answer_delta(&tr, "a ");
    tr_on_answer_delta(&tr, "plant.");
    tr_on_response_done(&tr, "completed", nullptr, 10);
    tr_on_question(&tr, "item_1", "q");
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 10, &out));
    EXPECT_STREQ(out.answer, "I see a plant.");
    EXPECT_FALSE(out.answer_truncated);
}

TEST_F(TurnRecordTest, LongAnswerIsTruncatedNotOverflowed)
{
    tr_begin(&tr, "item_1", 0);
    tr_on_response_created(&tr);
    std::string chunk(1000, 'x');
    tr_on_answer_delta(&tr, chunk.c_str());
    tr_on_answer_delta(&tr, chunk.c_str());
    tr_on_answer_delta(&tr, chunk.c_str());
    tr_on_response_done(&tr, "completed", nullptr, 10);
    tr_on_question(&tr, "item_1", "q");
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 10, &out));
    EXPECT_EQ(strlen(out.answer), (size_t)TR_ANSWER_MAX - 1);
    EXPECT_TRUE(out.answer_truncated);
}

TEST_F(TurnRecordTest, DeltaBeforeResponseCreatedIsIgnored)
{
    tr_begin(&tr, "item_1", 0);
    tr_on_answer_delta(&tr, "stray");
    tr_on_response_created(&tr);
    tr_on_answer_delta(&tr, "real");
    tr_on_response_done(&tr, "completed", nullptr, 10);
    tr_on_question(&tr, "item_1", "q");
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 10, &out));
    EXPECT_STREQ(out.answer, "real");
}

TEST_F(TurnRecordTest, BargeInCancelsOneReplyAndStartsTheNext)
{
    // First reply is cancelled, then the second question gets its own reply.
    tr_begin(&tr, "item_1", 1000);
    tr_on_response_created(&tr);
    tr_on_answer_delta(&tr, "It is a");
    tr_begin(&tr, "item_2", 2500);                 // user spoke again
    tr_on_response_done(&tr, "cancelled", nullptr, 2600);
    tr_on_response_created(&tr);                   // reply to the second question
    tr_on_answer_delta(&tr, "A plant.");
    tr_on_response_done(&tr, "completed", nullptr, 5000);
    tr_on_question(&tr, "item_1", "What is that?");
    tr_on_question(&tr, "item_2", "I mean the thing on the left");

    tr_turn_t a, b;
    ASSERT_TRUE(tr_take_finished(&tr, 6000, &a));
    ASSERT_TRUE(tr_take_finished(&tr, 6000, &b));
    EXPECT_STREQ(a.status, "cancelled");
    EXPECT_STREQ(a.answer, "It is a");
    EXPECT_STREQ(b.status, "completed");
    EXPECT_STREQ(b.answer, "A plant.");
}

TEST_F(TurnRecordTest, TurnsComeOutOldestFirst)
{
    run_turn("i1", "one", 0);
    run_turn("i2", "two", 10000);
    tr_on_question(&tr, "i2", "q2");
    tr_on_question(&tr, "i1", "q1");
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 20000, &out));
    EXPECT_EQ(out.turn, 1u);
    ASSERT_TRUE(tr_take_finished(&tr, 20000, &out));
    EXPECT_EQ(out.turn, 2u);
}

TEST_F(TurnRecordTest, StaleTurnEndsAsIncomplete)
{
    tr_begin(&tr, "item_1", 1000);
    tr_turn_t out;
    EXPECT_FALSE(tr_take_finished(&tr, 1000 + TR_STALE_MS - 1, &out));
    EXPECT_FALSE(tr_take_finished(&tr, 1000 + TR_STALE_MS, &out));   // now waits for the question text
    ASSERT_TRUE(tr_take_finished(&tr, 1000 + TR_STALE_MS + TR_QUESTION_WAIT_MS, &out));
    EXPECT_STREQ(out.status, "incomplete");
}

TEST_F(TurnRecordTest, AbortAllMarksUnfinishedTurnsOnly)
{
    run_turn("i1", "done", 0);
    tr_begin(&tr, "i2", 6000);
    tr_abort_all(&tr, "disconnected", 7000);
    tr_on_question(&tr, "i1", "q1");
    tr_on_question(&tr, "i2", "q2");
    tr_turn_t a, b;
    ASSERT_TRUE(tr_take_finished(&tr, 7000, &a));
    ASSERT_TRUE(tr_take_finished(&tr, 7000, &b));
    EXPECT_STREQ(a.status, "completed");
    EXPECT_STREQ(b.status, "disconnected");
}

TEST_F(TurnRecordTest, FullSlotsDropTheOldestTurn)
{
    for (int i = 0; i < TR_SLOTS + 1; i++) {
        tr_begin(&tr, ("i" + std::to_string(i)).c_str(), i);
    }
    tr_on_question(&tr, "i0", "dropped");   // slot of turn 1 was reused, so nothing matches
    tr_abort_all(&tr, "x", 100000);
    tr_on_question(&tr, "i1", "q");
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 100000, &out));
    EXPECT_EQ(out.turn, 2u);
}

TEST_F(TurnRecordTest, ResponseDoneWithoutATurnIsHarmless)
{
    tr_on_response_created(&tr);
    tr_on_answer_delta(&tr, "x");
    tr_on_first_audio(&tr, 1);
    tr_on_response_done(&tr, "completed", nullptr, 2);
    tr_turn_t out;
    EXPECT_FALSE(tr_take_finished(&tr, 100000, &out));
}

TEST_F(TurnRecordTest, FirstAudioIsOnlyTakenOnce)
{
    tr_begin(&tr, "i1", 1000);
    tr_on_response_created(&tr);
    tr_on_first_audio(&tr, 1900);
    tr_on_first_audio(&tr, 2500);
    tr_on_response_done(&tr, "completed", nullptr, 3000);
    tr_on_question(&tr, "i1", "q");
    tr_turn_t out;
    ASSERT_TRUE(tr_take_finished(&tr, 3000, &out));
    EXPECT_EQ(out.first_audio_ms, 900);
}

TEST_F(TurnRecordTest, ReplyWithoutAudioHasNoFirstAudio)
{
    run_turn("i1", "x", 0);   // audio at 900
    tr_begin(&tr, "i2", 10000);
    tr_on_response_created(&tr);
    tr_on_response_done(&tr, "failed", nullptr, 11000);
    tr_on_question(&tr, "i1", "q");
    tr_on_question(&tr, "i2", "q");
    tr_turn_t a, b;
    ASSERT_TRUE(tr_take_finished(&tr, 20000, &a));
    ASSERT_TRUE(tr_take_finished(&tr, 20000, &b));
    EXPECT_EQ(b.first_audio_ms, -1);
}

// ---- JSON

TEST_F(TurnRecordTest, JsonHasAllFields)
{
    unsigned n = run_turn("item_1", "I see a \"plant\".\nNice.", 1000);
    tr_set_picture(&tr, n, true, 7, 64837, 253);
    tr_usage_t u = usage();
    tr_on_response_done(&tr, "completed", &u, 6000);   // no-op: already done, keeps first values
    tr_on_question(&tr, "item_1", "What's that? \xE6\x97\xA5\xE6\x9C\xAC");
    tr_turn_t t;
    ASSERT_TRUE(tr_take_finished(&tr, 7000, &t));
    cJSON *o = parse(tr_to_json(&t, 2, "2026-12-18T10:30:45Z", "t0001"));
    ASSERT_NE(o, nullptr);
    EXPECT_EQ(cJSON_GetObjectItem(o, "session")->valueint, 2);
    EXPECT_EQ(cJSON_GetObjectItem(o, "turn")->valueint, 1);
    EXPECT_STREQ(cJSON_GetObjectItem(o, "time")->valuestring, "2026-12-18T10:30:45Z");
    EXPECT_STREQ(cJSON_GetObjectItem(o, "dir")->valuestring, "t0001");
    EXPECT_STREQ(cJSON_GetObjectItem(o, "question")->valuestring, "What's that? \xE6\x97\xA5\xE6\x9C\xAC");
    EXPECT_STREQ(cJSON_GetObjectItem(o, "answer")->valuestring, "I see a \"plant\".\nNice.");
    EXPECT_STREQ(cJSON_GetObjectItem(o, "status")->valuestring, "completed");
    cJSON *p = cJSON_GetObjectItem(o, "picture");
    ASSERT_TRUE(cJSON_IsObject(p));
    EXPECT_STREQ(cJSON_GetObjectItem(p, "file")->valuestring, "frame.jpg");
    EXPECT_STREQ(cJSON_GetObjectItem(p, "item_id")->valuestring, "cam_7");
    EXPECT_EQ(cJSON_GetObjectItem(p, "bytes")->valueint, 64837);
    EXPECT_EQ(cJSON_GetObjectItem(p, "ready_ms")->valueint, 253);
    EXPECT_EQ(cJSON_GetObjectItem(o, "first_audio_ms")->valueint, 900);
    cJSON_Delete(o);
}

TEST_F(TurnRecordTest, JsonUsageAndNulls)
{
    tr_begin(&tr, "item_1", 0);
    tr_on_response_created(&tr);
    tr_usage_t u = usage();
    tr_on_response_done(&tr, "completed", &u, 10);
    tr_turn_t t;
    ASSERT_TRUE(tr_take_finished(&tr, 10 + TR_QUESTION_WAIT_MS, &t));
    cJSON *o = parse(tr_to_json(&t, 1, nullptr, nullptr));
    ASSERT_NE(o, nullptr);
    EXPECT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(o, "time")));
    EXPECT_EQ(cJSON_GetObjectItem(o, "dir"), nullptr);
    EXPECT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(o, "question")));
    EXPECT_STREQ(cJSON_GetObjectItem(o, "question_note")->valuestring, "transcription not received");
    EXPECT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(o, "picture")));   // no picture was recorded
    EXPECT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(o, "first_audio_ms")));
    cJSON *us = cJSON_GetObjectItem(o, "usage");
    EXPECT_EQ(cJSON_GetObjectItem(us, "input")->valueint, 686);
    EXPECT_EQ(cJSON_GetObjectItem(us, "image")->valueint, 323);
    EXPECT_EQ(cJSON_GetObjectItem(us, "output")->valueint, 284);
    cJSON_Delete(o);
}

TEST_F(TurnRecordTest, JsonUnreportedUsageIsNull)
{
    tr_begin(&tr, "item_1", 0);
    tr_abort_all(&tr, "disconnected", 5);
    tr_turn_t t;
    ASSERT_TRUE(tr_take_finished(&tr, 5 + TR_QUESTION_WAIT_MS, &t));
    cJSON *o = parse(tr_to_json(&t, 1, nullptr, nullptr));
    cJSON *us = cJSON_GetObjectItem(o, "usage");
    EXPECT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(us, "input")));
    cJSON_Delete(o);
}

TEST_F(TurnRecordTest, JsonPictureFailedIsNull)
{
    tr_turn_t *t0 = tr_begin(&tr, "i1", 0);
    tr_set_picture(&tr, t0->turn, false, 3, 0, 0);
    tr_abort_all(&tr, "x", 1);
    tr_turn_t t;
    ASSERT_TRUE(tr_take_finished(&tr, 1 + TR_QUESTION_WAIT_MS, &t));
    cJSON *o = parse(tr_to_json(&t, 1, nullptr, nullptr));
    EXPECT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(o, "picture")));
    cJSON_Delete(o);
}

TEST_F(TurnRecordTest, JsonFailedTranscriptionNote)
{
    run_turn("i1", "x", 0);
    tr_on_question(&tr, "i1", nullptr);
    tr_turn_t t;
    ASSERT_TRUE(tr_take_finished(&tr, 6000, &t));
    cJSON *o = parse(tr_to_json(&t, 1, nullptr, nullptr));
    EXPECT_STREQ(cJSON_GetObjectItem(o, "question_note")->valuestring, "transcription failed");
    cJSON_Delete(o);
}

TEST_F(TurnRecordTest, JsonIsOneLine)
{
    run_turn("i1", "line one\nline two", 0);
    tr_on_question(&tr, "i1", "a\nb");
    tr_turn_t t;
    ASSERT_TRUE(tr_take_finished(&tr, 6000, &t));
    char *s = tr_to_json(&t, 1, nullptr, nullptr);
    EXPECT_EQ(strchr(s, '\n'), nullptr);
    free(s);
}

// ---- paths, session names, time

TEST(TurnRecordPaths, TurnFilePath)
{
    char b[96];
    tr_path(b, sizeof(b), 2, 7, "frame.jpg");
    EXPECT_STREQ(b, "/sdcard/vision/s0002/t0007/frame.jpg");
}

TEST(TurnRecordPaths, TurnDirAndSessionDir)
{
    char b[96];
    tr_path(b, sizeof(b), 12, 345, nullptr);
    EXPECT_STREQ(b, "/sdcard/vision/s0012/t0345");
    tr_path(b, sizeof(b), 12, 0, "ignored");
    EXPECT_STREQ(b, "/sdcard/vision/s0012");
}

TEST(TurnRecordPaths, ReturnsFullLengthWhenTruncated)
{
    char b[8];
    size_t n = tr_path(b, sizeof(b), 1, 1, "frame.jpg");
    EXPECT_EQ(n, strlen("/sdcard/vision/s0001/t0001/frame.jpg"));
    EXPECT_EQ(strlen(b), sizeof(b) - 1);
}

TEST(TurnRecordPaths, TurnDirName)
{
    char b[8];
    tr_turn_dir_name(b, sizeof(b), 7);
    EXPECT_STREQ(b, "t0007");
}

TEST(TurnRecordPaths, ParseSessionDir)
{
    EXPECT_EQ(tr_parse_session_dir("s0002"), 2);
    EXPECT_EQ(tr_parse_session_dir("s0120"), 120);
    EXPECT_EQ(tr_parse_session_dir("s12345"), 12345);
    EXPECT_EQ(tr_parse_session_dir("s000"), -1);      // too short to be ours
    EXPECT_EQ(tr_parse_session_dir("t0002"), -1);
    EXPECT_EQ(tr_parse_session_dir("s00x2"), -1);
    EXPECT_EQ(tr_parse_session_dir("history.jsonl"), -1);
    EXPECT_EQ(tr_parse_session_dir(""), -1);
    EXPECT_EQ(tr_parse_session_dir(nullptr), -1);
}

TEST(TurnRecordTime, FormatsUtc)
{
    char b[32];
    ASSERT_TRUE(tr_format_time(b, sizeof(b), 1781778645));
    EXPECT_STREQ(b, "2026-06-18T10:30:45Z");
}

TEST(TurnRecordTime, UnsetClockGivesEmptyString)
{
    char b[32] = "junk";
    EXPECT_FALSE(tr_format_time(b, sizeof(b), 12));
    EXPECT_STREQ(b, "");
    EXPECT_FALSE(tr_format_time(b, sizeof(b), 0));
}

}  // namespace
