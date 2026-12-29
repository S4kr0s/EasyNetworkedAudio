# How the delay was measured

The app shows its own estimate, but that is not proof. So we measured from outside, with a second program that shares
no code with the audio path ([app/Core/Bench.swift](../app/Core/Bench.swift)).

1. A small app on computer A plays a very quiet click every 250 ms and notes when each one leaves the audio device.
2. EasyNetworkedAudio captures the sound of that app and sends it to computer B, where it plays on an audio device.
3. A recorder on B listens to that device and notes when each click arrives.
4. Before and after, both computers compare their clocks: 400 short questions, the fastest ten answers count.

The delay is arrival minus departure, using the time stamps of the sound itself.

## Results

Mac mini (sender) and MacBook (receiver), both with macOS 27, connected by cable. Every run had 80 clicks and all 80
arrived. The mini was under heavy load from other work all the time (load average 7 to 200), so a quiet computer should
do at least as well.

![Delay in milliseconds: version 1 took 38, 45 and 63 ms, version 2 takes 4, 9 and 32 ms](images/latency.png)

| Version and setting | Median of each run |
| --- | --- |
| 1.1, buffer 48 ms | 62.9 ms |
| 1.1, default (24 ms) | 45.4 ms |
| 1.1, shortest (8 ms) | 37.6 ms |
| 2.0, Steady | 32.0 ms |
| 2.0, Balanced (default) | 6.8, 6.9, 7.8, 8.3, 9.0, 9.5, 10.6 ms |
| 2.0, Fastest | 3.3, 3.5, 3.5, 3.5, 3.7, 3.9, 5.6, 6.2 ms |

*Fastest* and *Balanced* wait only as long as the network and both computers make them. When packets come late several
times within a few seconds, the delay grows by that much and goes back down later. That is why the runs differ.

## Does it stay clean?

Clicks don't show whether anything goes missing in between. So we also sent a steady, quiet tone (997 Hz) and checked
every 5 ms of what arrived for anything that is not that tone.

| Setting | Tested for | Load average | Silence | Damaged moments |
| --- | --- | --- | --- | --- |
| Fastest | 4 × 120 s | 7 to 24 | none | none |
| Balanced | 4 × 120 s | 7 to 31 | none | none |
| Steady | 120 s | 17 | none | none |

- **Late packets still happen**, several times a minute on that busy Mac. The app then plays the last few milliseconds
  once more, cut where the wave matches, and catches up later in the same way. The first builds of version 2 fell silent
  instead: 16 and 22 damaged moments in 120 seconds of *Fastest* on the same two computers.
- **A steady tone is the easiest case for that.** With music, a repeat may be a little easier to notice. In a simulation
  with music and a packet 9 ms late every second or two, the sound never fell below the original level.
- **Noise and beats have no matching place.** After a late packet, the app looks for one for two seconds and then cuts over
  with a 5 ms crossfade, so the delay does not stay up. In the simulation, none of 70 music loops was more than 3 ms late ten
  seconds after such a packet. Below about 50 Hz a wave is longer than the piece we search, so a deep tone may hum briefly.
- **While it catches up, playback runs up to 0.08 % faster.** That is a hundredth of a semitone. The test sees it at 43 to
  50 dB below the tone; we don't count it as damage.
- If nothing arrives for longer than about 45 ms, there is silence until the sound comes back.

## Checked again for 2.0.2

2.0.2 changed the player, so both versions ran in turns on one Mac mini, from one silent virtual device to another (load
average 50 to 200, about 100 clicks per run, two runs each). There were no gaps.

| Setting | 2.0.0 | 2.0.2 |
| --- | --- | --- |
| Fastest | 4.3, 4.1 ms | 4.6, 3.4 ms |
| Balanced | 7.5, 7.8 ms | 6.6, 7.9 ms |
| Steady | 30.3, 30.6 ms | 30.3, 30.3 ms |

## Where the time went

- **Short blocks.** Version 1 left the block size to macOS, usually 512 frames (10.7 ms) on each side, and the
  microphone driver took blocks of the same size. Version 2 asks every device for about 1 ms, and so does the driver.
- **No fixed buffer.** Version 1 kept a fixed amount of sound waiting. Version 2 notes how late packets really arrive and
  waits exactly that long plus a small margin ([playout.h](../packages/core/src/playout.h)).
- **Two clocks.** No two computers run equally fast. Playback speed follows the other clock by a few millionths, so
  the margin never runs empty and never grows.

## Limits

- **System audio on macOS 15.** Two *Fastest* profiles in one macOS 15.7.7 VM, 48 kHz. All times below
  are median / p95 / maximum in milliseconds. From device departure to the capture callback the process tap took
  53.48 / 53.54 / 54.19 (noise correlation, first frame of each block). With driver build 4, clicks played to the
  temporary default output reached the hidden input callback in 1.34 / 2.47 / 2.64 (618 detections in five runs,
  128-frame input). Use the `callback` lines of `--bench-listen de.sakros.ena.reader` for that measurement.
  Per-app capture, older or missing drivers and denied Microphone access still use the tap.

  End to end into Easy Network Mic the original app took 56.91 / 57.15 / 57.21 (92 clicks). The new path took
  7.36 / 8.78 / 9.86 in its best 23-second run (91 clicks), but **did not stay under 10 ms**. Across nine runs
  we detected only 828 clicks in 257 seconds at four clicks per second, with 9.28 / 67.77 / 73.25 for those detected.
  Even without a sender, 502 and 2,599 of 3,000 individual writes to the mic exceeded their 1 ms budget in two trials.

  Over 620 seconds of 997 Hz on the left and deterministic noise on the right, with two CPU workers for the last
  320 seconds, the reader saw 38 jumps and 3,620 silent frames (75 ms). All other stereo pairs matched the source
  exactly. The player skipped 17 times and the reader 30 times. In a simultaneous 90-second test under load, the
  hidden input had seven disturbances (75 ms), all at recorder skips, and the mic had 78.08 seconds affected.
  We have no measurements from physical macOS 15 hardware.
- **Windows.** The first measurements between a busy Windows 11 PC and a MacBook gave 63 ms from the Mac to the PC and
  74 ms the other way in *Fastest*. Windows needs about 35 ms of that to record its own output, whatever we ask for, and
  part of the rest belongs to the test itself. Real speakers on Windows were not measured.
- **Not measured:** Wi-Fi, and nothing here was judged by ear.

## Measure it yourself

Run these with the app's executable (`EasyNetworkedAudio.app/Contents/MacOS/EasyNetworkedAudio`) while a sound is being
sent from A to B. `<device>` is a device UID or `default`.

```sh
B: … --bench-clock-serve 49395 60            # answers clock questions
A: … --bench-clock-ask <B> 49395 clock1.log
A: … --bench-click <device> 40 click.log     # start it first, then send system audio from A to B
B: … --bench-listen <device> 20 heard.log    # a loopback device such as BlackHole, or Easy Network Mic
A: … --bench-clock-ask <B> 49395 clock2.log
scripts/latency.py click.log heard.log clock1.log clock2.log
```
