# Security

Please report security problems privately through GitHub's "Report a vulnerability" button on the Security tab of this repository, not in a public issue. You'll get an answer within a week.

EasyNetworkedAudio only supports the latest release.

- **Pairing:** both computers exchange fresh X25519 keys, and one side commits to its key before it sees the other. The six digits on both screens are computed from both keys, so someone in between would show different digits on the two screens. A guess is right once in a million tries, and repeated calls are answered more and more slowly.
- **Connection:** every packet is encrypted and authenticated (XChaCha20-Poly1305) with keys made new for each connection. Repeated and changed packets are refused.
- **On disk:** the shared keys are in the app's settings file, which only your user account can read. Never share that file.
- **Open to the network:** UDP port 47372. Unpaired computers can see this computer's name while it is visible, and ask to pair.
