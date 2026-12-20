# ESP32P4 Test Examples

Test projects for the **ESP32-P4-Function-EV-Board**, built with **ESP-IDF v6.1.0** on **Ubuntu 24.04 LTS**.

| Item | Configuration |
|---|---|
| Host OS | Ubuntu 24.04 LTS |
| Target Board | ESP32-P4-Function-EV-Board |
| ESP-IDF | v6.1.0 |
| Target Architecture | RISC-V (dual-core) |
| RTOS | FreeRTOS (included in ESP-IDF) |
| Build System | CMake + Ninja |
| ESP-IDF Installation Manager | EIM |

ESP-IDF includes FreeRTOS, so it does not need to be installed separately.

## Projects

| Directory | Description |
|---|---|
| `hello_world/` | ESP-IDF Hello World example, used to verify the environment |
| `basic_task/` | Basic FreeRTOS example: two tasks (A every 1 s, B every 2 s) logging a counter |
| `audio_play_tone/` | Plays a 440 Hz sine wave through the ES8311 codec and speaker (audio step 1) |
| `audio_play_file/` | Plays a WAV file embedded in flash through the speaker (audio step 2) |
| `audio_record/` | Records 5 s from the on-board mic into RAM, then plays it back (audio step 3) |
| `audio_record_file/` | Records 10 s from the mic to a WAV file on the SD card, then plays it back (audio step 4) |
| `wifi_connect/` | Connects to Wi-Fi through the on-board ESP32-C6 and makes an HTTPS request |
| `wake_word/` | Continuously listens to the mic and detects the wake word "Hi,ESP" with esp-sr |
| `websocket_echo/` | Connects to Wi-Fi, opens a TLS WebSocket to an echo server, sends text/binary messages and logs the echoes |
| `realtime_api_text/` | Sends a text message to the OpenAI Realtime API over a WebSocket and logs the streamed text reply |
| `realtime_api_audio/` | Voice conversation with the OpenAI Realtime API: mic audio up, spoken reply through the speaker |
| `voice_assistant/` | The final assistant: wake word "Hi, ESP" + Realtime API conversation + echo cancellation (barge-in over the speaker) |
| `camera_capture/` | Brings up the SC2336 MIPI-CSI camera, captures one 1280x720 RGB565 frame and dumps a downscaled copy over serial (camera step 1) |
| `camera_jpeg/` | Captures a frame, downscales it with the PPA and encodes it with the hardware JPEG encoder at several sizes and qualities, saving the files to the SD card (camera step 2) |
| `realtime_api_image/` | Captures a camera picture, sends it to the OpenAI Realtime API with a question, and logs the text answer, timings and token usage (camera step 3) |
| `camera_voice_oneshot/` | Press the BOOT button, ask a spoken question about what the camera sees, and hear the answer (camera step 4) |
| `voice_assistant_vision/` | Say "Hi, ESP", then ask about what the camera sees; a fresh picture is taken with every question (camera step 5, with host unit tests) |
| `camera_tool_call/` | Say "Hi, ESP"; the model calls `camera__look` only when a question is about the view, and the timer tools when asked (camera step 6, with host unit tests) |

## 1. Set Up the Development Environment

### 1.1 Install Ubuntu packages

```bash
sudo apt update
sudo apt install -y git curl wget usbutils udev
```

### 1.2 Install ESP-IDF Installation Manager (EIM)

```bash
echo "deb [trusted=yes] https://dl.espressif.com/dl/eim/apt/ stable main" \
    | sudo tee /etc/apt/sources.list.d/espressif.list
sudo apt update
sudo apt install -y eim-cli
eim --version
```

### 1.3 Install ESP-IDF v6.1 for ESP32-P4

```bash
eim install -i v6.1 -t esp32p4
```

Depending on the EIM version, you may need the interactive wizard instead
(`eim wizard`). Select ESP-IDF version **v6.1** and target chip **ESP32-P4**.

EIM installs to:

| Component | Path |
|---|---|
| ESP-IDF | `~/.espressif/v6.1/esp-idf` |
| ESP-IDF tools | `~/.espressif/tools` |
| Python virtual environment | `~/.espressif/tools/python/v6.1/venv` |

Verify:

```bash
eim list
```

The output should show `v6.1 (selected)`.

### 1.4 Activate ESP-IDF

```bash
source ~/.espressif/tools/activate_idf_v6.1.sh
```

This sets `IDF_PATH`, adds the ESP-IDF tools to `PATH`, and activates the Python
virtual environment. It applies **only to the current terminal session**; run it
again in every new terminal. (Alternatively, use `eim shell v6.1`.)

### 1.5 Verify the environment

```bash
idf.py --version                  # ESP-IDF v6.1.0
which riscv32-esp-elf-gcc
riscv32-esp-elf-gcc --version
```

## 2. Build

```bash
cd hello_world
idf.py set-target esp32p4
idf.py build
```

A successful build confirms that ESP-IDF, the build system, and the toolchain work together.

## 3. Configure USB Serial Permissions

### 3.1 Connect the board

Connect the board to the host with a USB **data** cable. Use the USB port that
provides the ESP32-P4 USB Serial/JTAG interface (the board has several USB-C
connectors; check the board documentation if unsure).

### 3.2 Identify the serial device

```bash
lsusb
ls -l /dev/ttyACM* /dev/ttyUSB* 2>/dev/null
ls -l /dev/serial/by-id/
```

The board appears as `/dev/ttyACM<N>` or `/dev/ttyUSB<N>`, but the number is
**not fixed**: other USB devices (for example a monitor with a USB hub) can take
`ttyACM0`. Look for the entry named `Espressif_USB_JTAG_serial_debug_unit` in
`/dev/serial/by-id/` and use the `ttyACM<N>` it points to. You can also pass
that by-id path directly to `idf.py -p`, which does not change with plug order.

### 3.3 Add your user to the `dialout` group

```bash
sudo usermod -aG dialout "$USER"
```

Then **log out of the desktop session and log in again** (a new terminal alone
may not be enough). Verify:

```bash
groups          # should include dialout
id "$USER"
```

If `id` lists `dialout` but `groups` does not, the current login session has not
picked up the change yet. Log out completely, or reboot.

## 4. Flash and Monitor

With ESP-IDF activated (section 1.4) and the project built (section 2):

```bash
cd hello_world
idf.py -p /dev/ttyACM0 flash monitor
```

Replace `/dev/ttyACM0` with the device found in section 3.2. The examples below
use `/dev/ttyACM0` too; substitute your own port.

- `flash` writes the built application to the ESP32-P4.
- `monitor` opens the serial monitor.

Expected Hello World output:

```text
Hello world!

This is esp32p4 chip with 2 CPU core(s)
```

The example keeps running and prints periodically; this is expected.

To exit the monitor press `Ctrl + ]`. This does not stop the application on the
board; reset or power off the board to do that.

### 4.1 Run `basic_task`

`basic_task` creates two FreeRTOS tasks with `xTaskCreate`. Task A logs every
1 second and Task B every 2 seconds.

```bash
cd basic_task
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

Expected output (counters keep increasing):

```text
I (...) FREERTOS_TEST: Starting FreeRTOS test
I (...) FREERTOS_TEST: Both tasks have been created
I (...) FREERTOS_TEST: Task A running. Counter: 1
I (...) FREERTOS_TEST: Task B running. Counter: 1
I (...) FREERTOS_TEST: Task A running. Counter: 2
```

### 4.2 Run `audio_play_tone`

`audio_play_tone` plays a continuous 440 Hz sine wave through the on-board
ES8311 codec and speaker. It uses the `espressif/esp_codec_dev` component, which
the IDF component manager downloads on the first build (network required).

```bash
cd audio_play_tone
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

Expected: a steady tone from the speaker, and this log:

```text
I (...) AUDIO_TONE: Starting audio tone demo (440 Hz, 16000 Hz sample rate)
I (...) AUDIO_TONE: Playing tone
```

Pins (from the ESP-IDF `i2s_es8311` example): I2C SDA 7 / SCL 8, I2S MCLK 13 /
BCLK 12 / WS 10 / DOUT 9 / DIN 11, PA enable 53. Change `VOLUME` in
`main/audio_play_tone.c` if the tone is too loud or quiet. If there is no sound,
check that the speaker is connected to the board's speaker header.

### 4.3 Run `audio_play_file`

`audio_play_file` plays `main/sample.wav` (a C major scale, 16 kHz mono 16-bit
PCM) embedded in the firmware with `EMBED_FILES`. `main/wav.c` parses the WAV
header, and the codec is opened with the file's sample rate and channel count.
It plays the file, waits 2 s, and repeats.

```bash
cd audio_play_file
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

Expected log:

```text
I (...) AUDIO_FILE: sample.wav: 16000 Hz, 1 ch, 16-bit, 102400 bytes of PCM
I (...) AUDIO_FILE: Playing
I (...) AUDIO_FILE: Done
```

To play your own file, replace `main/sample.wav` with any uncompressed 16-bit
mono/stereo PCM WAV. Convert other files with, for example:

```bash
ffmpeg -i input.mp3 -ar 16000 -ac 1 -c:a pcm_s16le main/sample.wav
```

The embedded file lives in flash (the app partition is 1 MB by default), so keep
it small. `tools/make_wav.py` regenerates the default sample.

### 4.4 Run `audio_record`

`audio_record` records 5 s from the on-board microphone (16 kHz, mono, 16-bit)
into a RAM buffer, then plays the recording back through the speaker, and
repeats. The buffer is about 160 KB, so it fits in internal RAM; PSRAM is not
needed yet.

```bash
cd audio_record
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

