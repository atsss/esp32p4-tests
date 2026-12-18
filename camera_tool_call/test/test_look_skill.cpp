#include <gtest/gtest.h>

#include <string>

extern "C" {
#include "look_skill.h"
}

namespace {

struct Result {
    bool ok;
    std::string out;
};

Result invoke(const char *args = "{}")
{
    char out[256];
    bool ok = skill_invoke("camera__look", args, out, sizeof(out));
    return {ok, out};
}

int g_calls;
look_result_t g_next;

look_result_t fake_look(void)
{
    g_calls++;
    return g_next;
}

const look_ops_t kOps = { fake_look };

class LookSkillTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        g_calls = 0;
        g_next = LOOK_OK;
        look_skill_init(&kOps);
    }
    void TearDown() override { look_skill_init(nullptr); }
};

}  // namespace

TEST_F(LookSkillTest, SuccessTakesOnePictureAndTellsTheModel)
{
    auto r = invoke();
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(g_calls, 1);
    EXPECT_NE(r.out.find("\"ok\":true"), std::string::npos);
    EXPECT_NE(r.out.find("picture"), std::string::npos);
}

TEST_F(LookSkillTest, EveryCallTakesANewPicture)
{
    invoke();
    invoke();
    invoke();
    EXPECT_EQ(g_calls, 3);
}

TEST_F(LookSkillTest, ArgumentsAreIgnored)
{
    EXPECT_TRUE(invoke("{\"anything\":1}").ok);
    EXPECT_TRUE(invoke("").ok);
    EXPECT_EQ(g_calls, 2);
}

TEST_F(LookSkillTest, CameraNotRunningIsReported)
{
    g_next = LOOK_NO_CAMERA;
    auto r = invoke();
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.out, "{\"ok\":false,\"error\":\"the camera is not running\"}");
}

TEST_F(LookSkillTest, CaptureFailureIsReported)
{
    g_next = LOOK_FAILED;
    auto r = invoke();
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.out, "{\"ok\":false,\"error\":\"the camera could not take a picture\"}");
}

TEST_F(LookSkillTest, UnknownResultCountsAsFailure)
{
    g_next = static_cast<look_result_t>(99);
    EXPECT_FALSE(invoke().ok);
}

TEST_F(LookSkillTest, WithoutOpsTheCameraIsNotAvailable)
{
    look_skill_init(nullptr);
    auto r = invoke();
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.out, "{\"ok\":false,\"error\":\"the camera is not available\"}");
    EXPECT_EQ(g_calls, 0);
}

TEST_F(LookSkillTest, OpsWithoutLookFunctionAreNotAvailable)
{
    static const look_ops_t empty = { nullptr };
    look_skill_init(&empty);
    EXPECT_FALSE(invoke().ok);
}

TEST_F(LookSkillTest, ResultIsAlwaysAJsonObject)
{
    for (look_result_t r : {LOOK_OK, LOOK_NO_CAMERA, LOOK_FAILED}) {
        g_next = r;
        auto res = invoke();
        EXPECT_EQ(res.out.front(), '{');
        EXPECT_EQ(res.out.back(), '}');
    }
}

TEST_F(LookSkillTest, TimerToolsStillWorkNextToTheCamera)
{
    char out[256];
    EXPECT_TRUE(skill_invoke("timer__stop", "{}", out, sizeof(out)));
    EXPECT_EQ(g_calls, 0);
}
