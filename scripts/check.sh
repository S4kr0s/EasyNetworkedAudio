#!/bin/bash
# Everything that must hold before a merge: texts, engine, mic driver, app logic, and a complete build.
set -euo pipefail
cd "$(dirname "$0")/.."
plutil -lint app/Resources/Info.plist plugin/Info.plist app/Resources/*.lproj/*.strings
scripts/texts.py
scripts/core-tests.sh
make -C plugin -j4 test
ENA_TEST_DRIVER="$PWD/.build/mic/EasyNetworkMic.driver/Contents/MacOS/EasyNetworkMic" swift test
./build.sh