Expected log (speak after "Recording..."):

```text
I (...) AUDIO_RECORD: Recording...
I (...) AUDIO_RECORD: Recorded 160000 bytes, peak amplitude 8000 / 32767
I (...) AUDIO_RECORD: Playing back...
I (...) AUDIO_RECORD: Done
```

The peak amplitude helps check the mic: a value near 0 in a quiet room is
normal, while a value that is always 0 means no signal is arriving, and a value
at 32767 means clipping. If you hear feedback or echo during playback, lower
`VOLUME` or move away from the speaker.

#### Tuning the microphone level

If your voice sounds too quiet, raise the **microphone input gain**
(`MIC_GAIN_DB` in `main/audio_record.c`, currently 42, the maximum) rather than the speaker
`VOLUME`.

- The ES8311 analog preamp works in 6 dB steps: 0, 6, 12, 18, 24, 30, 36 and
  42 dB. Values in between round down to the step below. Each step doubles the
  amplitude.
- Use the logged peak amplitude to tune it. For normal speech, aim for a peak of
  roughly 10000-25000. A peak of only a few thousand means there is room for
  more gain; 32767 means clipping, so go back one step.
- More gain also amplifies background noise. Speaking within 10-20 cm of the
  board helps more than a higher gain step does, and keep the speaker away from
  the mic.
- If 42 dB is still too quiet, apply software gain to the recorded buffer
  (multiply the samples and clamp to +/-32767, or normalize the peak). This also
  amplifies the noise floor.

### 4.5 Run `audio_record_file`

`audio_record_file` records 10 s from the on-board microphone (16 kHz, mono,
16-bit) to `/sdcard/rec.wav` on the SD card, then plays the file back through
the speaker. Unlike `audio_record` it does not keep the recording in RAM, so the
duration is limited by the card, not by memory.

Requirements:

- A **FAT32-formatted** microSD card inserted in the board's microSD slot
  before power-up.
- The SD slot uses SDMMC slot 0 in 4-bit mode, powered from the on-chip LDO
  channel 4 (settings from the ESP-IDF `sdmmc` example).

```bash
cd audio_record_file
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

Expected log (speak after "Recording"):

```text
I (...) AUDIO_REC_FILE: Recording 10 s to /sdcard/rec.wav ... speak now
I (...) AUDIO_REC_FILE: Saved 320000 bytes of PCM (10.0 s)
I (...) AUDIO_REC_FILE: Playing /sdcard/rec.wav
I (...) AUDIO_REC_FILE: Done. SD card unmounted, safe to remove. Reset the board to record again.
```

The program records once, then stops. Press **RESET** to record again; the file
is overwritten. To inspect the audio, remove the card after the "safe to remove"
message and play `rec.wav` on your PC.

A record task reads the codec and passes the audio through a stream buffer to
the main task, which writes it to the card. This keeps occasional slow SD writes
from overflowing the I2S receive buffer. If you see `Stream buffer full, audio
dropped`, the card is too slow; try another card.

The file is overwritten on every run, and the header is rewritten with the final
length when recording ends, so a reset in the middle of a recording leaves a
file with a zero-length header.

### 4.6 Run `wifi_connect`

`wifi_connect` connects to a Wi-Fi network and makes an HTTPS GET request to
`https://example.com/`, printing the status and the start of the body.

The ESP32-P4 has no Wi-Fi radio. On the ESP32-P4-Function-EV-Board, Wi-Fi comes
from the on-board **ESP32-C6**, which runs `esp_hosted` slave firmware and is
connected over SDIO. The `espressif/esp_wifi_remote` and `espressif/esp_hosted`
components (downloaded by the component manager on first build) expose the
normal `esp_wifi` API on top of that, so the code looks like a standard station
example.

**Credentials are not committed.** Copy the template and fill in your network:

```bash
cd wifi_connect
cp main/wifi_credentials.h.example main/wifi_credentials.h
# edit main/wifi_credentials.h and set WIFI_SSID and WIFI_PASSWORD
```

`main/wifi_credentials.h` is listed in `.gitignore`. The build stops with an
error if the file is missing.

```bash
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

Expected log:

```text
I (...) WIFI_CONNECT: Connecting to SSID "<your ssid>" ...
I (...) WIFI_CONNECT: Got IP: 192.168.x.x
I (...) WIFI_CONNECT: GET https://example.com/
<!doctype html> ...
I (...) WIFI_CONNECT: HTTPS status = 200, content length = ...
```

The Wi-Fi stack is large, so this project sets a 16 MB flash size and the
"single app, large" partition table (about 1.5 MB for the app) in
`sdkconfig.defaults`. With the default 1 MB partition the image barely fits.

The project accepts WPA and WPA2 networks. It does not handle captive portals,
WPA2-Enterprise, or networks that need a web login; use a plain PSK network or a
phone hotspot for testing.

### 4.7 Run `wake_word`

`wake_word` reads the on-board microphone continuously (16 kHz, mono) and runs
it through the **esp-sr** audio front end (noise suppression, VAD, AGC) and the
**WakeNet9** wake word engine. When it hears **"Hi, ESP"**, it logs a message.

```bash
cd wake_word
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

The first build downloads `espressif/esp-sr` (and `esp-dl`) through the
component manager. Flashing writes three things: the app, the partition table,
and the packed wake word model (`srmodels.bin`) into the `model` partition.

Expected log, then say "Hi, ESP" near the board:

```text
I (...) WAKE_WORD: Free heap: internal ..., PSRAM ...
I (...) WAKE_WORD: Feeding AFE: ... samples x 1 ch per chunk
I (...) WAKE_WORD: Listening for the wake word "wn9_hiesp" ...
I (...) WAKE_WORD: *** Wake word detected (#1) *** word index 1, volume -30.0 dBFS
```

How it is set up (`sdkconfig.defaults`, `partitions.csv`):

- esp-sr needs **PSRAM**, so `CONFIG_SPIRAM=y` is set.
- The models live in a dedicated 5 MB `model` partition, which needs a custom
  partition table and the 16 MB flash size. The esp-sr component packs the models
  chosen under `ESP Speech Recognition` in `menuconfig` (`CONFIG_SR_WN_*`) into
  `srmodels.bin` and flashes it to that partition automatically.
- A feed task reads the mic and feeds the AFE; a detect task fetches results and
  checks `wakeup_state`. They run on separate cores.
- The AFE input format is `"M"` (one mic channel, no playback reference), so
  echo cancellation is off. That is fine here because nothing is played. It will
  matter in the final assistant, which plays audio while listening (the format
  would become `"MR"`).

WakeNet ships with a fixed set of wake words ("Hi,ESP", "Hi,Lexin", "Alexa", and
others; run `idf.py menuconfig` and see `ESP Speech Recognition`). A custom wake
word requires a model trained by Espressif. Change `MIC_GAIN_DB` in
`main/wake_word.c` if detection is unreliable; the AFE has its own AGC, so the
mic gain mostly matters for very quiet speakers.

#### Flash partitions vs. PSRAM

Do not confuse the two memories. **Flash** is non-volatile storage (firmware,
model files, settings) and is divided into partitions by `partitions.csv`.
**PSRAM** is volatile RAM that the running program allocates from (the esp-sr
front end and model use it for working memory). It is one heap and is not
partitioned; the sizes below do not come out of it. At startup the program logs
`Free heap: internal ..., PSRAM ...`, which shows how much PSRAM is free once the
AFE is loaded.

`CONFIG_ESPTOOLPY_FLASHSIZE_16MB` tells the tools the size of the board's flash
chip. The default is 2 MB, which cannot hold the partitions below.

```text
Offset      Name      Size    Contents
0x000000    -         64 KB   bootloader and partition table (fixed by ESP-IDF)
0x009000    nvs       24 KB   non-volatile key/value storage
0x00f000    phy_init   4 KB   RF calibration data
0x010000    factory    3 MB   the app (this project uses about 1.1 MB)
0x310000    model      5 MB   srmodels.bin, the wake word model (about 290 KB)
0x810000    (unused)  ~8 MB   free flash, not allocated to anything
```

The partitions are deliberately larger than this project needs, to leave room
for the later steps:

- **app (3 MB):** the final assistant combines Wi-Fi, TLS/WebSocket, esp-sr and
  the codec. The `wifi_connect` image alone is about 1 MB, so step 10 will be
  much bigger than this project.
- **model (5 MB):** one wake word model is small, but a second wake word or a
  larger noise suppression or VAD model needs more space.
- **unused (~8 MB):** free. It could later hold a second app slot for OTA
  updates or a filesystem for audio or settings. Nothing is planned yet.

The `model` offset is not written in `partitions.csv` (it is left empty), so
ESP-IDF places it right after `factory`. The esp-sr component finds the
partition by its name `model`, packs `srmodels.bin`, and flashes it there with
`idf.py flash`. The partition table only takes effect after a full flash; run
`idf.py erase-flash` first if you change partition sizes on a board that already
has another layout.

