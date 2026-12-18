#include <gtest/gtest.h>

#include <string>

extern "C" {
#include "skill.h"
}

namespace {

struct Result {
    bool ok;
    std::string out;
};

Result invoke(const char *tool, const char *args)
{
    char out[256];
    bool ok = skill_invoke(tool, args, out, sizeof(out));
    return {ok, out};
}

}  // namespace

TEST(SkillBuildTools, AddsOneFunctionToolPerAction)
{
    cJSON *tools = cJSON_CreateArray();
    skill_build_tools(tools);

    ASSERT_EQ(cJSON_GetArraySize(tools), 3);
    cJSON *set = cJSON_GetArrayItem(tools, 0);
    EXPECT_STREQ(cJSON_GetObjectItem(set, "type")->valuestring, "function");
    EXPECT_STREQ(cJSON_GetObjectItem(set, "name")->valuestring, "timer__set");
    EXPECT_TRUE(cJSON_IsString(cJSON_GetObjectItem(set, "description")));
    cJSON *props = cJSON_GetObjectItem(cJSON_GetObjectItem(set, "parameters"), "properties");
    EXPECT_NE(cJSON_GetObjectItem(props, "duration_sec"), nullptr);

    cJSON *stop = cJSON_GetArrayItem(tools, 1);
    EXPECT_STREQ(cJSON_GetObjectItem(stop, "name")->valuestring, "timer__stop");

    cJSON *look = cJSON_GetArrayItem(tools, 2);
    EXPECT_STREQ(cJSON_GetObjectItem(look, "type")->valuestring, "function");
    EXPECT_STREQ(cJSON_GetObjectItem(look, "name")->valuestring, "camera__look");
    EXPECT_TRUE(cJSON_IsString(cJSON_GetObjectItem(look, "description")));
    cJSON_Delete(tools);
}

TEST(SkillBuildTools, ActionWithoutSchemaGetsEmptyObjectSchema)
{
    cJSON *tools = cJSON_CreateArray();
    skill_build_tools(tools);
    for (int i : {1, 2}) {   // timer__stop and camera__look take no arguments
        cJSON *params = cJSON_GetObjectItem(cJSON_GetArrayItem(tools, i), "parameters");
        EXPECT_STREQ(cJSON_GetObjectItem(params, "type")->valuestring, "object") << i;
        EXPECT_TRUE(cJSON_IsObject(cJSON_GetObjectItem(params, "properties"))) << i;
    }
    cJSON_Delete(tools);
}

TEST(SkillBuildTools, EveryToolIsNamedSkillSeparatorAction)
{
    cJSON *tools = cJSON_CreateArray();
    skill_build_tools(tools);
    cJSON *tool;
    cJSON_ArrayForEach(tool, tools) {
        std::string name = cJSON_GetObjectItem(tool, "name")->valuestring;
        size_t sep = name.find("__");
        EXPECT_NE(sep, std::string::npos) << name;
        EXPECT_GT(sep, 0u) << name;
        EXPECT_LT(sep + 2, name.size()) << name;
    }
    cJSON_Delete(tools);
}

TEST(SkillInvoke, RejectsMalformedToolNames)
{
    for (const char *name : {"", "timer", "timer__", "__set", "nope__set", "timer__nope", "timers__set"}) {
        auto r = invoke(name, "{}");
        EXPECT_FALSE(r.ok) << name;
        EXPECT_EQ(r.out, "{\"ok\":false,\"error\":\"unknown tool\"}") << name;
    }
}

TEST(SkillInvoke, RejectsArgumentsThatAreNotAJsonObject)
{
    for (const char *args : {"{", "[1,2]", "42", "\"text\""}) {
        auto r = invoke("timer__stop", args);
        EXPECT_FALSE(r.ok) << args;
        EXPECT_EQ(r.out, "{\"ok\":false,\"error\":\"arguments are not a JSON object\"}") << args;
    }
}

TEST(SkillInvoke, NullOrEmptyArgumentsMeanNoArguments)
{
    EXPECT_TRUE(invoke("timer__stop", nullptr).ok);
    EXPECT_TRUE(invoke("timer__stop", "").ok);
}

TEST(SkillInvoke, HandlerFailureIsReportedAsJson)
{
    auto r = invoke("timer__set", "{}");
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.out.find("\"ok\":false"), std::string::npos);
}
