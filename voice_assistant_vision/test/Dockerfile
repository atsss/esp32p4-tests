# Environment for the voice_assistant_vision host unit tests (voice_assistant_vision/test).
# ubuntu:24.04 is multi-arch, so on an Apple Silicon Mac this builds and runs natively
# as linux/arm64 (no emulation); on GitHub Actions it is linux/amd64.
#
# Build (from the repo root):
#   docker build -t voice-assistant-vision-tests voice_assistant_vision/test
# Run (bind-mount the repo so local edits are picked up without rebuilding the image):
#   docker run --rm -v "$(pwd)":/workspace voice-assistant-vision-tests
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace

# The build dir lives outside the bind mount so host and container builds never clash.
ENV BUILD_DIR=/tmp/voice_assistant_vision_build

CMD ["bash", "voice_assistant_vision/test/run-tests.sh"]
