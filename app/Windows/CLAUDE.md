# Windows app

`EasyNetworkedAudio.sln` (MSBuild, any toolset with C++20). `Native/` builds `ena.dll` (packages/core, WASAPI, hub), `ena-host.exe` (headless and `--bench-*`) and `ena-tests.exe` (core tests plus settings, state and timing). `App/` is the WinUI 3 app in C# (not in the solution: it is published with Native AOT) and talks to `Native/include/ena_hub.h`. `build.ps1` builds all of it and the setup, see README.md. Output: `build/windows`.

- settings.json and PeerState must stay the same as in `app/Core/Settings.swift` and `Hub.swift`; `Native/tests/native_test.cpp` holds a file as Swift writes it. Change both sides together.
- Streams run on their own MMCSS threads. No allocation, lock or network call between waking up and handing the buffer back.
- System audio comes from the loopback of the default output, minus our own playback (`echo.h`), so received sound is never sent back. `Pace` keeps that output in its shortest rhythm; without a fed stream loopback only comes every 10 ms. `Port.direct` says whether this may be used, `Capture::openDirect` whether the output can do it.
- Otherwise process loopback that leaves out our own process, 33 to 53 ms late on every device (measured 2026-12-26 and 29, no setting changes it). Single apps always use it. `kLoopbackDelay` puts the fixed part into the readout. If Windows refuses it (before 10 2004), the default output is captured with everything on it, and the hub refuses to send it while received sound plays there. `ENA_ENDPOINT_LOOPBACK=1` forces that way for tests.
- Never trust an output's loopback without `handsOverInTime`: Voicemeeter is 110 ms late, Oculus' virtual headphones add a full-scale spike every 30 ms.
- `Handover` writes to 10 ms outputs only just before Windows takes the block. `dry` in the status counts blocks that came too late.
- VB-CABLE holds sound for about 145 ms and its clock hides that. Measure against `--bench-listen mixer`, never against the cable or its loopback.

## App

- The interface is C# without XAML pages; `App.xaml` only has the button styles. `Studio.cs` holds the state, `Windows.cs` the windows, `Rows.cs` and `Stage.cs` what is in them, `Tray.cs` the icon, its panel and its menu. The Mac's `app/Studio` is the model: same texts, same layout.
- Colours: `T` in `Theme.cs`. The brushes are shared and change their colour with the look, so never create your own from a fixed colour.
- Texts: `Tr("…")`, German in `app/Resources/de.lproj`. `scripts/texts.py` checks both apps.
- Native AOT: a plain cast of something XAML made fails at run time, use `WinRT.CastExtensions.As<T>`. Subclasses of WinUI types must be `partial`.
- No `OpacityTransition` in the button styles: WinUI 2.7 crashes when a key presses a button the pointer was never on.
- Windows shows its own firewall question as soon as the port opens. So the first start explains it before the engine starts (`AddComputer.Question`), and `Firewall.ShowQuestion` brings it to the front, because Windows 10 opens it behind us. A no leaves a blocking rule, which "Allow…" replaces. Tried 2026-12-26: even with both computers blocked, finding, pairing and coming back worked in one network, because both keep calling out. That is why the warning only shows while a computer is missing.
- No "Also play on this computer" here: an app muted in the volume mixer is captured as silence (measured), and Windows keeps a mute after a crash. Muting the whole output does not touch what is captured.
- An app that runs twice as separate processes: only the playing copy is captured (`Apps::read`). Both would mean mixing two streams with their own clocks.
