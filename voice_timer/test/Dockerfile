# Environment for the voice_timer host unit tests (voice_timer/test).
# ubuntu:24.04 is multi-arch, so on an Apple Silicon Mac this builds and runs natively
# as linux/arm64 (no emulation); on GitHub Actions it is linux/amd64.
#
# Build (from the repo root):
#   docker build -t voice-timer-tests voice_timer/test
# Run (bind-mount the repo so local edits are picked up without rebuilding the image):
#   docker run --rm -v "$(pwd)":/workspace voice-timer-tests
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace

# The build dir lives outside the bind mount so host and container builds never clash.
ENV BUILD_DIR=/tmp/voice_timer_build

CMD ["bash", "voice_timer/test/run-tests.sh"]
