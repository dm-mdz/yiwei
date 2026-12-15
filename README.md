# Yiwei (一苇输入法)

[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

Yiwei is a cross-platform, minimal, offline-first Chinese Input Method Engine (IME), local voice dictation daemon, and lightweight desktop utility suite written in **pure C11** on top of the [DM v3.5.0](https://github.com/dm-mdz/dm) core framework.

## Highlights

- **Pure C11 Core + Thin Native Shells**: One shared local daemon (`yiwei_d`) handles Pinyin composition, user dictionaries, voice capture, and settings over local IPC, paired with lightweight native OS shells:
  - **macOS**: Native `InputMethodKit` (`Yiwei.app`) + standalone companion tray (`YiweiTools.app`).
  - **Windows**: Native Win32 / TSF IME & floating tray (`yiwei_tray.exe`, optional `uiAccess` support).
  - **Linux**: Native IBus engine + GTK4 tray + optional GNOME Shell candidate styling extension.
- **Clean Apache-2.0 Pinyin Engine**: Powered by `librime` (BSD-3) and the compact `rime-pinyin-simp` (Apache-2.0) Simplified Chinese dictionary with local user frequency learning.
- **Offline-First Voice Input**: Built-in `miniaudio` capture and optional local `sherpa-onnx` (Apache-2.0) speech-to-text, plus optional user-configured remote ASR endpoints (disabled by default).
- **Isolated Companion Tools**: Separate companion binaries (`yiwei_share_d` for encrypted LAN keyboard/mouse/clipboard/file sharing via `Noise_XX` + XChaCha20-Poly1305, and `yiwei_capture` for on-demand screenshot/OCR) isolated from the IME daemon.
- **Defense-in-Depth Security**: Local-only IPC (no exposed TCP/UDP ports in `yiwei_d`), automatic password/secure field bypass, strict zero-pickle model verification (`.onnx` / `.gguf` + SHA-256), and dual-slot Ed25519 signed update manifests.

## Prerequisites

- **Compiler**: C11 and C++20 capable toolchain (Clang / Apple Clang, GCC, or MSVC 2022+)
- **Build Tools**: CMake >= 3.20, Ninja (recommended), Python 3.10+
- **Core Framework ([DM v3.5.0](https://github.com/dm-mdz/dm))**:
  Clone `dm-mdz/dm` at tag `v3.5.0` with submodules (`--recursive`) as a sibling directory (`../dm` or `../DM`), or pass `-DDM_ROOT=<path>`:

  ```bash
  git clone --recursive --branch v3.5.0 https://github.com/dm-mdz/dm.git ../dm
  ```

- **librime (BSD-3)**:
  Prebuilt `librime` binaries are not checked into this repository. Provide `librime` via one of the following:
  - **macOS**: Install via Homebrew (`brew install librime`) or download an official release archive from [rime/librime releases](https://github.com/rime/librime/releases) and pass `-DYW_RIME_ROOT=<dist_dir>` (or set `YW_RIME_ROOT`).
  - **Windows**: Download the official Windows release archive from [rime/librime releases](https://github.com/rime/librime/releases) and pass `-DYW_RIME_ROOT=<dist_dir>` (containing `include/` and `lib/`).
  - **Linux**: Install the system development package (`sudo apt install librime-dev` on Debian/Ubuntu, or `sudo dnf install librime-devel` on Fedora) or pass `-DYW_RIME_ROOT=<prefix>`.
- **Optional: `sherpa-onnx` C-API SDK (Apache-2.0)** for local offline voice recognition:
  Download the official C-API shared library bundle from [k2-fsa/sherpa-onnx releases](https://github.com/k2-fsa/sherpa-onnx/releases) and pass `-DYW_SHERPA_ROOT=<sdk_dir>` (or set `YW_SHERPA_ROOT`).

## Quick Start (Build & Test)

### macOS

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DDM_ROOT=../dm \
  -DYW_RIME_ROOT=/path/to/librime-dist
cmake --build build
ctest --test-dir build --output-on-failure

# Stage self-contained Yiwei.app and YiweiTools.app (ad-hoc signed)
python3 tools/stage_mac_app.py --build-dir build --sign -
```

### Windows (Developer PowerShell / x64 Native Tools)

```powershell
cmake -S . -B build `
  -DDM_ROOT=..\dm `
  -DYW_RIME_ROOT=C:\path\to\librime-dist
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure

# Optional: sign yiwei_tray.exe for uiAccess="true" (see script header for Dev / CI modes)
# .\packaging\win\sign_win_uiaccess.ps1 -Mode Dev -TargetExe .\build\shell\win\Release\yiwei_tray.exe
```

### Linux

Install system dependencies (Debian/Ubuntu example: `cmake ninja-build python3 librime-dev libibus-1.0-dev libgtk-4-dev libcurl4-openssl-dev libsecret-1-dev`), then build and install user-locally (no root required):

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DDM_ROOT=../dm
cmake --build build
ctest --test-dir build --output-on-failure

# Install binaries, IBus component, and autostart entry into ~/.local
./packaging/linux/install.sh --build-dir build
```

### Compliance & Static Gates

```bash
# Run Apache-2.0 / anti-pickle compliance gate
python3 oss/check_gpl.py

# Run static verification pipeline (header hygiene, file-size redlines, orphan checks)
python3 tools/verify.py --check-only --dm-root ../dm
```

## Recommended Voice Models (语音模型推荐)

Yiwei ships with **zero pre-bundled weights**. All speech models are downloaded by the user on demand (via official allowlisted HTTPS sources with SHA-256 verification, or manually placed into `<DATA_DIR>/models/`). Runtime and repository gates enforce **strict zero-pickle verification**: only `.onnx`, `.gguf`, and `tokens.txt` are accepted — `.pt`, `.pth`, `.pkl`, `.pickle`, and `.ckpt` files are hard-rejected.

User data directory (`<DATA_DIR>`):
- **macOS**: `~/Library/Application Support/Yiwei`
- **Windows**: `%LOCALAPPDATA%\Yiwei`
- **Linux**: `~/.local/share/yiwei`

| Model / Engine | Role | Best For | Placement / Configuration |
| --- | --- | --- | --- |
| **SenseVoice-Small (INT8 ONNX)** | Local Offline ASR | **Daily default (轻快日常首选)** — ultra-low latency, CPU-friendly, smooth Mandarin + English code-switching | `<DATA_DIR>/models/sensevoice-small-yiwei/` (`model.int8.onnx` + `tokens.txt`) |
| **Qwen3-ASR 0.6B (INT8 ONNX)** | Local Offline ASR | **High-accuracy upgrade (中文标点/高精度进阶)** — stronger punctuation, long utterances, and contextual hotwords | `<DATA_DIR>/models/qwen3-asr-0.6b-int8-yiwei/` (quantized INT8 `.onnx` + tokenizer files) |
| **Silero VAD** | Voice Activity Detection | **Required companion (必配端点检测)** — lightweight speech boundary detection to avoid silence hallucinations | `<DATA_DIR>/models/silero_vad.onnx` |
| **OpenAI-Compatible Remote ASR** | Optional LAN GPU ASR (off by default) | Self-hosted LAN GPU server (e.g., running a larger `1.7B` ASR model on a home GPU box) | `<DATA_DIR>/asr_remote.json`, e.g. `http://192.168.1.100:8000/v1/audio/transcriptions` |

## Personal Voice Post-Training / Fine-Tuning Tips (个性化语音后训练建议)

If you have specialized domain vocabulary, strong accents, or custom phrasing, you can adapt an open-weight ASR base model to your own voice while keeping Yiwei 100% offline:

1. **Collect 10–30 minutes of clean personal speech (采集个人语料)**: Record dry voice audio (16 kHz mono WAV in a quiet room) covering your natural speaking cadence, mixed Chinese/English terms, and frequent proper nouns, paired with verified transcripts.
2. **Run lightweight LoRA / SFT fine-tuning (轻量化微调)**: Fine-tune an open-weight base model (such as SenseVoice-Small or Qwen3-ASR 0.6B) on your own GPU using a low learning rate so general recognition stays intact while personal vocabulary improves.
3. **Merge adapters and export quantized INT8 ONNX (合并导出量化模型)**: Merge the LoRA weights back into the base model and export quantized `INT8` `.onnx` weights plus matching `tokens.txt`. Do **not** deploy raw PyTorch/pickle checkpoints (`.pt` / `.pth` / `.pkl`).
4. **Install locally and layer hotwords (放入本地目录并叠加专名热词)**: Copy the exported `.onnx` and `tokens.txt` into `<DATA_DIR>/models/<model-subdir>/`, then add names, project terms, or acronyms in the Settings panel (or `<DATA_DIR>/hotwords.json`) for immediate recognition boost.

## Optional External Pinyin Dictionaries (外部大型拼音词库挂载指南 · 合规物理隔离)

Yiwei bundles the compact (~1.2 MB) **Apache-2.0 `rime-pinyin-simp`** Simplified Chinese dictionary out of the box, complete with local user frequency learning.

If you want a larger community vocabulary or custom Shuangpin / enhanced Rime schema, you can **optionally install external third-party Rime schemas** (such as the community-maintained external `rime-ice` / 雾凇拼音) into your personal Rime user directory without touching this repository's `data/rime/`:

- **macOS**: `~/Library/Application Support/Yiwei/rime_user`
- **Windows**: `%LOCALAPPDATA%\Yiwei\rime_user`
- **Linux**: `~/.local/share/yiwei/rime_user`

Basic steps:
1. Download your chosen external third-party Rime schema directly from its upstream project and place its schema/dictionary files into your personal `rime_user` directory above.
2. Add or update `default.custom.yaml` inside `rime_user` to set `schema_list` to your desired external schema, then restart `yiwei_d` (or trigger Rime redeploy).

> **License Isolation Notice / 合规物理隔离声明**: Third-party external dictionaries are distributed independently under their own licenses (for example, external `rime-ice` is licensed under `GPLv3`). They are **strictly user-installed outside this repository** and are **never bundled into Yiwei's Apache-2.0 source tree or official release packages** (第三方外部词库独立发行并遵循各自协议，例如外部 `rime-ice` 采用 `GPLv3`，由用户自行按需挂载至个人目录，绝不打包进 Yiwei 源码仓或官方发行包).

## One-Shot AI Setup Prompt (复制即用的 AI 一键部署提示词)

Copy and paste the prompt below into any AI coding assistant (Claude Code, Cursor, Codex, Gemini CLI, Antigravity, etc.) inside the cloned `Yiwei` directory to guide end-to-end setup:

```markdown
请帮我在当前机器上完成 Yiwei（一苇输入法）的编译、测试与本地部署，并严格遵守以下流程与安全约束：

1. **环境探测**：先检查当前操作系统（macOS / Windows / Linux）、CPU 架构、Git、C11/C++20 编译器、CMake (>= 3.20)、Ninja 和 Python 3.10+ 是否就绪；若缺少构建工具，先给出最小安装命令供我确认。
2. **拉取核心底座 DM v3.5.0**：检查同级目录是否存在 `../dm`；若不存在，执行：
   `git clone --recursive --branch v3.5.0 https://github.com/dm-mdz/dm.git ../dm`
   （务必保留 `--recursive` 以拉齐全部子模块）。
3. **准备依赖库**：
   - 安装或配置 `librime`（BSD-3）：macOS 可用 `brew install librime` 或官方发行包 `-DYW_RIME_ROOT`；Windows 下载官方 `librime` 发行包并传入 `-DYW_RIME_ROOT`；Linux 安装 `librime-dev` / `librime-devel` 及 IBus/GTK4/libcurl/libsecret 开发包。
   - 询问我是否需要本地离线语音识别；若需要，下载对应平台的官方 `sherpa-onnx` C-API SDK（Apache-2.0）并传入 `-DYW_SHERPA_ROOT`。
4. **编译、测试与合规门禁**：
   - 使用 CMake Release 配置构建本项目，并执行 `ctest --test-dir build --output-on-failure`（Windows 加 `-C Release`）。
   - 运行 `python3 oss/check_gpl.py` 与 `python3 tools/verify.py --check-only --dm-root ../dm`，确认全部通过。
5. **语音模型按需配置（零 Pickle）**：
   - 询问我选择哪套方案：① 轻快日常首选 `SenseVoice-Small (INT8 ONNX)` + `Silero VAD`；② 高精度中文标点 `Qwen3-ASR 0.6B (INT8 ONNX)` + `Silero VAD`；③ 自建局域网 GPU OpenAI 兼容远端服务（配置 `<DATA_DIR>/asr_remote.json`，如 `http://192.168.1.100:8000/v1/audio/transcriptions`）；④ 暂不启用语音。
   - 仅下载并放置 `.onnx` 与 `tokens.txt` 到 `<DATA_DIR>/models/`，核验 SHA-256，严禁下载或运行任何 `.pt` / `.pth` / `.pkl` / `.pickle` / `.ckpt` 文件。
6. **拼音词库选择（合规物理隔离）**：
   - 询问我是直接使用仓库内置的 Apache-2.0 `rime-pinyin-simp`，还是自行按需挂载外部第三方 Rime 词库（例如独立发行的外部 `rime-ice` / 雾凇拼音，遵循其独立 `GPLv3` 协议）。
   - 若我选择挂载外部第三方词库，仅写入个人用户目录（macOS: `~/Library/Application Support/Yiwei/rime_user`；Windows: `%LOCALAPPDATA%\Yiwei\rime_user`；Linux: `~/.local/share/yiwei/rime_user`），绝不修改源码仓内的 `data/rime/`。
7. **安装与启动**：
   - macOS：运行 `python3 tools/stage_mac_app.py --build-dir build --sign -` 并指引安装与启用输入法；
   - Windows：构建 Release 产物并说明 `yiwei_tray.exe`（及可选 `packaging/win/sign_win_uiaccess.ps1`）启动方式；
   - Linux：运行 `./packaging/linux/install.sh --build-dir build` 并指引在 IBus 中添加 Yiwei。
8. **安全与操作红线**：
   - 严禁擅自修改系统网络、DNS 或代理配置；
   - 严禁覆盖或删除我已有的个人词库、热词与配置文件；
   - 遇到系统权限弹窗、输入监控/辅助功能/麦克风授权、UAC、证书信任或 `sudo` 提权步骤，必须停下来由我亲自确认执行。
```

## Privacy & Security

- **100% Local & Offline by Default**: Zero telemetry, zero keystroke logging, and zero unsolicited network connections. Optional features (Remote ASR, LAN peer sharing, BYOK polishing, model downloads) are strictly off by default and require explicit user action. See [PRIVACY.md](PRIVACY.md).
- **Hardened Supply Chain & IPC**: See [SECURITY.md](SECURITY.md) for local IPC isolation, zero-pickle model validation, Ed25519 update verification, and vulnerability reporting.

## License & Third-Party Notices

Yiwei is licensed under the **Apache License, Version 2.0** — see [LICENSE](LICENSE) for the full text.

All incorporated and linked third-party components are Apache-2.0 compatible. Full attributions and license details are listed in [NOTICE](NOTICE).