### 4.8 Run `websocket_echo`

`websocket_echo` connects to Wi-Fi (as in `wifi_connect`), opens a **TLS
WebSocket** (`wss://echo.websocket.org`) with the `espressif/esp_websocket_client`
component, and sends a message every 3 s. Every 4th message is a binary frame;
the rest are text. It logs everything the server echoes back, plus the time since
the last send. This is the transport that the later Realtime API steps build on.

Credentials are set up the same way as `wifi_connect` (not committed):

```bash
cd websocket_echo
cp main/wifi_credentials.h.example main/wifi_credentials.h
# edit main/wifi_credentials.h and set WIFI_SSID and WIFI_PASSWORD
idf.py set-target esp32p4
idf.py -p /dev/ttyACM0 flash monitor
```

Expected log:

```text
I (...) WS_ECHO: Got IP: 192.168.x.x
I (...) WS_ECHO: WebSocket connected to wss://echo.websocket.org
I (...) WS_ECHO: <- text   (...): Request served by ...        <- greeting from the server
I (...) WS_ECHO: -> text   (25 bytes): hello from esp32-p4 #1
I (...) WS_ECHO: <- text   (25 bytes): hello from esp32-p4 #1  [~NN ms since last send]
...
I (...) WS_ECHO: -> binary (8 bytes)
I (...) WS_ECHO: <- binary (8 bytes)
```

Notes:

- The server's greeting (`Request served by ...`) arrives right after connecting,
  so its "ms since last send" value is meaningless.
- To test reconnection, turn off your Wi-Fi access point or block the server for a
  moment. The log shows `WebSocket disconnected`, and the client reconnects by
  itself (`reconnect_timeout_ms`) once the network is back.
- A ping is sent every 10 s to keep the connection alive.
- Only the first fragment of a received message is logged. That is fine for these
  tiny messages. The Realtime API sends larger JSON events, which will need
  fragment reassembly.
- To use another server, change `WS_URI` in `main/websocket_echo.c`. Any server
  that echoes frames works. For a `ws://` (no TLS) server the certificate bundle is
  not used.

### 4.9 Run `realtime_api_text`

`realtime_api_text` talks to the **OpenAI Realtime API** over a WebSocket using
text only (no audio yet). It connects to Wi-Fi, opens
`wss://api.openai.com/v1/realtime?model=<model>`, and walks through the protocol:

```text
server: session.created
client: session.update          (output_modalities: ["text"], short instructions)
server: session.updated
client: conversation.item.create (user message, content type "input_text")
client: response.create
server: response.output_text.delta ... (streamed reply)  ->  response.done
```

The reply text is printed as it streams in. Incoming events that arrive in
several WebSocket fragments are reassembled before being parsed (events over
48 KB are dropped). The WebSocket task only parses events and posts codes to a
queue; `app_main` does all the sending.

**Credentials are not built into the firmware.**

- **Wi-Fi** comes from the git-ignored `main/wifi_credentials.h` (copy the
  `.example`), as in `wifi_connect`.
- **The OpenAI API key** is read at run time from a read-only NVS partition
  named `creds` (see `partitions.csv`). `tools/provision.sh` writes it to a board
  *separately from the firmware*, so the same firmware binary can be flashed to
  every device and each device gets its own key. This is the same flow a
  production line would use.

```bash
cd realtime_api_text
cp main/wifi_credentials.h.example main/wifi_credentials.h      # edit it
idf.py set-target esp32p4
idf.py -p <port> flash                    # 1. flash the firmware (once)
read -rs OPENAI_API_KEY && export OPENAI_API_KEY    # 2. type the key, hidden
tools/provision.sh <port>                 #    write it to the "creds" partition
idf.py -p <port> monitor                  # 3. run
```

`<port>` is the serial device; prefer the `/dev/serial/by-id/...` path (section
3.2). `provision.sh` needs ESP-IDF activated and the firmware flashed first, since
it reads the partition table from the board. It takes the key from
`OPENAI_API_KEY` or a hidden prompt, never from an argument, so it does not land
in shell history or `ps` output. Its temporary files are in a private directory
and are deleted on exit.

**Changing a device's key does not need a rebuild or a reflash of the app.** Run
`tools/provision.sh <port>` again with another key and reset the board. To remove
the key: `tools/provision.sh <port> --erase`.

To check what a board holds without printing the key:

```bash
tools/provision.sh <port> --check
# Partition: "creds" found (offset and size: 0x190000 0x6000)
# Key:       stored (51 chars, ends with ...wxyz)
```

`--check` reads the partition table and the `creds` partition from the board and
prints only the key's length and last 4 characters. It exits with status 1 if the
partition is missing from the board (flash the firmware first) or holds no key.

At boot the log shows where the key came from and its last 4 characters (to tell
keys apart), for example
`API key loaded from "creds" partition (51 chars, ends with ...wxyz)`. The
full key is never logged. The firmware wipes its own copies of the key after
handing it to the WebSocket client.

*Optional development fallback:* if the partition has no key, the firmware uses
`OPENAI_API_KEY` from an optional git-ignored `main/openai_credentials.h` (copy
the `.example`). Without either, it stops with `No API key`.

**Security note.** The key is stored in plain text in flash, so anyone with
physical access to a board can read it. That is fine for a prototype. For
production, enable flash/NVS encryption (the eFuse settings are irreversible, so
try them on a spare board), and better, do not put the OpenAI key on devices at
all: give each device its own identity and have a backend you control issue
short-lived tokens.

Expected log:

```text
I (...) REALTIME_TEXT: Connecting to wss://api.openai.com/v1/realtime?model=...
I (...) REALTIME_TEXT: WebSocket connected
I (...) REALTIME_TEXT: <- session.created
I (...) REALTIME_TEXT: -> session.update (text output only)
I (...) REALTIME_TEXT: <- session.updated
I (...) REALTIME_TEXT: user says: Say hello to the ESP32-P4 board in one short sentence.
Hello, ESP32-P4! ...
I (...) REALTIME_TEXT: <- response.done (status: completed)
```

Notes:

- **Cost:** the Realtime API is billed per use. One short text exchange costs very
  little, and the program runs the exchange once per boot. The connection then
  stays open until you reset the board.
- **Model name:** `REALTIME_MODEL` in `main/realtime_api_text.c` was taken from the
  OpenAI docs and may change. If the server answers with an `error` event about
  the model, check the current model list and update the constant.
- The `OpenAI-Beta: realtime=v1` header is not sent; the current docs do not use it.
- **Extra root certificate.** `api.openai.com` sends a chain that ends with
  Google's `GTS Root R4` cross-signed by the legacy **GlobalSign Root CA** (R1).
  That legacy root is no longer in Mozilla's list, so it is missing from
  ESP-IDF's default certificate bundle, and ESP-IDF's check then fails with
  `esp-x509-crt-bundle: Failed to verify certificate` (OpenSSL and browsers do
  not care, because they stop at `GTS Root R4`). `certs/globalsign_root_ca_r1.pem`
  adds that root to the bundle (`CONFIG_MBEDTLS_CUSTOM_CERTIFICATE_BUNDLE` in
  `sdkconfig.defaults`). It is a public certificate, identified by its SHA-256
  fingerprint `EB:D4:10:40:...:1C:99`, and it **expires on 2028-01-28**, after
  which this workaround stops helping. OpenAI's CDN can also change its
  certificate authority at any time; if the error comes back, compare the chain
  with `openssl s_client -showcerts -connect api.openai.com:443`.
- Server events other than the ones handled are logged by name only.
- Sessions last at most 60 minutes.

### 4.10 Run `realtime_api_audio`

`realtime_api_audio` is a voice conversation with the OpenAI Realtime API: speak
to the board and it answers out loud.

```text
microphone -> 24 kHz PCM16 -> base64 -> input_audio_buffer.append   ---> OpenAI
speaker    <- 24 kHz PCM16 <- base64 <- response.output_audio.delta <--- OpenAI
```

There is no button: **server VAD** detects when you stop talking and the server
answers by itself. Both directions use 24 kHz mono 16-bit PCM, the API's native
format, so the codec is simply opened at 24 kHz and no resampling is needed.

Setup is the same as `realtime_api_text` (section 4.9): Wi-Fi from the
git-ignored `main/wifi_credentials.h`, and the API key from the `creds`
partition. The partition table is identical, so **a key you already provisioned
for `realtime_api_text` is found here too** (flashing the app does not touch the
`creds` partition).

```bash
cd realtime_api_audio
cp main/wifi_credentials.h.example main/wifi_credentials.h      # edit it (skip if it exists)
idf.py set-target esp32p4
idf.py -p <port> flash
tools/provision.sh <port> --check                               # is a key stored?
tools/provision.sh <port>                                       # if not, provision one
idf.py -p <port> monitor
```

Expected log: the model first says a short greeting (`SPEAK_GREETING`, which
also tests the speaker), then it listens:

```text
I (...) REALTIME_AUDIO: <- session.updated
I (...) REALTIME_AUDIO: Session ready. Streaming the microphone (limit 300 s).
I (...) REALTIME_AUDIO: Mic muted (reply in progress)
I (...) REALTIME_AUDIO: <- response.done (status: completed)
I (...) REALTIME_AUDIO: Playback finished
I (...) REALTIME_AUDIO: Listening...
I (...) REALTIME_AUDIO: <- speech started
I (...) REALTIME_AUDIO: <- speech stopped
I (...) REALTIME_AUDIO: <- response.created
```

