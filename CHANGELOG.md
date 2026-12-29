# Changelog

## 2.1.2

- **Windows: no more dropouts on outputs that take sound unevenly,** such as Steam's virtual microphone. The app now notices that such an output needs more in hand. It takes a few seconds after the start.

## 2.1.1

- **The app says why a sound is slower.** When Windows or macOS 15 cannot hand over the sound without the wait, a line below it names the reason, for example *Slower because Discord plays on Headphones*. It shows on both computers, once both have this version.

## 2.1.0

- **System audio from Windows without the wait.** What the PC plays comes out on the other computer about 37 ms sooner, practically at the same time as on the PC itself. How: docs/LATENCY.md.
- **System audio from macOS 15 without the wait.** About 7 ms instead of 57 ms. It needs the new driver: Settings → Virtual microphone → Update. While you send system audio, macOS shows *EasyNetworkedAudio* as the output. Volume and mute keep working, and your own output is back when you stop.
- Both need the whole system audio. Single apps still take about 50 ms there. The app takes the old way by itself wherever the new one is not possible, for example when sound plays on two outputs at once.
- **Sound stays on the cable.** With cable and Wi-Fi connected at the same time, a few late packets on a busy computer could move the sound to Wi-Fi, where it stuttered. Wi-Fi is now only used when the cable is gone.
- Windows plays received sound about 8 ms sooner on outputs that only work in 10 ms blocks, such as many from Realtek.

## 2.0.2

- **No more clicks in stereo music when a packet is late.** The place to repeat is now searched for left and right separately. Before, a sound that is stronger on one side and reversed on the other could click.
- **Playback speed stays right after a network hiccup.** *Balanced* and *Steady* took a hiccup for a difference between the two clocks and then played up to 0.008 % too fast or too slow for a while.
- Outputs with very large blocks no longer need needless repairs, mostly on Windows with *Steady*. Unusual pairs such as 192 kHz to 8 kHz play without gaps.
- Windows: the settings, which hold the pairing keys, are closed to other users even when their folder was already there. An app that ran as administrator leaves the list when it ends.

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
