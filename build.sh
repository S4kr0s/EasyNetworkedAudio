#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
swift build -c release
name=EasyNetworkedAudio app="build/$name.app"
rm -rf "$app"; mkdir -p "$app/Contents"/{MacOS,Resources}
cp -R app/Resources/AppIcon.icns app/Resources/*.lproj "$app/Contents/Resources/"
cp "$(swift build -c release --show-bin-path)/$name" "$app/Contents/MacOS/"
cp app/Resources/Info.plist "$app/Contents/"
plutil -replace CFBundleShortVersionString -string "$(cat VERSION)" "$app/Contents/Info.plist"
plutil -replace CFBundleVersion -string "$(git rev-list --count HEAD 2>/dev/null || echo 1)" "$app/Contents/Info.plist"
if [ -n "${SPARKLE_PUBLIC_KEY:-}" ]; then plutil -replace SUPublicEDKey -string "$SPARKLE_PUBLIC_KEY" "$app/Contents/Info.plist"; fi # without a key there are no updates
if [ -n "${MIC_PKG:-}" ]; then
    pkgutil --check-signature "$MIC_PKG" >/dev/null; inspect=$(mktemp -d); trap 'rm -rf "$inspect"' EXIT; pkgutil --expand "$MIC_PKG" "$inspect/pkg"
    expected=$(plutil -extract CFBundleVersion raw plugin/Info.plist); actual=$(xmllint --xpath 'string(/pkg-info/bundle[@id="de.sakros.EasyNetworkMic.driver"]/@CFBundleVersion)' "$inspect/pkg/PackageInfo")
    [ "$actual" = "$expected" ] || { echo "MIC_PKG must contain Easy Network Mic driver build $expected. Unset MIC_PKG to rebuild it." >&2; exit 1; }
    make -C plugin test -j4
else scripts/mic-package.sh; MIC_PKG=build/EasyNetworkMic.pkg; fi
cp "$MIC_PKG" "$app/Contents/Resources/EasyNetworkMic.pkg"; cp .build/mic/libASPL/LICENSE* "$app/Contents/Resources/"
cp LICENSE THIRD_PARTY_NOTICES.md "$app/Contents/Resources/"
cp .build/checkouts/EasyKit/LICENSE "$app/Contents/Resources/EasyKit-LICENSE"
cp packages/core/vendor/monocypher/LICENCE.md "$app/Contents/Resources/Monocypher-LICENCE.md"
.build/checkouts/EasyKit/Scripts/embed-sparkle.sh "$app" --sign "${SIGN_ID:--}" ${SIGN_ID:+--timestamp}
codesign -f --options runtime ${SIGN_ID:+--timestamp} --entitlements app/Resources/Audio.entitlements --sign "${SIGN_ID:--}" "$app"
codesign --verify --deep --strict "$app"
