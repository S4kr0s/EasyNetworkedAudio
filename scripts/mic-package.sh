#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
make -C plugin -j6 test
stage=$(mktemp -d); trap 'rm -rf "$stage"' EXIT; mkdir -p "$stage"/{payload,scripts} build
driver="$stage/payload/EasyNetworkMic.driver"; ditto --noextattr .build/mic/EasyNetworkMic.driver "$driver"
codesign --force --options runtime ${SIGN_ID:+--timestamp} --sign "${SIGN_ID:--}" "$driver"; codesign --verify --strict "$driver"
printf '#!/bin/sh\n/usr/bin/killall coreaudiod || true\nexit 0\n' >"$stage/scripts/postinstall"; chmod +x "$stage/scripts/postinstall"
opts=(); [ -n "${INSTALLER_ID:-}" ] && opts=(--sign "$INSTALLER_ID")
pkgbuild ${opts[@]+"${opts[@]}"} --root "$stage/payload" --scripts "$stage/scripts" --ownership recommended --install-location /Library/Audio/Plug-Ins/HAL --identifier de.sakros.EasyNetworkMic.pkg --version "$(cat VERSION)" build/EasyNetworkMic.pkg
