![EasyNetworkedAudio](docs/images/banner.jpg)

# EasyNetworkedAudio

Send sound between your computers over your own network, in both directions, with about 4 ms of delay on a cable.

You have two or three computers on one desk, one good pair of headphones and one good microphone. EasyNetworkedAudio
connects them: hear the gaming PC on the headphones that are plugged into your Mac, use the microphone from one
computer in a call on another, and send each sound wherever you want it.

![The main window with two computers, one sound going out and a microphone coming in](docs/images/1-window.jpg)

## Features

- **Any number of computers, any direction.** Each sound you send can go to one computer or to several. Each sound you
  receive gets its own output and volume.
- **Send what you like:** everything this computer plays, a single app, or two channels of an audio interface or
  microphone.
- **Very low delay.** Three settings: *Fastest* for a cable, *Balanced* for most networks, *Steady* for weak Wi-Fi. The
  window shows the delay you really get. [How it was measured](docs/LATENCY.md).
- **A real microphone on the other side.** On a Mac, the optional *Easy Network Mic* makes a received sound available as
  an input in every app. On Windows, a virtual cable such as VB-CABLE does the same.
- **Pairing with six digits.** Pick the other computer, compare the number on both screens, done. Everything is
  encrypted, nothing goes through a server.
- **In the menu bar or tray:** what is playing, mute, volume and pause, without opening the window.
- **No quality loss.** Sound travels as uncompressed 32-bit audio.

![The menu bar panel with three computers](docs/images/2-panel.jpg)

![The Windows app with three computers](docs/images/3-windows.jpg)
*The Windows app has the same layout and the same words.*

![Two computers show the same six digits](docs/images/4-pairing.jpg)
*Pairing: compare six digits on both screens.*

![Settings with the paired computers and the three choices for the delay](docs/images/5-settings.jpg)
*Settings: your computers, the delay, and the virtual microphone.*

## Download & install

