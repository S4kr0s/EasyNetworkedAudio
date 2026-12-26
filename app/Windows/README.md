# EasyNetworkedAudio for Windows

Windows 10 22H2 and Windows 11, x64. `Native/` is the sound part (C++, `ena.dll`), `App/` the windows and the tray icon (C#, WinUI 3, compiled ahead of time).

Needs Visual Studio 2019 or newer with C++, a Windows SDK and the .NET 10 SDK.

```powershell
app\Windows\build.ps1              # everything: build\windows\setup\EasyNetworkedAudio-<version>-Setup.exe and its .sha256
app\Windows\build.ps1 -NoSetup     # only the program: build\windows\publish
build\windows\x64\Release\ena-tests.exe
build\windows\publish\EasyNetworkedAudio.exe --pictures C:\pictures   # every window with demo data, dark and light
```

| Start with | |
|---|---|
| `--background` | no window, only the tray icon. "Start with Windows" uses it. |
| `--profile <name>` | a second copy with its own settings |
| `--language de` | another language than Windows |
| `--quit` | ends the running copy; the setup uses it |
| `--updates <address>` | asks there for updates instead of GitHub, for tests |

The setup is for one person and needs no administrator. Two things ask for one, once: letting other computers through the firewall (Windows asks at the first start, or "Allow…" in the window) and taking that back when uninstalling. Settings stay in `%LOCALAPPDATA%\EasyNetworkedAudio`.

There is no certificate for Windows, so SmartScreen warns about a downloaded setup. An update compares the setup with the SHA-256 in the same release, which finds a damaged download but does not prove who made it.