The reply transcript is printed as it is spoken. Settings are `#define`s at the top
of `main/realtime_api_audio.c`:

| Setting | Default | Meaning |
|---|---|---|
| `SESSION_LIMIT_S` | 300 | Stops streaming and closes the connection after this long, to cap the bill |
| `HALF_DUPLEX` | 1 | Mute the mic while a reply plays (see below) |
| `MIC_HOLDOFF_MS` | 700 | Keep the mic muted this long after playback ends (room echo tail) |
| `SPEAK_GREETING` | 1 | The model greets you at the start |
| `USER_TRANSCRIPT` | 0 | Also log a transcript of what *you* said (extra cost, useful to debug what the model heard) |
| `MIC_GAIN_DB`, `SPEAKER_VOLUME` | 36, 60 | Mic gain (6 dB steps) and speaker volume |
| `VOICE`, `INSTRUCTIONS` | `marin`, short answers | Voice and system prompt |

**Echo and barge-in.** The board has no echo cancellation yet, so the mic would
hear the speaker and the model would talk to itself. In the default **half-duplex**
mode the board stops uploading audio while a reply is generated or played, and for
`MIC_HOLDOFF_MS` afterwards, so you cannot interrupt a reply. With **headphones**
you can set `HALF_DUPLEX` to 0: the server then cancels the reply when you start
talking (`interrupt_response`), the board drops the queued audio at once, and it
sends `conversation.item.truncate` with the amount actually played, so the model
knows what you heard. True barge-in over the speaker needs acoustic echo
cancellation, which the final voice assistant step will add together with the wake
word engine.

**Memory.** This project enables PSRAM (`CONFIG_SPIRAM_USE_MALLOC`). Reply audio
is buffered in a 20 s ring buffer in PSRAM, and audio events can be tens of
kilobytes of base64, so large allocations go to PSRAM automatically. Audio comes
in faster than real time, so a reply is often fully received a few seconds before
it finishes playing.

**Cost.** The Realtime API is billed per use, and audio costs much more than the
text of `realtime_api_text`. I could not confirm from the docs whether silence you
upload is billed, so treat the streaming time as billable: the 300 s limit exists
for that reason. Check the pricing page and your usage dashboard.

### 4.11 Run `voice_assistant`

`voice_assistant` combines everything: it waits for the wake word, talks with the
OpenAI Realtime API, and lets you interrupt a reply while the speaker is playing.

```text
idle:       mic -> AFE (AEC + wake word)            (nothing is uploaded)
"Hi, ESP":  beep, then AFE-cleaned mic -> 24 kHz -> input_audio_buffer.append -> OpenAI
            speaker <- 24 kHz <- response.output_audio.delta <- OpenAI
8 s of silence (or 180 s in total): back to idle
```

- **Echo cancellation.** The ES8311 can loop the DAC signal back into the right
  I2S slot, so the board records stereo `[mic, speaker reference]` and feeds both to
  the esp-sr AFE (`"MR"` format). The AFE removes the speaker sound from the mic
  signal, so the server VAD does not hear the assistant itself and you can barge in.
- **Barge-in.** When you speak during a reply the server cancels it
  (`interrupt_response`), the board flushes the playback buffer and sends
  `conversation.item.truncate` with what was actually played.
- **Connection.** The WebSocket session stays open while idle (no audio is sent, so
  no audio is billed as far as I know; sessions are limited to 60 minutes by the
  server and are not reconnected automatically).
- **Memory/flash.** Needs PSRAM. The partition table keeps `creds` at 0x190000 (so a
  key provisioned for the other Realtime projects works), the app in a 3 MB
  `factory` partition and the wake word model in a 5 MB `model` partition.

Setup is the same as in section 4.9 (Wi-Fi in `main/wifi_credentials.h`, API key in
the `creds` partition via `tools/provision.sh`):

```bash
cd voice_assistant
cp main/wifi_credentials.h.example main/wifi_credentials.h      # edit it (skip if it exists)
idf.py set-target esp32p4
idf.py -p <port> flash
tools/provision.sh <port> --check                               # is a key stored?
idf.py -p <port> monitor
```

Expected log:

```text
I (...) VOICE: Ready. Say "Hi, ESP" to start talking.
I (...) VOICE: *** Wake word detected: listening ***
I (...) VOICE: <- speech started
I (...) VOICE: <- speech stopped
I (...) VOICE: <- response.created
I (...) VOICE: AEC: mic 391, speaker reference 2775, after AEC 335  (-1.3 dB)
I (...) VOICE: <- speech started          <- you interrupt
I (...) VOICE: -> conversation.item.truncate
I (...) VOICE: Playback interrupted
I (...) VOICE: No activity for 8 s. Back to waiting for the wake word.
```

The `AEC:` line (once per second while the speaker plays) shows the RMS of the mic,
of the speaker reference and of the cleaned signal. A reference of 0 while the speaker
plays means the loopback does not work. On the test board the echo dropped by about
4-10 dB during replies and the residual stayed near the room noise (150-250 RMS).
Setting `AEC_SELFTEST` to 1 plays a 4 s noise burst at boot and prints the same
statistics, to tune the AEC in a quiet room.

Settings (`#define`s at the top of `main/voice_assistant.c`):

| Setting | Default | Meaning |
|---|---|---|
| `FULL_DUPLEX` | 1 | Barge-in with AEC. 0 = mute the mic during replies (`MIC_HOLDOFF_MS` afterwards) |
| `WAKE_BEEP` | 1 | Beep after the wake word (upload starts 300 ms later so the beep is not sent) |
| `IDLE_TIMEOUT_MS` | 8000 | Silence before returning to the wake word |
| `CONVERSATION_LIMIT_S` | 180 | Maximum length of one conversation |
| `AFE_USE_MODE` | `AFE_MODE_HIGH_PERF` | AEC quality/CPU trade-off (`AFE_MODE_LOW_COST` is lighter) |
| `AEC_SELFTEST`, `AEC_STATS` | 0, 1 | Boot-time echo test / the `AEC:` log line |
| `WIFI_LOG_PERIOD_S` | 30 | Log the Wi-Fi RSSI this often (and on every WebSocket connect/error/disconnect) to diagnose dropped connections |
| `MIC_GAIN_DB`, `SPEAKER_VOLUME` | 36, 90 | Mic gain (6 dB steps) and speaker volume |
| `VOICE`, `REALTIME_MODEL` | `marin`, `gpt-realtime-2.1` | Voice and model |

The speaker volume matters: a louder speaker gives more echo, and the AEC cannot
remove everything. If the assistant sometimes interrupts itself, lower
`SPEAKER_VOLUME`.

### 4.12 Run `camera_capture`

