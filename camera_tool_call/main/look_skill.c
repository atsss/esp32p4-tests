#include "look_skill.h"

#include <stdio.h>

#include "esp_log.h"

static const char *TAG = "LOOK";

static const look_ops_t *s_ops;

void look_skill_init(const look_ops_t *ops)
{
    s_ops = ops;
}

static esp_err_t camera_look(const cJSON *args, char *out, size_t out_len)
{
    if (!s_ops || !s_ops->look) {
        snprintf(out, out_len, "{\"ok\":false,\"error\":\"the camera is not available\"}");
        return ESP_ERR_INVALID_STATE;
    }
    switch (s_ops->look()) {
    case LOOK_OK:
        snprintf(out, out_len,
                 "{\"ok\":true,\"note\":\"A new picture of what the camera sees right now was added "
                 "to the conversation as the latest image. Answer from that picture only.\"}");
        return ESP_OK;
    case LOOK_NO_CAMERA:
        ESP_LOGW(TAG, "The camera is not running");
        snprintf(out, out_len, "{\"ok\":false,\"error\":\"the camera is not running\"}");
        return ESP_ERR_INVALID_STATE;
    case LOOK_FAILED:
    default:
        ESP_LOGW(TAG, "Taking or sending the picture failed");
        snprintf(out, out_len, "{\"ok\":false,\"error\":\"the camera could not take a picture\"}");
        return ESP_FAIL;
    }
}

static const skill_action_t s_actions[] = {
    {
        .name = "look",
        .description = "Take a new picture with the camera and look at it. Call it whenever the user asks "
                       "about what is in front of the camera or what you can see: for example 'what is "
                       "that?', 'what can you see?', 'what is this?', 'read this' or 'what is in front of "
                       "the door?'. Call it again for every new question about the view, because the scene "
                       "may have changed. Never call it for questions that are not about the view.",
        .args_schema = NULL,
        .handler = camera_look,
    },
};

const skill_t look_skill = {
    .name = "camera",
    .actions = s_actions,
    .n_actions = sizeof(s_actions) / sizeof(s_actions[0]),
};
