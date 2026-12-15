# Security Policy

## Security Architecture & Hardening Guarantees

Yiwei_C (`yiwei_d` + thin OS shells) enforces defense-in-depth across local IPC, model supply chain, and auto-update pipelines:

1. **Minimal-Exposure Daemon Entry (`no dm_main()`)**:
   - `yiwei_d` builds its own minimal `dm_link` event loop and **never** calls `dm_main()`.
   - Zero TCP/UDP listening sockets and zero `DM_SYS_OP_MOD` dynamic library loading routes are exposed.
   - Only a single local IPC endpoint is bound (`0600` Unix Domain Socket on macOS/Linux; Win32 Overlapped Named Pipe with `FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_REJECT_REMOTE_CLIENTS`, explicit `DENY NETWORK/ANONYMOUS`, and minimal AppContainer/LPAC DACL + Low-IL SACL on Windows).

2. **Strict Model Format Whitelist & SHA-256 Verification (Zero Pickle)**:
   - Only `.onnx`, `.gguf`, and manifest-pinned `tokens.txt` files are accepted.
   - Python pickle / PyTorch serialized artifacts (`.pt`, `.pth`, `.pkl`, `.bin` pickle archives) are hard-rejected both at runtime and by repository gates (`oss/check_gpl.py`).
   - Every downloaded or loaded model file is verified via streaming SHA-256 (`dm/sha256.h`) against pinned digests; tampered files are immediately unlinked and refused.
   - Official HTTPS host allowlists and `O_NOFOLLOW` symlink checks prevent host hijacking and path traversal.

3. **Anti-Replay Dual-Slot Ed25519 Signed Auto-Updates**:
   - Release manifests (`SHA256SUMS`) are verified with two embedded Ed25519 public key slots (primary + offline rotation backup) via Monocypher before trusting any version metadata.
   - Signed manifests bind `# version=<X.Y.Z>` and versioned package filenames; downgrades (`signed_ver <= local_ver`) are hard-rejected.
   - Downloaded installers are verified via SHA-256 and native OS code-signing (`codesign` / `WinVerifyTrust`) before swap/install.

4. **Password / Secure Input Field Isolation**:
   - When an OS shell signals a secure/password input field (`YW_T_SECURE_FIELD = 1`), `yiwei_d` rejects IME composition and voice capture (`YW_ERR_SECURE_FIELD`) and passes keystrokes through untouched.

## Reporting a Vulnerability

Please report security issues privately via GitHub Security Advisories (or directly to the maintainers) with reproduction steps and affected OS/version. Do not open public issues for unpatched vulnerabilities.