`camera_capture` is step 1 of the camera roadmap (issue #20). It brings up the
SC2336 MIPI-CSI camera that comes with the kit through the `esp_video` component
(V4L2 API), skips 10 frames so auto exposure and white balance can settle, captures
one 1280x720 RGB565 frame, logs its details and prints a 1-in-4 pixel copy
(320x180) as base64 over the serial console so you can look at it on a PC.

- **Camera.** SC2336 on the MIPI-CSI connector. The sensor is controlled over SCCB
  (I2C) on GPIO7 (SDA) and GPIO8 (SCL), the same bus as the ES8311 codec. No reset or
  power-down pin is used. These pins are the ones from the `esp_video` example for the
  Function-EV-Board V1.4 and V1.5; the code was tested on a V1.6 board (chip revision
  v3.2), where they also work.
- **ISP.** The ISP converts the raw sensor output to RGB565. The pipeline controller
  (`CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER=y`, set in `sdkconfig.defaults`)
  adds auto white balance and auto exposure; without it the picture is green and
  badly exposed.
- **Needs PSRAM.** The frame buffers (1.8 MB each) are in PSRAM.

```bash
cd camera_capture
idf.py set-target esp32p4
idf.py -p <port> flash monitor
```

Expected log:

```text
I (...) sc2336: Detected Camera sensor PID=0xcb3a
I (...) camera_capture: camera initialised
I (...) camera_capture: driver: MIPI-CSI, card: MIPI-CSI, bus: esp32p4:MIPI-CSI
I (...) camera_capture: format: 1280x720, fourcc 0x50424752, stride 0, image size 0
I (...) camera_capture: first frame after 42 ms
I (...) camera_capture: captured frame #10: 1843200 bytes (375 ms after stream on)
FRAME_BEGIN rgb565 320 180
...base64 lines...
FRAME_END
I (...) camera_capture: capture OK
```

The driver reports `stride 0` and `image size 0` after setting the format, so the
code uses `width * 2` as the stride. The serial dump takes about 14 s.

#### Viewing the captured frame

Save the monitor output to a file and convert the dump to an image (no third-party
packages needed). The result is a PPM file that most image viewers open:

```bash
idf.py -p <port> monitor | tee /tmp/monitor.log     # stop with Ctrl+] after "capture OK"
python3 -I tools/frame_to_ppm.py /tmp/monitor.log /tmp/frame.ppm
```

Run the script from the `camera_capture` directory. `idf.py monitor` needs a
terminal; if you cannot use it, any serial reader that saves the output to a file
works.

### 4.13 Run `camera_jpeg`

`camera_jpeg` is step 2 of the camera roadmap (issue #20). It captures one 1280x720
RGB565 frame from the SC2336 (same camera setup as `camera_capture`, with 30 warm-up
frames so auto exposure can settle), downscales it with the PPA, and encodes it with
the hardware JPEG encoder at 4 sizes x 3 qualities. It logs the size of each result
and saves every JPEG to the SD card, to find a size that keeps the upload to the
Realtime API (step 3) small.

- **Sizes.** The PPA scales in steps of 1/16 and the output is a multiple of 16 in both
  directions (the JPEG MCU size), cropping the source a little if needed: 1280x720,
  960x528, 640x352 and 320x176. Qualities are 60, 80 and 90, with YUV420 subsampling.
- **SD card.** Files are written to `/sdcard/cam_<width>x<height>_q<quality>.jpg`
  (FAT32 card, same slot setup as `audio_record_file`). Without a card the results
  are only logged. The card is unmounted at the end, so it is safe to remove after
  `Done`.
- **Serial dump.** The 640x352 q80 file is also printed as base64 between `JPEG_BEGIN`
  and `JPEG_END`, so you can check the output without a card reader.
- **Needs PSRAM.** The frame (1.8 MB), the scaled copy and the JPEG buffer (1 MB) are
  in PSRAM.

```bash
cd camera_jpeg
idf.py set-target esp32p4
idf.py -p <port> flash monitor
```

Result from the test board (`jpeg bytes` is the file size; base64 adds about 33%, which
is what goes into the API request):

```text
size      quality  jpeg bytes  base64 bytes  scale ms  encode ms
1280x720   60       33409       44548         35        9
1280x720   80       57633       76844         35        8
1280x720   90       106390      141856        35        8
960x528   60       19688       26252         25        5
960x528   80       33214       44288         25        4
960x528   90       59189       78920         25        4
640x352   60       9990        13320         17        2
640x352   80       16007       21344         17        2
640x352   90       28319       37760         17        2
320x176   60       3624        4832          12        1
320x176   80       5329        7108          12        0
320x176   90       8679        11572         12        0
```

The sizes depend on the scene (a detailed picture compresses worse). Scaling takes
12-35 ms and encoding under 10 ms, so the image preparation is small next to the
capture warm-up (about 1 s) and the network upload. 640x352 at q80 (about 21 KB of
base64) and 960x528 at q80 (about 44 KB) fit the 30-100 KB target in the issue.

#### Viewing a JPEG

Open the files from the SD card on a PC, or extract the serial dump. Save the monitor
output to a file and convert (no third-party packages needed; run it from the
`camera_jpeg` directory):

```bash
idf.py -p <port> monitor | tee /tmp/monitor.log     # stop with Ctrl+] after "Done"
python3 -I tools/jpeg_from_log.py /tmp/monitor.log /tmp/cam.jpg
```

### 4.14 Run `realtime_api_image`

`realtime_api_image` is step 3 of the camera roadmap (issue #20). It combines
`camera_jpeg` with `realtime_api_text`: it takes one picture with the SC2336, then asks
the Realtime API "What can you see in this picture?" and logs the **text** answer (no
audio yet). It is also the first check that the picture is good enough for the model.

```text
boot:    capture a frame -> PPA downscale -> hardware JPEG encode      (before Wi-Fi)
server:  session.created
client:  session.update           (output_modalities: ["text"])
server:  session.updated
client:  conversation.item.create (one user message: input_text + input_image)
client:  response.create
server:  response.output_text.delta ... -> response.done (with token usage)
```

- **Picture format.** The JPEG is sent as a base64 data URL in an `input_image` content
  part: `"image_url": "data:image/jpeg;base64,..."`. The whole request is one WebSocket
  text message of about 1.33 x the JPEG size, built in PSRAM.
- **Capture first.** The picture is taken at boot, before Wi-Fi and TLS start, and kept
  in PSRAM until the session is ready. Capturing at the start of the user's turn is the
  job of the next steps.
- **Large uploads.** The default lwIP TCP send buffer (5760 B) is smaller than the request
  and made WebSocket writes time out in `voice_assistant` (#14), so
  `sdkconfig.defaults` raises the send buffer and window to 32 KB. The log shows the
  upload size and time, and `FAILED` if the write did not finish.
- **Serial dump.** The JPEG that was sent is also printed as base64 between `JPEG_BEGIN`
  and `JPEG_END` (`DUMP_JPEG`), so you can compare it with the answer.
- **Credentials.** Same as `realtime_api_text` (section 4.9): Wi-Fi in
  `main/wifi_credentials.h`, the API key in the `creds` partition via
  `tools/provision.sh`. The partition layout keeps `creds` at the same offset, so a key
  already provisioned for one of the other Realtime projects is found here too. The app
  starts after `creds` (it does not fit in 1.5 MB).

```bash
cd realtime_api_image
cp main/wifi_credentials.h.example main/wifi_credentials.h      # edit it (skip if it exists)
idf.py set-target esp32p4
idf.py -p <port> flash
tools/provision.sh <port> --check                               # is a key stored?
idf.py -p <port> monitor
```

Expected log (960x528, q80):

```text
I (...) REALTIME_IMAGE: Picture: 960x528 JPEG q80, 67600 bytes (capture 1112 ms, scale + encode 21 ms)
I (...) REALTIME_IMAGE: WebSocket connected
I (...) REALTIME_IMAGE: user asks: What can you see in this picture? Answer in one or two short sentences.
I (...) REALTIME_IMAGE: -> conversation.item.create (90387 bytes, picture 67600 bytes JPEG)
I (...) REALTIME_IMAGE: upload done: 90387 of 90387 bytes in 76 ms
I (...) REALTIME_IMAGE: first text 1000 ms after the request was sent
I (...) REALTIME_IMAGE: <- full reply: I see a dense cluster of green leaves with a few small red berries ...
I (...) REALTIME_IMAGE: answer complete 1147 ms after the request was sent
I (...) REALTIME_IMAGE: usage: input 396 (image 323, text 73), output 63 tokens
```

Settings (`#define`s at the top of `main/realtime_api_image.c`):

| Setting | Default | Meaning |
|---|---|---|
| `IMAGE_SCALE_N` | 12 | PPA scale in 1/16 steps of 1280x720: 16 = 1280x720, 12 = 960x528, 8 = 640x352, 4 = 320x176 |
| `IMAGE_QUALITY` | 80 | JPEG quality (1-100) |
| `WARMUP_FRAMES` | 30 | Frames skipped before the capture so auto exposure / white balance settle |
| `USER_PROMPT` | "What can you see in this picture? ..." | The question |
| `DUMP_JPEG` | 1 | Print the sent JPEG over serial |
| `SEND_TIMEOUT_MS` | 15000 | WebSocket write timeout for the request |

#### Which resolution to send

The same scene (a leafy plant with a few small red berries, close to the camera), the
same question and quality 80, one run per size on the test board:

| Size | JPEG | Request | Upload | First text | Answer complete | Input tokens (image) |
|---|---|---|---|---|---|---|
| 640x352 | 37.5 KB | 50 KB | 87 ms | 787 ms | 1.04 s | 396 (323) |
| 960x528 | 67.6 KB | 90 KB | 76 ms | 1000 ms | 1.15 s | 396 (323) |
| 1280x720 | 107 KB | 143 KB | 112 ms | 985 ms | 1.42 s | 396 (323) |

- **The token count was identical** (323 image tokens), so the API appears to scale the
  picture itself, and a bigger picture did not cost more on the model side.
- **Upload was never the problem.** Even the 143 KB request went out in about 0.1 s
  without a write timeout.
- **Latency** grew by about 0.1 s (960x528) to 0.4 s (1280x720) compared with 640x352.
  This is one run per size, so part of that is normal variation.
- **The answers were equivalent**: all three named the green leaves and the small red
  berries. At 1280x720 the answer was a little less sure ("reddish berries or buds"). The
  frames differ slightly between runs, so do not read much into the wording.
- **Default: 960x528.** It keeps more detail than 640x352 for small objects, at the same
  token cost and only a little more latency, and 1280x720 showed no gain here.

This is a close-up scene, which is easy. It does not show whether small or distant
objects are lost at 640x352, which matters for "the object in front of the door"
questions. Compare the sizes again on such a scene before settling on a resolution.

#### Viewing the picture that was sent

```bash
idf.py -p <port> monitor | tee /tmp/monitor.log     # stop with Ctrl+] after "Done"
python3 -I tools/jpeg_from_log.py /tmp/monitor.log /tmp/sent.jpg
```

Run it from the `realtime_api_image` directory (no third-party packages needed).

Notes:

- **Cost:** the Realtime API is billed per use. The image costs about 323 input tokens
  here, and the program asks one question per boot. The connection then stays open until
  you reset the board.
- **Privacy:** the picture leaves the device and goes to OpenAI. It is taken once per
  boot and only on this explicit run, never continuously.
- **Model name:** `REALTIME_MODEL` (`gpt-realtime-2.1`) accepted image input in these
  tests. Model names change; check the OpenAI docs if the server rejects it.
- Incoming events over 48 KB are dropped (`MAX_EVENT_BYTES`), as in `realtime_api_text`.
  The server's `conversation.item.added/done` events for the image message did not hit
  that limit at any of the three sizes.

### 4.15 Run `camera_voice_oneshot`

`camera_voice_oneshot` is step 4 of the camera roadmap (issue #20). It joins the audio path
of `realtime_api_audio` (section 4.10) with the camera path of `realtime_api_image`
(section 4.14): **press the BOOT button, ask a question out loud about what the camera sees,
and hear the answer.** The wake word is not used here, so camera problems can be told apart
from wake word problems; `voice_assistant_vision` (step 5) will add it.

```text
BOOT pressed:  picture (SC2336) -> PPA downscale -> JPEG
               -> conversation.item.create (input_image, no text)
               -> beep ("go ahead")
               -> mic 24 kHz PCM16 -> input_audio_buffer.append   --->  OpenAI (server VAD)
               speaker <- 24 kHz PCM16 <- response.output_audio.delta <-  OpenAI
answer played: back to idle (nothing is uploaded); press the button again to ask again
```

- **Picture at the start of the turn.** The frame is taken when you press the button, so
  "What can you see now?" is about that moment. It is uploaded as its own user message
  before the microphone starts, so the server has it when it answers your question.
- **One turn per press.** The mic is uploaded only between the beep and the end of the
  answer, so nothing is streamed (or billed) while idle. The WebSocket session stays open
  between turns.
- **Turn states.** `IDLE -> CAPTURING -> LISTENING -> ANSWERING -> IDLE`. If you say nothing
  within `LISTEN_TIMEOUT_MS` (8 s) after the beep, the turn is dropped (the audio buffer is
  cleared on the server). A turn never lasts more than `TURN_LIMIT_S` (60 s).
- **Half duplex.** As in `realtime_api_audio`, there is no echo cancellation yet, so the mic
  is muted while the reply plays. You cannot interrupt a reply.
- **Shared I2C bus.** The camera's SCCB and the ES8311 codec both use GPIO7 (SDA) and GPIO8
  (SCL). The app creates the I2C bus once for the codec and hands the same handle to
  `esp_video` (`camera_init(i2c_bus)`); creating it twice on the same port would fail.
- **Button.** The BOOT button is GPIO35, active low, read with the internal pull-up and a
  30 ms debounce. Holding it while pressing RESET still enters download mode, as usual.
  GPIO35 is shared with Ethernet RMII on this chip, so it cannot be used as a button if you
  also enable Ethernet.
- **Memory/flash.** Needs PSRAM. The partition table is the one of `realtime_api_image`
  (`creds` at 0x190000, so a key provisioned for another Realtime project is found here too,
  and a 3 MB app partition).

Setup is the same as in sections 4.9 and 4.14 (Wi-Fi in `main/wifi_credentials.h`, API key in
the `creds` partition via `tools/provision.sh`):

```bash
cd camera_voice_oneshot
cp main/wifi_credentials.h.example main/wifi_credentials.h      # edit it (skip if it exists)
idf.py set-target esp32p4
idf.py -p <port> flash
tools/provision.sh <port> --check                               # is a key stored?
idf.py -p <port> monitor
```

Wait for `Session ready`, point the camera at something, press **BOOT**, wait for the beep
(about 1.5 s) and ask, for example, "What can you see now?".

Expected log of one turn (times are examples from the test board):

```text
I (...) CAMERA_VOICE: Session ready. Press the BOOT button, then ask about what the camera sees.
I (...) CAMERA_VOICE: Button pressed: taking a picture ...
I (...) CAMERA_VOICE: Picture: 960x528 JPEG q80, 63778 bytes (capture 1118 ms, scale + encode 21 ms)
I (...) CAMERA_VOICE: -> conversation.item.create (picture, 85188 bytes): upload done in 63 ms
I (...) CAMERA_VOICE: Picture is in the conversation 1243 ms after the button press
I (...) CAMERA_VOICE: Listening: ask about what the camera sees (up to 8 s to start)
I (...) CAMERA_VOICE: <- speech started
I (...) CAMERA_VOICE: <- speech stopped
I (...) CAMERA_VOICE: <- response.created
I (...) CAMERA_VOICE: Mic muted (reply in progress)
I (...) CAMERA_VOICE: first reply audio 922 ms after you stopped speaking
I can see a cluster of large green leaves, ...          <- transcript of the spoken reply
I (...) CAMERA_VOICE: <- response.done (status: completed)
I (...) CAMERA_VOICE: usage: input 451 (image 323, audio 18, text 110), output 256 tokens (includes earlier turns of this session)
I (...) CAMERA_VOICE: Playback finished
I (...) CAMERA_VOICE: Turn finished (answer played) after 15 s. Press the BOOT button to ask again.
```

The transcript text is printed as it streams, so it can appear in the middle of a log line.

**Where the time goes** (from the same turn, counted from the button press):

| Step | Time |
|---|---|
| Picture taken and uploaded | 1.2 s (1.1 s of it is the 30 warm-up frames for auto exposure) |
| Beep, then listening | about 1.5 s |
| You speak | about 1.5 s (here, after about 1.4 s of waiting) |
| First reply audio after you stop | 0.9 s |
| Whole answer played | 9 s of speech for two sentences |

So the answer starts about 5 s after the press, and most of that is the warm-up and you
starting to speak, not the network. The warm-up is the part that could be shortened
(`WARMUP_FRAMES`), for example by keeping the camera streaming between turns; that is not
done here.

Settings (`#define`s at the top of `main/camera_voice_oneshot.c`):

| Setting | Default | Meaning |
|---|---|---|
| `BUTTON_IO` | 35 | BOOT button, active low |
| `IMAGE_SCALE_N`, `IMAGE_QUALITY` | 12, 80 | Picture size (12/16 of 1280x720 = 960x528) and JPEG quality; see section 4.14 |
| `WARMUP_FRAMES` | 30 | Frames skipped before the capture so auto exposure / white balance settle |
| `LISTEN_TIMEOUT_MS` | 8000 | No speech after the beep: give up |
| `TURN_LIMIT_S` | 60 | Hard cap for one turn |
| `HALF_DUPLEX`, `MIC_HOLDOFF_MS` | 1, 700 | Mute the mic during the reply (no echo cancellation) and for a short time afterwards |
| `BEEP_MS` | 120 | Length of the "go ahead" tone |
| `DUMP_JPEG` | 0 | 1: print the sent JPEG over serial (takes about 10 s per picture, so the turn starts late) |
| `MIC_GAIN_DB`, `SPEAKER_VOLUME` | 36, 60 | Mic gain (6 dB steps) and speaker volume |
| `VOICE`, `REALTIME_MODEL` | `marin`, `gpt-realtime-2.1` | Voice and model |

Notes:

- **History grows.** Every press adds a picture and your question to the same session, so
  the input tokens grow with each turn (the `usage:` line shows the total, including earlier
  turns). Step 5 should decide whether to drop old pictures.
- **Reply length.** The instructions ask for one or two short sentences, and the reply in the
  test was two fairly long ones (about 9 s of speech). Tighten `INSTRUCTIONS` if you want
  shorter answers.
- **Privacy.** A picture is taken and uploaded only when you press the button.
- **What was tested.** One turn on the test board (v1.6): the picture, the spoken question,
  the spoken answer and the return to idle. Not tested: a second turn in the same session,
  the no-speech timeout and the 60 s limit, and a harder scene (a small or distant object).

### 4.16 Run `voice_assistant_vision`

`voice_assistant_vision` is step 5 of the camera roadmap (issue #20). It is `voice_assistant`
(section 4.11: wake word "Hi, ESP", echo cancellation, barge-in, follow-up questions without
repeating the wake word) plus the camera of `camera_voice_oneshot` (section 4.15):
**say "Hi, ESP", ask about what the camera sees, and hear the answer.** A fresh picture is
taken with **every question**, not once per wake word.

```text
"Hi, ESP":       beep, camera starts streaming (the newest frame is always at hand)
you ask:         mic 24 kHz PCM16 -> input_audio_buffer.append   --->  OpenAI (server VAD)
speech stopped:  newest frame -> PPA downscale -> JPEG (about 85 ms)
                 -> conversation.item.delete (previous picture)
                 -> conversation.item.create (new picture, id cam_N)
                 -> response.create                                 --->  OpenAI
answer:          speaker <- 24 kHz PCM16 <- response.output_audio.delta <-  OpenAI
no new question for 8 s: camera stops, back to waiting for "Hi, ESP"
```

- **Picture per question.** The server VAD runs with `create_response: false`; the app
  takes the picture when `speech_stopped` arrives and only then sends `response.create`. In
  the test log the picture was in the conversation 127-253 ms after the end of the question.
  If the capture fails, the answer is still requested, with instructions to say that no
  picture is available.
- **The picture is used only when the question is about the view.** A picture is uploaded
  with every question, but `INSTRUCTIONS` tell the model to use it only for questions such as
  "What is that?" or "What can you see?" and to ignore it, and not mention the camera, for
  others ("What's the weather in Tokyo?", "Let's practice Japanese"). The model decides, so
  a borderline question may go either way; edit `INSTRUCTIONS` to tune it. The picture is
  still captured and uploaded each time; not capturing at all unless needed needs a `look()`
  tool call (step 6).
  Tested on the board with view questions (answered from the picture) and unrelated ones
  (answered without mentioning the camera); borderline questions were not tried.
- **Only the latest picture is kept.** The previous picture item is deleted before the new
  one is uploaded, so the input tokens do not grow with every picture (323 image tokens per
  picture at 960x528, see section 4.14). Item ids are `cam_1`, `cam_2`, ... and are never
  reused.
- **Camera streams only during a conversation.** From the wake word until the idle timeout
  (`IDLE_TIMEOUT_MS`, 8 s) or `CONVERSATION_LIMIT_S` (180 s) a task keeps the newest frame, so
  the picture is a memory copy instead of a 1.1 s warm-up. Nothing is captured or uploaded
  while waiting for the wake word.
- **Shared I2C bus.** As in section 4.15, the codec and the camera share GPIO7/GPIO8; the app
  creates the bus once and hands it to `esp_video`.
- **Speaker volume.** `SPEAKER_VOLUME` is 70 (the `voice_assistant` value, 90, made the
  assistant interrupt itself with its own echo in the first test).
- **Needs** the same Wi-Fi, API key (`creds` partition, `tools/provision.sh`) and PSRAM as
  sections 4.9 and 4.11. The partition table is the one of `voice_assistant` (5 MB model
  partition).

```bash
cd voice_assistant_vision
cp main/wifi_credentials.h.example main/wifi_credentials.h      # edit it (skip if it exists)
idf.py set-target esp32p4
idf.py -p <port> flash
tools/provision.sh <port> --check                               # is a key stored?
idf.py -p <port> monitor
```

Wait for `Ready. Say "Hi, ESP" ...`, point the camera at something, say "Hi, ESP", wait for the
beep and ask "What can you see now?". Then, without the wake word, show something else and ask
again.

Expected log of two questions (excerpt from the test board):

```text
I (...) VISION: <- speech started
I (...) VISION: <- speech stopped
I (...) PICTURE: Picture: 960x528 JPEG q80, 48505 bytes (capture 54 ms, scale + encode 31 ms)
I (...) VISION: -> conversation.item.delete (previous picture) (53 bytes): sent in 2 ms
I (...) VISION: -> conversation.item.create (picture) (64837 bytes): sent in 120 ms
I (...) VISION: Picture is in the conversation 253 ms after the end of your question
I (...) VISION: -> response.create
I (...) VISION: <- response.created
I see a leafy plant with glossy green leaves ...        <- transcript of the spoken reply
I (...) VISION: <- response.done (status: completed)
I (...) VISION: usage: input 686 (image 323, audio 80, text 283), output 284 tokens
```

Settings (`#define`s at the top of `main/voice_assistant_vision.c`): `IMAGE_SCALE_N`,
`IMAGE_QUALITY` (12, 80, section 4.14), `CAMERA_WARMUP_MS` (1000: the first picture after the
wake word waits until the camera has run this long so auto exposure settles),
`IDLE_TIMEOUT_MS`, `CONVERSATION_LIMIT_S`, `WAKE_BEEP_MS`, `SPEAKER_VOLUME`, plus the
`voice_assistant` settings of section 4.11.

**Conversation history on the microSD card.** Put a FAT32 card in the board's slot before
boot. Every turn is saved so the conversation quality can be investigated later:

```text
/sdcard/vision/s0001/            one folder per boot (s0002, ... never overwrites)
    history.jsonl                one JSON line per turn
    t0001/frame.jpg              the exact picture that was uploaded with the question
    t0001/turn.json              the same line as in history.jsonl
```

```json
{"session":1,"turn":3,"time":"2026-12-18T10:30:45Z","dir":"t0003","question":"What is that?",
 "answer":"I see a leafy plant ...","status":"completed",
 "picture":{"file":"frame.jpg","item_id":"cam_3","bytes":64837,"ready_ms":253},
 "first_audio_ms":922,"usage":{"input":686,"image":323,"audio":80,"text":283,"output":284}}
```

- `status` is `completed`, `cancelled` (barge-in), `failed`, `disconnected` or `incomplete`;
  a cancelled reply keeps the part of the answer that was received.
- **Question text** comes from the server's input transcription (`TRANSCRIBE_MODEL`,
  `gpt-4o-mini-transcribe`, language auto-detected), which is billed separately per audio
  minute. It usually arrives after the answer starts, so a turn is written when both are
  in (or 8 s after the reply if the text never comes; `question` is then `null`). The audio
  of the question is not saved.
- **Time** is UTC from SNTP over Wi-Fi; `time` is `null` if the clock was not set.
- **No card, no problem.** If no usable card is found, a warning is logged and the
  assistant works as before. A card is never formatted.
- **Writes** go through a queue to a low-priority task, so a slow card does not disturb the
  audio. The card is SDMMC slot 0 (4-bit), powered from on-chip LDO channel 4; it is mounted
  before Wi-Fi starts because the Wi-Fi chip uses the other slot.
- **Privacy.** The pictures and the question text stay on the card; the card is not erased
  by the app, so delete old sessions yourself.
- **Host tests.** The recorder (`main/turn_record.c`: matching questions, replies and
  pictures, barge-in, the JSON and the paths) is pure C with 32 tests.

**Host unit tests.** The turn logic (`main/vision_turn.c`: wake/idle/limit handling, when to
take a picture, which picture to delete, when audio is buffered or sent) and the JSON builders
(`main/image_message.c`: base64, `conversation.item.create/delete`, `response.create`) are
pure C and have 46 GoogleTest tests (78 with the history recorder below) that run without a board (section 5):

```bash
voice_assistant_vision/test/run-tests.sh
```

Notes:

- **Log noise from the camera.** While the camera streams you may see
  `ISP_GAMMA: ... invalid argument: pts->pt[15].x` / `failed to set GAMMA`. The ISP pipeline
  controller picks a gamma curve from the sensor tuning file by scene brightness, and one
  entry of the SC2336 default file (the bright-scene one) is rejected by the ISP driver
  (segment widths must be powers of two). The previous curve stays in use; it is harmless and
  was left as is.
- **Interruptions.** A reply can still be cancelled by `speech started` (barge-in); in the
  test it was not clear whether that was the user or echo. With AEC the residual after
  cancellation was 130-340 (RMS) while the reply played.
- **USB resets while logging.** During testing the board several times re-enumerated or
  dropped into ROM download mode when a script was reading the serial port (the cause was not
  found; a script that toggled RTS to reset the board is the suspect). Pressing RESET gets
  back to normal mode.
- **What was tested.** On the test board (v1.6): wake word, a picture per question, picture
  swap between questions, answers about the current picture, no server `error` events. Not
  tested: the idle timeout and the 180 s limit on the final firmware, long conversations, and
  noisy rooms.

### 4.17 Run `camera_tool_call`

`camera_tool_call` is step 6 of the camera roadmap (issue #20). In `voice_assistant_vision`
(section 4.16) a picture is taken with every question and the instructions tell the model to
ignore it when it is not needed. Here the model **decides** instead: the camera and the timer
are declared as function tools in `session.update`, and a picture is taken and uploaded only
when the model calls the camera tool.

| Tool | What it does |
|---|---|
| `timer__set {duration_sec}` | Start (or restart) a countdown; an alarm rings when it ends (from `voice_timer`, section 4.11) |
| `timer__stop` | Cancel the timer or silence the alarm |
| `camera__look` | Take a new picture and add it to the conversation |

```text
"What can you see?"   -> response.done: function_call camera__look()
                         app: newest camera frame -> PPA -> JPEG (about 85 ms)
                              conversation.item.delete (previous picture)
                              conversation.item.create (picture, id cam_N)
                              conversation.item.create (function_call_output: "picture added")
                              response.create                      -> the model answers from the picture
"Weather in Tokyo?"   -> the model answers directly: no tool call, no picture
"Timer for 10 s"      -> timer__set {duration_sec: 10}
```

- **The skill layer** (`skill.c`, one `skill_t` per skill; each action becomes the tool
  `skill__action`) is the one of `voice_timer`. The camera is the skill `camera` with the
  action `look` (so the tool is `camera__look`, not `look`). `look_skill.c` only deals with
  the tool result; taking and uploading the picture is passed in as a function
  (`look_ops_t`), so it is tested on the host without a camera.
- **Only one picture is kept** in the conversation: the previous one is deleted before the
  new one is uploaded, as in section 4.16. A failed capture or upload is reported to the model
  in the tool result, which then says that it cannot see.
- **The model decides**, so a borderline question may go either way; the wording is in
  `INSTRUCTIONS` and in the tool description in `main/look_skill.c`.
- **Camera lifetime.** The camera streams from the wake word until the idle timeout so that
  `camera__look` returns a frame in milliseconds; nothing is uploaded unless the tool is
  called. Streaming from the wake word is a choice; starting the camera only on a tool call
  would add the 1 s auto exposure warm-up to the answer.
- **History on the microSD card**, same layout as section 4.16 (`/sdcard/vision/sNNNN/` with
  `history.jsonl` and one `tNNNN/turn.json` per turn), adapted to tool calls:

  ```text
  /sdcard/vision/s0001/history.jsonl     one JSON line per turn
  /sdcard/vision/s0001/t0003/turn.json   the same line
  /sdcard/vision/s0001/t0003/frame.jpg   only if camera__look ran in this turn
  ```

  ```json
  {"session":1,"turn":3,"time":"2026-12-20T10:30:45Z","dir":"t0003","question":"What can you see?",
   "answer":"A green plant on a desk.","status":"completed",
   "tools":[{"name":"camera__look","args":"{}","ok":true,"result":"{\"ok\":true,...}"}],
   "picture":{"ok":true,"file":"frame.jpg","item_id":"cam_2","bytes":51234,"ready_ms":412},
   "first_audio_ms":1350,"usage":{"input":1200,"image":323,"audio":80,"text":797,"output":150}}
  ```

  - **`tools`** lists every call of the turn with its arguments and result, so you can see
    whether the model called the right tool or skipped one (`[]` = no tool call). Arguments
    and results are cut at 256 / 384 bytes (`args_truncated` / `result_truncated`); a result
    that never arrived is `null`; at most 4 calls are kept (`tools_dropped` counts the rest).
  - **`picture`** is `null` unless `camera__look` ran; then `ok` says whether the picture was
    taken and uploaded, and `frame.jpg` exists only when it was.
  - **One turn, several responses.** A question that triggers a tool gives two responses
    (the function call, then the spoken answer after `function_call_output` and
    `response.create`). They are one turn: `answer` is the text of the last response, `usage`
    is summed over both and `status` is the one of the last. Timer alarms and the BOOT button
    are not turns.
  - **Question text, time, card handling and privacy** are as in section 4.16 (input
    transcription with `gpt-4o-mini-transcribe`, billed per audio minute; the question audio
    is not saved; no card = no history, nothing else changes). The card is mounted before
    Wi-Fi starts, and SNTP sets the time stamps.
  - The recorder (`turn_record.c`) and `sd_log.c` are copies of the ones in
    `voice_assistant_vision`, with the tool call support added to `turn_record.c`.
- **Setup** is the same as in sections 4.9 and 4.16 (Wi-Fi in `main/wifi_credentials.h`, API
  key with `tools/provision.sh`, a PSRAM board with the SC2336 camera). The BOOT button stops
  the alarm.

```bash
cd camera_tool_call
cp main/wifi_credentials.h.example main/wifi_credentials.h      # edit it (skip if it exists)
idf.py set-target esp32p4
idf.py -p <port> flash
tools/provision.sh <port> --check                               # is a key stored?
idf.py -p <port> monitor
```

Try: "Hi, ESP" then "What can you see?", then show something else and ask "What is that?",
then "What's the weather in Tokyo?" (no camera), then "Set a timer for ten seconds".
In the log, a view question shows `<- function_call camera__look({})`, a
`Picture cam_N is in the conversation` line and `camera__look -> ok`.

**Host unit tests** (73, `camera_tool_call/test/run-tests.sh`, section 5): the tool list
(three tools, names, empty schema for tools without arguments), dispatch and error cases, the
timer skill, and the camera skill with a fake camera (success, camera not running, failure,
no camera at all, every call takes a new picture), and the history recorder (46 tests, among
them a tool call then the answer, two tool calls, a failing tool, barge-in during a tool call,
no tool call, and truncation).

Notes:

- **What was tested.** On the test board (v1.6): view questions call the camera tool and are
  answered from the new picture, other questions do not, and the timer works. Not tested
  on the board: a long conversation, several tool calls in one response, a reply interrupted
  while a picture is being taken, and the SD card history (added later; see the checklist in
  issue #28).
- **Latency.** A view question now needs one more round trip (tool call, picture, answer)
  than in section 4.16. The cost is saved for questions that are not about the view.

## 5. Host Unit Tests (no board needed)

The hardware-independent logic of `voice_timer`, `voice_assistant_vision` and `camera_tool_call` has GoogleTest unit tests that run on a normal computer, with no ESP-IDF and no board. This works on Linux and on macOS (including Apple Silicon), so you can develop and check changes without being able to flash. CI runs the same tests on every pull request.

Run with Docker (from the repo root):

```bash
docker build -t voice-timer-tests voice_timer/test
docker run --rm -v "$(pwd)":/workspace voice-timer-tests
```

Or natively (needs `cmake` and a C/C++ compiler; on macOS: `xcode-select --install` and `brew install cmake`):

```bash
voice_timer/test/run-tests.sh
```

`voice_assistant_vision` is the same with `voice_assistant_vision/test` (image name `voice-assistant-vision-tests`), and `camera_tool_call` with `camera_tool_call/test` (image name `camera-tool-call-tests`).

See [`voice_timer/test/README.md`](voice_timer/test/README.md) for how the stubs and fakes work and how to add tests.

## Troubleshooting

**Boot crash after flashing (`Guru Meditation Error` in ROM,
`ets_run_flash_bootloader`)** – If flashing succeeds but the board panics in the
ROM right after the reset, the chip is probably in a bad state after the USB
reset. Unplug the USB cable, plug it back in, and run `idf.py monitor` again.

**Permission denied** – Check `groups` / `id "$USER"` and confirm `dialout` is
present in the current session (see section 3.3).

**`Failed to connect to ESP32-P4: No serial data received`** – esptool opened
the port but the chip did not answer. Check these in order:

1. **Wrong port.** The most common cause. If another USB device owns
   `/dev/ttyACM0`, the board is on a different number (e.g. `ttyACM1`). Run
   `ls -l /dev/serial/by-id/` and pick the `Espressif_USB_JTAG_serial_debug_unit`
   entry (see section 3.2).
2. **The running app is blocking the auto-reset.** If the firmware currently on
   the board uses the USB pins or reconfigures them, or is crashing in a loop,
   esptool's automatic reset into download mode can fail. Force download mode
   manually: hold **BOOT**, tap **RESET**, release **BOOT**, then immediately
   run `idf.py -p <port> flash`. Press **RESET** afterwards to start the app.
3. **Wrong USB connector.** Use the one for the USB Serial/JTAG interface, not
   the USB-OTG one.
4. **Port busy.** Close any running `idf.py monitor` or other serial program.
5. **Bad USB state, cable, or hub.** Unplug and replug, try another data cable,
   or plug into the host directly instead of through a hub. `lsusb | grep 303a`
   should list the board.

**Serial device not found**

- Confirm the board is powered on.
- Check the USB cable supports data transfer (not charge-only).
- Confirm the cable is in the correct USB port on the board.
- Run `lsusb` before and after connecting the board to see if it is detected.

**SD card: `SD mount failed`** – Check that a card is inserted, formatted as
FAT32 (not exFAT, which is the default for cards over 32 GB), and fully seated.
Power-cycle the board after inserting the card.

**Wi-Fi: retries until `Failed to connect`** – The log prints the disconnect
reason code. Check the SSID and password in `main/wifi_credentials.h`, that the
network is 2.4 GHz or 5 GHz PSK (not Enterprise or a captive portal), and that
the board is in range. If the log shows `esp_hosted` or SDIO timeouts instead,
the ESP32-C6 is not answering; power-cycle the board.

**Wake word: `No models found in the "model" partition`** – The model was not
flashed. Use `idf.py flash` (not only `app-flash`) so that `srmodels.bin` is
written to the `model` partition, and make sure `partitions.csv` is used
(`CONFIG_PARTITION_TABLE_CUSTOM=y`).

**Realtime API: `error` event or immediate disconnect** – A 401 or
`invalid_api_key` means the provisioned key is wrong or the account has no
credit; provision it again. An error mentioning the model means `REALTIME_MODEL` is no longer
valid; update it from the OpenAI docs. The error message and code are logged.

**Realtime API: `esp-x509-crt-bundle: Failed to verify certificate`** – The
server's certificate chain is not covered by the bundle. See the "Extra root
certificate" note in section 4.9. This is a TLS problem, not a Wi-Fi or API key
problem.

**Realtime API: `transport_poll_write(0)` / `esp_transport_write() returned 0`, then a reconnect** –
The WebSocket could not write for a while (the socket stayed "not writable"), so
the client dropped the session and reconnected after 3 s; the conversation context
is lost. It is not caused by a weak signal (the `Wi-Fi (error): RSSI ...` line
shows the signal strength at that moment). The cause: the ESP-IDF default TCP send
buffer and window are 5760 bytes, but one `input_audio_buffer.append` message is
about 6.4 KB, so every upload has to wait for ACKs and a short delay makes the
write time out. `voice_assistant` sets `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=32768`,
`CONFIG_LWIP_TCP_WND_DEFAULT=32768` and `CONFIG_LWIP_TCP_RECVMBOX_SIZE=16` in
`sdkconfig.defaults` (an existing `sdkconfig` keeps its old values: change them
there or delete it) and gives the upload `send_text` call a 5 s timeout. The same
defaults apply to `realtime_api_audio`; copy the settings if you see this error
there.

**Serial port busy** – Close any other terminal or application using the port
before running `idf.py monitor` again.

**Camera: the frame has a green cast and a blown-out strip** – The frame has a
green cast and a blown-out strip on the left, which looks like missing auto white
balance and exposure. Enable `CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER=y`
(it is already in `camera_capture/sdkconfig.defaults`), delete `sdkconfig`, run
`idf.py set-target esp32p4` and flash again. With it enabled the colours were
neutral. A still washed-out area next to a window is the scene (backlight), not a
bug; more warm-up frames let the auto exposure settle further.
