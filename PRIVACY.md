# Privacy Policy

Yiwei (一苇输入法) is designed to be **100% local and offline by default**.

## Core Privacy Commitments

1. **Zero Telemetry & Zero Analytics**:
   - Yiwei does not collect, log, or transmit keystrokes, typing history, user dictionaries, voice audio, or device identifiers.
   - No crash reporting, usage telemetry, or background analytics endpoints exist.

2. **100% Local Processing by Default**:
   - Pinyin input (Rime `pinyin_simp` + personal user dictionary) runs entirely on your local device.
   - Speech-to-text (ASR) and local text polishing run entirely offline on your device using user-downloaded local models.
   - All user dictionaries, configuration files, and models are stored locally in your user data directory.

3. **Explicit User-Initiated Network Activity Only**:
   - **Optional Model Downloads**: Triggered only when you explicitly click download in the settings panel, fetching strictly from official allowlisted HTTPS mirrors with SHA-256 verification.
   - **Auto-Update Checks**: Checks official GitHub Releases metadata over HTTPS (at most 1–2 times per day or on manual refresh), transmitting no personal data or keystroke content.
   - **Optional Remote Speech Recognition (Remote ASR, Disabled by Default)**: Disabled by default and only active when you explicitly enable Remote ASR and configure your own server endpoint. When enabled, only audio from an explicitly triggered voice-capture session is sent to your configured endpoint for transcription; no background microphone upload occurs.
   - **Optional LAN Cross-Device Input, Clipboard & File Sharing (`yiwei_share_d`, Disabled by Default)**: Runs as a separate companion tool that is disabled by default and requires explicit user activation and peer pairing. Traffic stays strictly within your local network between paired devices and is end-to-end encrypted (`Noise_XX` with X25519, XChaCha20-Poly1305, and BLAKE2b). No cloud relay or external server is contacted.
   - **Optional BYOK Cloud Polishing (Disabled by Default)**: If you explicitly enable a custom OpenAI-compatible cloud endpoint with your own API key, only the explicitly dictated utterance text is sent over `https://` (non-HTTPS URLs are refused). API keys are never echoed back over IPC or written to logs.

4. **Password Field Protection**:
   - In password/secure input fields, IME composition and voice capture are automatically disabled so sensitive input never enters the input method engine.
