#include "skill.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "SKILL";

#define TOOL_SEP "__"

extern const skill_t timer_skill;
extern const skill_t look_skill;

static const skill_t *const s_skills[] = {
    &timer_skill,
    &look_skill,
};

#define N_SKILLS (sizeof(s_skills) / sizeof(s_skills[0]))

void skill_build_tools(cJSON *tools)
{
    for (size_t i = 0; i < N_SKILLS; i++) {
        const skill_t *s = s_skills[i];
        for (size_t j = 0; j < s->n_actions; j++) {
            const skill_action_t *a = &s->actions[j];
            char name[64];
            snprintf(name, sizeof(name), "%s" TOOL_SEP "%s", s->name, a->name);

            cJSON *tool = cJSON_CreateObject();
            cJSON_AddStringToObject(tool, "type", "function");
            cJSON_AddStringToObject(tool, "name", name);
            cJSON_AddStringToObject(tool, "description", a->description);
            cJSON *params = a->args_schema ? cJSON_Parse(a->args_schema) : NULL;
            if (!params) {
                params = cJSON_CreateObject();
                cJSON_AddStringToObject(params, "type", "object");
                cJSON_AddObjectToObject(params, "properties");
            }
            cJSON_AddItemToObject(tool, "parameters", params);
            cJSON_AddItemToArray(tools, tool);
        }
    }
}

static void fail(char *out, size_t out_len, const char *why)
{
    snprintf(out, out_len, "{\"ok\":false,\"error\":\"%s\"}", why);
}

bool skill_invoke(const char *tool_name, const char *args_json, char *out, size_t out_len)
{
    out[0] = '\0';
    const char *sep = strstr(tool_name, TOOL_SEP);
    if (!sep || sep == tool_name || sep[sizeof(TOOL_SEP) - 1] == '\0') {
        fail(out, out_len, "unknown tool");
        return false;
    }
    size_t skill_len = sep - tool_name;
    const char *action_name = sep + sizeof(TOOL_SEP) - 1;

    const skill_action_t *action = NULL;
    for (size_t i = 0; i < N_SKILLS && !action; i++) {
        const skill_t *s = s_skills[i];
        if (strlen(s->name) != skill_len || strncmp(s->name, tool_name, skill_len) != 0) {
            continue;
        }
        for (size_t j = 0; j < s->n_actions; j++) {
            if (strcmp(s->actions[j].name, action_name) == 0) {
                action = &s->actions[j];
                break;
            }
        }
    }
    if (!action) {
        ESP_LOGW(TAG, "Unknown tool: %s", tool_name);
        fail(out, out_len, "unknown tool");
        return false;
    }

    cJSON *args = (args_json && args_json[0]) ? cJSON_Parse(args_json) : cJSON_CreateObject();
    if (!args || !cJSON_IsObject(args)) {
        cJSON_Delete(args);
        fail(out, out_len, "arguments are not a JSON object");
        return false;
    }
    esp_err_t err = action->handler(args, out, out_len);
    cJSON_Delete(args);
    if (out[0] == '\0') {
        if (err == ESP_OK) {
            snprintf(out, out_len, "{\"ok\":true}");
        } else {
            fail(out, out_len, "action failed");
        }
    }
    return err == ESP_OK;
}
