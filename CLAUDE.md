# EasyNetworkedAudio

Sends sound between computers with very little delay. A shared C++ engine, a Mac app (macOS 15+, Apple Silicon) and a Windows app (10 22H2 and 11, x64).

- `packages/core`: pairing, encryption, links to several computers, playout. No platform audio, no UI. API: `include/ena.h`.
- `app`: the Mac app (`app/CLAUDE.md`). `app/Windows`: the Windows app (its README). `plugin`: Easy Network Mic (`plugin/CLAUDE.md`).
- Both apps share the wire format, `settings.json` and the state text they exchange (`PeerState` in `app/Core/Settings.swift`). Change them on both sides together. Texts and layout are the same too.
- Check: `scripts/check.sh` (all), `scripts/core-tests.sh [name]` (engine in a simulated network, seconds), `etest run easynetworkedaudio.unit --on macbook --wait`.
- Delay is the point of this app. Touching the audio path means measuring before and after, from outside: `docs/LATENCY.md`. The app's own readout is not proof.
- `--pictures <folder>` draws every window with demo data, dark and light, without opening one. `--profile <name>` runs a second copy with its own settings.
- Version 2 does not talk to version 1. Keys and `settings.json` stay outside git.
