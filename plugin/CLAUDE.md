# Easy Network Mic

A HAL driver on libASPL, loaded by the audio service. Input only: an output would put the microphone into screen sharing.

- The app sends stamped 48 kHz stereo blocks through a control property (`app/Engine/include/MicTransport.h`). `enM3` takes 48 frames, the property of driver 1.x still takes 512.
- IO methods never lock, allocate or wait.
- Test: `make -C plugin -j4 test`. Package: `scripts/mic-package.sh`. Raise `CFBundleVersion` in `Info.plist` with every change, the app offers the update by it.
