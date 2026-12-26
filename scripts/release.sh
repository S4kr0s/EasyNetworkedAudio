#!/bin/bash
# The Mac part of a release: signed, notarized zip and appcast.xml in build/release. See docs/RELEASING.md.
# --local skips notarization, to try everything else.
set -euo pipefail
cd "$(dirname "$0")/.."
local_only=${1:-}; : "${SIGN_ID:?Developer ID Application identity}" "${INSTALLER_ID:?Developer ID Installer identity}" "${SPARKLE_PUBLIC_KEY:?}" "${SPARKLE_PRIVATE_KEY:?}"
[ -z "$local_only" ] && : "${NOTARY_KEY_PATH:?}" "${NOTARY_KEY_ID:?}" "${NOTARY_ISSUER:?}"
[ "$(git rev-parse --is-shallow-repository)" = false ] || { echo "a shallow clone gives a wrong build number" >&2; exit 1; }
version=$(cat VERSION) app=build/EasyNetworkedAudio.app out=build/release url="https://github.com/S4kr0s/EasyNetworkedAudio/releases/download/v$(cat VERSION)/"
rm -rf "$out"; mkdir -p "$out"; zip="$out/EasyNetworkedAudio-$version-mac.zip"; work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
notarize() { # $1: what to staple, $2: what to submit
    [ -z "$local_only" ] || return 0; local key=(--key "$NOTARY_KEY_PATH" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER")
    xcrun notarytool submit "$2" "${key[@]}" --wait --output-format json | tee "$work/result.json"
    [ "$(plutil -extract status raw "$work/result.json")" = Accepted ] || { xcrun notarytool log "$(plutil -extract id raw "$work/result.json")" "${key[@]}" >&2; exit 1; }
    xcrun stapler staple "$1"
}
# The driver package first: it is opened on its own, so it carries its own ticket.
export SIGN_ID INSTALLER_ID SPARKLE_PUBLIC_KEY; scripts/mic-package.sh; mic="$work/EasyNetworkMic.pkg"; cp build/EasyNetworkMic.pkg "$mic"; notarize "$mic" "$mic"
MIC_PKG="$mic" ./build.sh
ditto -c -k --keepParent "$app" "$work/submit.zip"; notarize "$app" "$work/submit.zip"
ditto -c -k --keepParent "$app" "$zip"; ditto -x -k "$zip" "$work/check"; codesign --verify --deep --strict "$work/check/EasyNetworkedAudio.app"
packed="$work/check/EasyNetworkedAudio.app/Contents/Resources/EasyNetworkMic.pkg"; [[ "$(pkgutil --check-signature "$packed")" == *"Developer ID Installer"* ]]
if [ -z "$local_only" ]; then spctl -a -t exec -vv "$work/check/EasyNetworkedAudio.app"; spctl -a -t install -vv "$packed"; xcrun stapler validate "$packed"; fi
printf '%s' "$SPARKLE_PRIVATE_KEY" | "$(find .build/artifacts -path '*/bin/generate_appcast' -print -quit)" --ed-key-file - --download-url-prefix "$url" -o "$out/appcast.xml" "$out"
swift scripts/verify-appcast.swift "$out/appcast.xml" "$zip" "$SPARKLE_PUBLIC_KEY" "$url"
echo "Ready: $zip and $out/appcast.xml"
