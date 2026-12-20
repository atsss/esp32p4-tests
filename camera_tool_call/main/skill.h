/*
 * Skill layer: the voice assistant's "things it can do".
 *
 * A skill is a name plus a list of actions. Each action has a description, a JSON
 * Schema for its arguments and a handler. The registry in skill.c turns every
 * (skill, action) pair into an OpenAI Realtime function tool named "skill__action"
 * and dispatches the model's function calls back to the handler.
 *
 * To add a skill: write a new file with a `const skill_t`, declare it extern in
 * skill.c and add it to s_skills[]. Nothing else in the firmware needs to change.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

/*
 * Runs one action. `args` is the parsed arguments object (never NULL). Write a JSON
 * object describing the outcome to `out` (it is sent back to the model, which words
 * the reply). Return ESP_OK on success, anything else on failure.
 */
typedef esp_err_t (*skill_handler_t)(const cJSON *args, char *out, size_t out_len);

typedef struct {
    const char *name;           /* e.g. "set" */
    const char *description;    /* tells the model when to call it */
    const char *args_schema;    /* JSON Schema (object) as a string, or NULL for no arguments */
    skill_handler_t handler;
} skill_action_t;

typedef struct {
    const char *name;           /* e.g. "timer"; must not contain "__" */
    const skill_action_t *actions;
    size_t n_actions;
} skill_t;

/* Appends one {"type":"function",...} tool per action to the cJSON array `tools`. */
void skill_build_tools(cJSON *tools);

/*
 * Runs the tool called `tool_name` ("skill__action") with `args_json` (the model's
 * arguments string; NULL or "" means no arguments). Always leaves a JSON object in
 * `out`. Returns true if the handler succeeded.
 */
bool skill_invoke(const char *tool_name, const char *args_json, char *out, size_t out_len);
