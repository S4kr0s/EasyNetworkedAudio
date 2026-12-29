# Easy Network Mic

A HAL driver on libASPL, loaded by the audio service. The microphone stays input-only so screen sharing cannot pick it up.

- The app sends stamped 48 kHz stereo blocks through a control property (`app/Engine/include/MicTransport.h`). `enM3` takes up to 256 frames (normally 48), `enM2` takes exactly 256.
- Only for macOS 15 system audio, the app writes the real output UID to `enO1` on the mic. This leases two separate devices for two seconds. The output writes the full mix to a ring, the hidden input reads on the same clock. Volume and mute belong to local playback. Readers need Microphone permission. Keep the process tap for other systems, individual apps and fallback.
- IO methods never lock, allocate or wait. libASPL's default device IO wrappers take a mutex, so the loop overrides them directly. Specify float stereo explicitly (libASPL defaults to Int16).
- Test: `make -C plugin -j4 test`. Package: `scripts/mic-package.sh`. Raise `CFBundleVersion` in `Info.plist` with every change. The app checks installed capabilities through HAL, including `enO1`.
