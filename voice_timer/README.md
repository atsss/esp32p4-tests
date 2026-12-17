# voice_timer

Step 11: the step 10 voice assistant plus a **skill layer**. Chat works as before; ask for a timer
("Hi, ESP ... set a timer for 90 seconds") and the board sets it and rings an alarm when it expires.

Hardware: ESP32-P4-Function-EV-Board, ESP-IDF v6.1. Wi-Fi credentials and the OpenAI key are set up
exactly as in `voice_assistant` (`main/wifi_credentials.h`, `tools/provision.sh`).

## How a timer request flows

1. `session.update` includes a `tools` list generated from the skill table (`skill.c`): `timer__set`,
   `timer__stop`. `tool_choice` is `auto`, so ordinary chat never touches them.
2. The model answers a timer request with a `function_call` in `response.done`. The WebSocket callback
   only queues it.
3. `skill_task` runs the handler, sends `function_call_output` and `response.create`, and the model
   speaks the confirmation.
4. `timer__set` starts a local `esp_timer` (it works even if Wi-Fi drops). When it fires, `alarm.c`
   plays a beep pattern until it is stopped.

## Tasks and queues

Boxes are FreeRTOS tasks, cylinders are the queues / stream buffers between them, and dotted arrows are
shared flags (volatile variables, not queues). Audio is 16 kHz mono everywhere on the board.

```mermaid
flowchart LR
    subgraph HW[Codec]
        MIC([mic + echo ref])
        SPK([speaker])
    end
    NET((OpenAI Realtime<br/>WebSocket))

    FEED[feed_task]
    DET[detect_task<br/>AFE fetch]
    UP[upload_task]
    WS[WebSocket task<br/>ws_event / handle_server_event]
    MAIN[app_main loop<br/>state machine]
    SKILL[skill_task]
    PLAY[playback_task]
    ALARM[alarm_task]
    ETIMER[esp_timer task<br/>timer callback]

    UPBUF[(s_up_buf<br/>stream buffer)]
    EVQ[(s_queue<br/>app_event_t)]
    SKQ[(s_skill_queue<br/>skill_call_t*)]
    PLAYBUF[(s_play_buf<br/>stream buffer)]

    MIC --> FEED
    FEED -->|"AFE feed"| DET
    DET -->|"cleaned PCM, only while LISTENING"| UPBUF
    DET -->|"EV_WAKE"| EVQ
    UPBUF --> UP
    UP -->|"16k to 24k, base64,<br/>input_audio_buffer.append"| NET

    NET -->|"server events"| WS
    WS -->|"audio deltas, 24k to 16k"| PLAYBUF
    WS -->|"EV_SESSION_*, EV_SPEECH_STARTED,<br/>EV_DISCONNECTED, EV_ERROR"| EVQ
    WS -->|"function_call from response.done"| SKQ

    EVQ --> MAIN
    MAIN -->|"session.update (with tools),<br/>conversation.item.truncate"| NET
    MAIN -->|"wake beep"| PLAYBUF
    MAIN -->|"EV_WAKE while ringing: alarm_stop()"| ALARM

    SKQ --> SKILL
    SKILL -->|"timer__set / timer__stop"| ETIMER
    SKILL -->|"function_call_output +<br/>response.create"| NET
    SKILL -->|"timer__stop: alarm_stop()"| ALARM

    ETIMER -->|"on_expired: alarm_start()"| ALARM
    ALARM -->|"beep pattern, only when the speaker is free"| PLAYBUF
    PLAYBUF --> PLAY
    PLAY --> SPK

    ALARM -. "s_flush_requested" .-> PLAY
    WS -. "s_responding, s_user_speaking,<br/>s_response_done, s_flush_requested" .-> PLAY
    WS -. "s_responding, s_user_speaking" .-> ALARM
```

| Channel | Type | Producers | Consumer |
|---|---|---|---|
| `s_queue` | queue of `app_event_t` (16) | `detect_task` (`EV_WAKE`), WebSocket task (session, speech, error, disconnect events) | `app_main` loop |
| `s_skill_queue` | queue of `skill_call_t *` (4) | WebSocket task (from `response.done`) | `skill_task` |
| `s_play_buf` | stream buffer, 20 s of audio in PSRAM | WebSocket task (reply audio), `app_main` (wake beep), `alarm_task` (alarm) | `playback_task` |
| `s_up_buf` | stream buffer, 4 s of audio in PSRAM | `detect_task` | `upload_task` |

Notes:
- The WebSocket task never runs a skill; it only queues the call, so a slow handler cannot stall the
  connection. `skill_task` and `upload_task` both send on the WebSocket, which the client serialises.
- `alarm_task` only writes to `s_play_buf` when it is empty and no reply is being generated or played, so
  the alarm cannot get mixed into a reply.
- `alarm_start()` / `alarm_stop()` just set a flag, so they are safe to call from any task.

## Stopping the alarm

- say the wake word ("Hi, ESP"): the alarm stops and the assistant starts listening, so
  "stop the timer" also works; or
- press the BOOT button (GPIO 35); or
- wait: it goes quiet after 60 s.

The alarm never plays over a reply or while you are speaking; it waits for a gap.

## Adding a skill

1. Write `foo_skill.c` with a `const skill_t foo_skill` (see `timer_skill.c`): per action a description,
   a JSON Schema string for the arguments, and a handler that writes a JSON result.
2. Add the file to `main/CMakeLists.txt`.
3. In `skill.c`, add `extern const skill_t foo_skill;` and list it in `s_skills[]`.

Tools are named `skill__action`, so skill names must not contain `__`.

## Testing without the API

Set `TIMER_SELFTEST` to 1 in `voice_timer.c`, build and flash. The board sets a 5 s timer and rings;
say "Hi, ESP" or press BOOT to stop it (it is then re-armed for 10 s). This checks the alarm and
whether the wake word is still heard while the alarm plays. Set it back to 0 afterwards.
