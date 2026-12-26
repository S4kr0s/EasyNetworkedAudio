# Mac app

- `Studio`: SwiftUI with EasyKit. `Stage.swift` is the picture at the top, `Dashboard.swift` and `Rows.swift` the window, `MenuPanel.swift` the panel in the menu bar.
- `Core`: `Hub.swift` turns settings into running captures and playbacks, `Audio.swift` talks to Core Audio, `Bench.swift` measures delay and shares no code with what it measures.
- `Engine`: the C code that audio callbacks run. No locks (the mic pump's own thread may), no allocation, no Swift runtime calls there.
- A global tap would send EasyVolume's muted originals and its copy: its processes are excluded in `makeTap`.
- Texts: English in the code, German in `Resources/de.lproj`, `scripts/texts.py` finds missing ones. A `String` needs `tr()` or `L()`, only literals in `Text` translate by themselves.
