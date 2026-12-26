# Changelog

## 2.0.1

- The glow behind the picture at the top is smooth now. On an OLED it showed stripes.

## 2.0.0

First public release. Version 2 does not connect to version 1: update every computer.

- **Windows.** The same app for Windows 10 and 11, with the same connections.
- **Any number of computers.** Send each sound to one or several of them, and choose the output for every sound you receive. The old version knew exactly two.
- **About a tenth of the delay.** On a cable, *Fastest* takes about 4 ms where version 1 took 45 ms with its default setting and 38 ms with its shortest one. The new default, *Balanced*, takes 7 to 11 ms. How it was measured: docs/LATENCY.md.
- **No gaps when a packet is late.** The last few milliseconds are played once more, cut where the wave matches.
- **New window and menu bar panel.** The picture at the top shows what really goes where, with the real levels.
- **Pairing with six digits** instead of a secret text.
- Easy Network Mic works with much shorter blocks. Update the driver in Settings.
- Received sound can follow the default output. Pause stops everything and keeps your settings.
- English and German. Updates through Sparkle on the Mac.

## 1.1.0

- Easy Network Mic has no playback side any more, so screen sharing can't pick it up.

## 1.0.0

- Stereo sound between two Macs, in both directions.
