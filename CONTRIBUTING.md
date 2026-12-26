# Contributing

Bug reports and pull requests are welcome.

- Mac: build with `./build.sh` (macOS 15 or later, Apple Silicon, Xcode 26 or later). Run `scripts/check.sh` before a pull request. Windows: see `app/Windows/README.md`.
- Keep the build free of warnings, and add a test for behaviour you change. `scripts/core-tests.sh` runs the engine's tests in a simulated network, which takes seconds.
- **Audio callbacks** never lock, allocate or wait. That includes everything they call in `packages/core`.
- **Delay is a promise.** If you touch the audio path, measure before and after as described in `docs/LATENCY.md`.
- UI texts are English in the code; add the German one to `app/Resources/de.lproj`. `scripts/texts.py` fails when one is missing. Both apps use the same words.
- By contributing you agree that your contribution is licensed under GPL-3.0 with the permission in `LICENSE-EXCEPTION.md`, like the rest of the project.
