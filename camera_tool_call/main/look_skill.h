/*
 * Camera skill: lets the model look through the camera when it needs to.
 *   camera__look   take a new picture and add it to the conversation
 *
 * The skill itself only talks to the model's side (arguments, result text). Taking the picture
 * and uploading it is done by the firmware through look_ops_t, so this file has no camera or
 * WebSocket code and is unit-tested on the host.
 */
#pragma once

#include "skill.h"

typedef enum {
    LOOK_OK = 0,        /* a new picture is in the conversation */
    LOOK_NO_CAMERA,     /* the camera is not running */
    LOOK_FAILED,        /* capture or upload failed */
} look_result_t;

typedef struct {
    look_result_t (*look)(void);   /* take a picture, replace the old one, upload it; blocks until sent */
} look_ops_t;

/* Must be called before the first camera__look (NULL = camera not available). */
void look_skill_init(const look_ops_t *ops);

extern const skill_t look_skill;
