#!/bin/sh
# Export only committed receiver, example, CLI and test sources. No SDK, GUIs or Git history.
set -eu
cd "$(dirname "$0")/.."
out=${1:-dist/FastOTA-ESP-IDF.zip}
mkdir -p "$(dirname "$out")"
git archive --format=zip --prefix=FastOTA/ -o "$out" HEAD -- \
    AGENTS.md README.ai.md LICENSE NOTICE.md firmware examples/application examples/conditions \
    tests bench/airtime.py docs/protocol.md docs/conditions.md docs/signed-entry.md \
    tools/build_firmware.py tools/compress.py tools/pack.py tools/package_firmware.py \
    tools/signed_update.py tools/verify_firmware.py \
    clients/desktop/requirements.txt clients/desktop/licenses \
    clients/desktop/fastota/__init__.py clients/desktop/fastota/__main__.py \
    clients/desktop/fastota/cli.py clients/desktop/fastota/engine.py clients/desktop/fastota/image.py \
    clients/desktop/fastota/sim.py clients/desktop/fastota/transport.py \
    clients/android/app/src/main/assets/xz-java-COPYING.txt
