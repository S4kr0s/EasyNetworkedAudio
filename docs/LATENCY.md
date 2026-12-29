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

## System audio on Windows and macOS 15

Both systems have a comfortable way to record what other apps play, and both hold the sound back there: Windows for 33 to
53 ms, macOS 15 for 53 ms, whatever we ask for. Version 2.1 listens at the output itself instead.

- **Windows.** The recording of a whole output comes much sooner than the recording of apps, but only in the rhythm of the
  output, and it contains the sound we play ourselves. So we keep the output running in its shortest rhythm with a silent
  stream and subtract our own sound, which is in there bit for bit ([echo.h](../app/Windows/Native/src/echo.h)).
- **macOS 15.** While system audio is sent, the driver of Easy Network Mic adds an output called *EasyNetworkedAudio* and
  the app makes it the default. What arrives there goes to the network and to the real output. Afterwards the app chooses the
  real output again. When it crashes, the added output disappears within two seconds and macOS chooses: in our test the one
  from before.

Measured with clicks from the moment they leave the output of the sending computer until they come out of a Mac mini, by
cable, *Fastest*. The Mac mini had a load average of 40 to 85 from other work.

| Sender | 2.0 | 2.1 | Largest in 2.1 |
| --- | --- | --- | --- |
| Windows 11 mini PC | 36.8 ms | 0.4 ms | 1.2 ms (95 %) |
| the same, all processor cores busy | | 0.1 ms | 0.3 ms |
| macOS 15.7 in a virtual machine | about 57 ms | 7.5 ms | 8.3 ms |
| the same, all processor cores busy | | 6.2 ms | 12.9 ms (one of 78 clicks) |

On Windows the sound is on its way before the local speaker plays it, so both are heard at the same time. From the moment the
mixer has it, it takes 6 to 7 ms. A steady tone for 60 to 90 seconds had no gap in any of these cases, also not with sound in
both directions at once.

**Where the slow way remains.** The app switches by itself:

- Only one app is sent, not the whole system audio (Windows about 45 ms, macOS 15 about 53 ms).
- Windows: other apps play on a second output at the same time, the output has no own mute and is muted, it has more
  than two channels, or an effect changes the sound after us. Half a minute after the second output is quiet, the fast
  way is back; an output with an effect stays slow until the app starts again. Windows is asked every two seconds, so a
  short sound on a second output can be missed.
- Windows: outputs that hand over their sound late or changed. Voicemeeter and virtual cables take about 100 ms, and
  Oculus' virtual headphones add a full-scale mark every 30 ms.
- macOS 15: an app plays straight to an output of its own choice (missing for the first three seconds), the driver is
  missing or older than 2.1, or the app may not use the microphone (macOS counts the hidden recording side of the driver
  as one).

Some Realtek drivers only work in blocks of 10 ms. There the fast way takes 11 ms instead of 53 ms on Windows.

## Playing on Windows

From the Mac mini to a speaker on the mini PC, *Fastest* takes 13 ms: Windows wants each block 6.5 ms before the speaker
plays it, and the shortest block is 2.9 ms. We found no way around that without taking the output away from all other apps. With a
Realtek driver that only knows 10 ms blocks it was 53 ms on a PC busy with a game (one run each). Since 2.1 we hand each block over just before
it is needed instead of right away, which saves 7 to 8 ms: 37 ms. The rest is network packets which that PC passes on up to 26 ms late.

## Cable and Wi-Fi at the same time

A computer on both answers at two addresses. Over Wi-Fi the MacBook here stopped receiving for 150 ms twice a second. The app
compared average round trips, so a cable with a few packets 25 ms late could look slower than Wi-Fi, and the sound moved
there. Now the best round trip of the last 10 seconds decides. The test
`sound_stays_on_the_cable_when_packets_come_late_for_a_moment` sent 7461 packets over Wi-Fi before and none since. In 70
seconds on the real computers with copies running, neither version left the cable.

## While a file is copied over the same cable

A copy at full gigabit speed fills the queue of the sending computer's network card, and every packet waits in it, also those
to other computers. Measured with a packet every 2 ms:

| Sender | Wait without a copy | During a copy |
| --- | --- | --- |
| Mac mini (Aquantia) | 0.2 ms | 16.5 ms |
| Windows mini PC | 0.2 ms | 19.4 ms |

The player bridges that: no dropout from the Mac mini to the PC during 5 seconds of copying, the delay went from 11 to 22 ms
and back. Marking the packets as voice (macOS service type, DSCP, qWAVE) changes nothing, because the systems sort packets
before the card's queue, not in it. What helps is keeping everything else just below the speed of the line. That needs
administrator rights and is not in the app: on the PC, TCP held at 900 Mbit/s (`New-NetQosPolicy`) brought the wait to
0.5 ms (99 %: 8.6 ms) and made the copy 8 % slower. On the Mac, `ifconfig en0 tbr` does the same; it was only tried in the
virtual machine.

## Limits

- macOS 15 was only measured in a virtual machine, not on a real Mac. Inside that machine alone, from one app to Easy Network
  Mic, the virtual processor was often too late: median 9.3 ms, but single clicks took up to 73 ms.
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
