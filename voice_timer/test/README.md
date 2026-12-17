# voice_timer host unit tests

GoogleTest tests for the firmware logic that doesn't need hardware (`resample.c`,
`skill.c`, `timer_skill.c`). They run on a normal computer: no ESP-IDF, no board.
The firmware sources are compiled unmodified; ESP-IDF pieces are replaced by:

- `stubs/` - headers shadowing `esp_err.h`, `esp_log.h`, `esp_timer.h`
- `fakes/` - a fake clock for `esp_timer` and a recording fake for `alarm.c`

## Run

Docker (Linux, or macOS incl. Apple Silicon; run from the repo root):

```bash
docker build -t voice-timer-tests voice_timer/test
docker run --rm -v "$(pwd)":/workspace voice-timer-tests
```

Native (needs `cmake` and a C/C++ compiler; on macOS: `xcode-select --install`, `brew install cmake`):

```bash
voice_timer/test/run-tests.sh
```

The first run downloads GoogleTest and cJSON. CI runs the Docker flow
(`.github/workflows/unit-tests.yml`).

## Adding tests

Add a `test_*.cpp`, list it (and any new firmware `.c` under test) in `CMakeLists.txt`.
If the code uses another ESP-IDF API, add a stub header and a fake. Code that creates
FreeRTOS tasks or touches GPIO (`alarm.c`, `voice_timer.c`) needs its logic split out
from that glue before it can be tested this way.
