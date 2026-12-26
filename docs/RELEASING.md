# Releasing

1. Set `VERSION` and add a `## x.y.z` section to `CHANGELOG.md`. Raise `CFBundleVersion` in `plugin/Info.plist` if the driver changed. Merge to main.
2. Run `scripts/check.sh`. Look at every window in both languages and looks: `EasyNetworkedAudio --pictures <folder>` draws them without opening one.
3. Tag the merge commit `vx.y.z` and push the tag. `.github/workflows/release.yml` builds the Mac and the Windows app and publishes both in one GitHub Release. It becomes "latest", where both apps look for updates.

The build number is the commit count, so a release needs the full history.

## Secrets and variables

They belong in the `release` environment, which only `v*` tags may use.

| Name | Kind | What |
|---|---|---|
| `APPLE_CERTIFICATE` | secret | base64 `.p12` with **both** the Developer ID Application and the Developer ID Installer certificate |
| `APPLE_CERTIFICATE_PASSWORD` | secret | its password |
| `APPLE_SIGNING_IDENTITY` | secret | `Developer ID Application: Name (TEAMID)` |
| `APPLE_INSTALLER_IDENTITY` | secret | `Developer ID Installer: Name (TEAMID)`, for the driver package inside the app |
| `APPLE_API_KEY`, `APPLE_API_ISSUER`, `APPLE_API_KEY_P8` | secrets | App Store Connect API key for notarization |
| `SPARKLE_PRIVATE_KEY` | secret | the key that signs Mac updates. This app has its own, in the keychain as `de.sakros.EasyNetworkedAudio` |
| `SPARKLE_PUBLIC_KEY` | variable | its public half. It can't change once an app has shipped. |

`scripts/release.sh --local` does the Mac part on this computer without notarization.