Get the latest version from [Releases](https://github.com/S4kr0s/EasyNetworkedAudio/releases/latest). Every computer
needs version 2.

**Mac:** unzip it, move **EasyNetworkedAudio.app** to `/Applications` and open it. It is signed and notarized.

**Windows:** run the setup. It is not signed with a paid certificate, so SmartScreen may ask: *More info → Run anyway*.

Then:

1. Open the app on both computers and click **Add a computer** on one of them. Pick the other one, or type its address.
2. Both screens show six digits. If they are the same, confirm on both.
3. Under **Send**, pick a sound and where it should go. It appears under **Receive** on the other computer.

macOS asks for up to three permissions, each only when it is needed: *Local Network* to find your other computers,
*System Audio Recording* to send what the Mac plays, and *Microphone* to send an input. Windows asks once whether other
computers may reach the app: allow it.

### Use a received sound as a microphone

**Mac:** Settings → *Virtual microphone* → Install… macOS asks for an administrator password and restarts its audio
service for a moment. Then choose *Easy Network Mic* as the output of the received sound, and as the microphone in
Discord, Zoom, OBS and so on.

**Windows:** install a virtual cable such as [VB-CABLE](https://vb-audio.com/Cable/), choose *CABLE Input* as the output
of the received sound and *CABLE Output* as the microphone in the other app.

### Requirements

- macOS 15 Sequoia or later on Apple Silicon, or Windows 10 (22H2) or 11 on x64
- Computers in the same network. About 7 Mbit/s for each sound and target. A cable is best.
- English and German

## Which delay setting?

| Setting | Delay on a cable | Good for |
| --- | --- | --- |
| Fastest | 3 to 6 ms | A cable |
| Balanced | 7 to 11 ms | The default. Most networks |
| Steady | about 32 ms | Wi-Fi with interruptions |

Those are measured times from the moment one Mac plays a sound to the moment it comes out on the other, both on
macOS 27. None of the three had a gap in our tests, even on a very busy Mac. macOS 15 holds back captured *system
audio* for longer: in our virtual machine that added about 50 ms.
Microphones and interfaces are not affected. Windows needs about 35 ms more to capture system audio.
See [docs/LATENCY.md](docs/LATENCY.md).

## Privacy

No accounts, no analytics, no telemetry. Sound goes straight from one of your computers to the other, encrypted, and is
never written to disk. The only server the app contacts is GitHub, to look for updates, and you can turn that off.

While **Let new computers find this one** is on, computers in your network can see this computer's name. They can't send or
hear anything until you accept them.

## FAQ

### The other computer doesn't appear.

Check that both are in the same network, that *Let new computers find this one* is on there, and on a Mac that *System
Settings → Privacy & Security → Local Network* allows EasyNetworkedAudio. On Windows, click *Allow…* if the window
mentions the firewall. Guest Wi-Fi often keeps computers apart. You can always type the address instead; the app uses UDP
port 47372.

### How do I hear a sound only on the other computer?

On a Mac, open the menu next to the sound under *Send* and switch off *Also play on this computer*. Windows has no way to
do that for one app: an app that is muted there is sent as silence. Mute the whole PC instead, its sound is still sent.

### I run the same program twice on Windows and hear only one of them.

If you send a single app that is open twice, only one of the two is sent: the one that is playing. Send *System audio*
instead. Several windows of one browser are fine.

### I hear an echo or feedback.

You are probably sending system audio to a computer that sends its own system audio back. Send single apps instead.
Sound that EasyNetworkedAudio itself plays is never sent again by the same computer.

### There are short gaps.

Use *Balanced* or *Steady*, or a cable. Gaps come from Wi-Fi interruptions or from a computer that is too busy.

### Does version 2 talk to version 1?

No. Update both computers; they need to be paired again only if they were never connected before.

### How do I remove Easy Network Mic?

Delete `/Library/Audio/Plug-Ins/HAL/EasyNetworkMic.driver` as an administrator and restart the Mac.

## Build from source

**Mac** (Xcode 26 or later):

```sh
./build.sh                 # builds build/EasyNetworkedAudio.app
scripts/check.sh           # everything: texts, engine, driver, app, build
```

**Windows:** see [app/Windows/README.md](app/Windows/README.md).

Both apps share one engine in C++ ([packages/core](packages/core)): pairing, encryption, and the playback that follows
the other computer's clock. Around it there is a Swift app with Core Audio, a WinUI app with WASAPI, and the
[microphone driver](plugin) for the Mac.

## Contributing

Bug reports, ideas and pull requests are welcome. Open an
[issue](https://github.com/S4kr0s/EasyNetworkedAudio/issues) or read [CONTRIBUTING.md](CONTRIBUTING.md) first. For
security issues see [SECURITY.md](SECURITY.md).

## Credits & license

Made by **Sakros** ([sakros.de](https://sakros.de)).
Built with [EasyKit](https://github.com/S4kr0s/EasyKit), [Monocypher](https://monocypher.org),
[libASPL](https://github.com/gavv/libASPL) and [Sparkle](https://sparkle-project.org); see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Licensed under the [GNU General Public License v3.0](LICENSE), with an
[additional permission](LICENSE-EXCEPTION.md) for the Microsoft components in the Windows app.

---

Part of the **Easy apps** by Sakros:
[EasyMove](https://github.com/S4kr0s/EasyMove) · [EasyVolume](https://github.com/S4kr0s/EasyVolume) · [EasyDisplaySwitcher](https://github.com/S4kr0s/EasyDisplaySwitcher) · [EasyVirtualAudio](https://github.com/S4kr0s/EasyVirtualAudio) · [EasyNetworkedAudio](https://github.com/S4kr0s/EasyNetworkedAudio) · [EasyMacDSP](https://github.com/S4kr0s/EasyMacDSP) · [EasyUnquarantine](https://github.com/S4kr0s/EasyUnquarantine) · [EasyLauncher](https://github.com/S4kr0s/EasyLauncher) · [EasyKit](https://github.com/S4kr0s/EasyKit)
