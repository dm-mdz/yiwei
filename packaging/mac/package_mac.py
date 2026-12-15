#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""
Yiwei_C macOS 正式双 DMG 打包、Developer ID 签名、Apple 公证与离线票据装订工具。

产出清单（默认 --target all）：
  - Yiwei-<ver>-macOS-<arch>.dmg       (卷名: 一苇输入法; Yiwei.app + 输入法 -> /Library/Input Methods + 安装说明.txt)
  - YiweiTools-<ver>-macOS-<arch>.dmg  (卷名: 一苇工具; YiweiTools.app + 应用程序 -> /Applications + 安装说明.txt)
  - 可选 (--with-updater-zip):
    Yiwei-<ver>-macOS-<arch>.zip       (ditto -c -k --keepParent; 公证模式附离线 stapler 票据)

凭证解析顺序（严禁 shell source，严禁在任何日志或报告中输出敏感明文）：
  CLI 参数 > 环境变量 (YIWEI_SIGN_ID / YIWEI_NOTARY_PROFILE) > --env-file 或仓库根 local.env
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile

_SHA1_HEX_RE = re.compile(r"^[0-9A-Fa-f]{40}$")
_ENV_KEY_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
_PAREN_TOKEN_RE = re.compile(r"\(([A-Za-z0-9]{4,16})\)")
_CMAKE_VERSION_RE = re.compile(
    r"project\s*\(\s*Yiwei_C\b[^)]*\bVERSION\s+([0-9]+\.[0-9]+\.[0-9]+)",
    re.S,
)

IME_INSTALL_README = """一苇输入法 (Yiwei) macOS 安装说明
================================

1. 将本窗口中的「Yiwei.app」拖动到旁边的「输入法」文件夹（/Library/Input Methods），
   按系统提示输入管理员密码即可完成安装。
   （如需免密码仅为当前用户安装，也可手动拖入 ~/Library/Input Methods。）
2. 安装完成后，注销并重新登录 macOS（或重启电脑），让系统输入法服务刷新列表。
3. 打开「系统设置 -> 键盘 -> 文字输入 -> 输入法 -> 编辑 -> + -> 简体中文 -> 一苇」添加输入法。

隐私说明：
一苇输入法与离线语音识别均在本地运行，不上传您的输入内容或语音数据。
开源协议：Apache-2.0
"""

TOOLS_INSTALL_README = """一苇工具 (YiweiTools) macOS 安装说明
====================================

1. 将本窗口中的「YiweiTools.app」拖动到旁边的「应用程序」文件夹（/Applications）。
2. 在「应用程序」中双击打开「一苇工具」，顶部状态栏会出现一苇工具图标。
3. 首次使用截图/OCR 或局域网键鼠共享时，按系统提示授予相应权限即可。

隐私说明：
截图、OCR 与局域网键鼠共享均在本地或您的局域网内完成，不上传云端。
开源协议：Apache-2.0
"""


def redact_identity(identity: str | None) -> str:
    """Return a non-sensitive display label for a macOS codesigning identity."""
    if not identity:
        return "(none)"
    val = identity.strip()
    if val == "-":
        return "ad-hoc (-)"
    for prefix in (
        "Developer ID Application:",
        "Developer ID Installer:",
        "Apple Development:",
        "Apple Distribution:",
    ):
        if val.startswith(prefix):
            return f"{prefix[:-1]} (redacted)"
    if _SHA1_HEX_RE.fullmatch(val):
        return "sha1 (redacted)"
    return "custom-identity (redacted)"


def redact_notary_profile(profile: str | None) -> str:
    """Return a non-sensitive display label for an Apple notarytool keychain profile."""
    if not profile or not profile.strip():
        return "(none)"
    return "keychain-profile (redacted)"


def build_secret_scrub_list(
    sign_id: str | None,
    notary_profile: str | None,
) -> tuple[str, ...]:
    """Collect sensitive tokens to scrub from subprocess stderr/stdout before printing."""
    items: list[str] = []
    if sign_id:
        val = sign_id.strip()
        if val and val != "-":
            items.append(val)
            if ":" in val:
                tail = val.split(":", 1)[1].strip()
                if len(tail) >= 4:
                    items.append(tail)
            for m in _PAREN_TOKEN_RE.finditer(val):
                items.append(m.group(1))
    if notary_profile:
        prof = notary_profile.strip()
        if prof:
            items.append(prof)
    return tuple(sorted(set(items), key=len, reverse=True))


def scrub_text(text: str, secrets: tuple[str, ...]) -> str:
    out = text
    for sec in secrets:
        if sec and sec in out:
            out = out.replace(sec, "(redacted)")
    return out


def redact_cmd(cmd: list[str]) -> str:
    """Format a subprocess command line with signing identity and notary profile redacted."""
    redacted: list[str] = []
    redact_next: str | None = None
    for tok in cmd:
        if redact_next == "sign":
            redacted.append(redact_identity(tok))
            redact_next = None
            continue
        if redact_next == "profile":
            redacted.append("keychain-profile (redacted)")
            redact_next = None
            continue
        redacted.append(tok)
        if tok in ("--sign", "-s", "--sign-id"):
            redact_next = "sign"
        elif tok in ("--keychain-profile", "--notary-profile"):
            redact_next = "profile"
    return " ".join(redacted)


def run_cmd(
    cmd: list[str],
    *,
    capture: bool = True,
    check: bool = True,
    secrets: tuple[str, ...] = (),
) -> subprocess.CompletedProcess[str]:
    res = subprocess.run(cmd, text=True, capture_output=capture)
    if check and res.returncode != 0:
        if capture:
            if res.stdout:
                print(scrub_text(res.stdout, secrets), file=sys.stderr)
            if res.stderr:
                print(scrub_text(res.stderr, secrets), file=sys.stderr)
        raise RuntimeError(f"command failed ({res.returncode}): {redact_cmd(cmd)}")
    return res


def _strip_unquoted_inline_comment(val: str) -> str:
    for idx, ch in enumerate(val):
        if ch == "#" and idx > 0 and val[idx - 1].isspace():
            return val[:idx].rstrip()
    return val.strip()


def load_env_file(path: str) -> dict[str, str]:
    """Parse simple KEY=VALUE lines in pure Python without shell evaluation or printing values."""
    values: dict[str, str] = {}
    with open(path, "r", encoding="utf-8") as fp:
        for lineno, raw_line in enumerate(fp, 1):
            line = raw_line.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("export "):
                line = line[len("export ") :].lstrip()
            if "=" not in line:
                raise ValueError(f"invalid env file syntax at line {lineno} (expected KEY=VALUE)")
            key, raw_val = line.split("=", 1)
            key = key.strip()
            if not _ENV_KEY_RE.fullmatch(key):
                raise ValueError(f"invalid env variable name at line {lineno}: {key!r}")
            val = raw_val.strip()
            if len(val) >= 2 and val[0] == val[-1] and val[0] in ("'", '"'):
                quote = val[0]
                inner = val[1:-1]
                if quote == '"':
                    inner = inner.replace('\\"', '"').replace("\\\\", "\\")
                val = inner
            else:
                val = _strip_unquoted_inline_comment(val)
            values[key] = val
    return values


def validate_sign_id(sign_id: str, allow_adhoc: bool) -> str:
    val = sign_id.strip()
    if val == "-":
        if not allow_adhoc:
            raise ValueError(
                "ad-hoc signing ('-') is blocked for release builds; pass --allow-adhoc for local dev testing"
            )
        return "-"
    if val.startswith("Developer ID Application:"):
        tail = val.split(":", 1)[1].strip()
        if tail:
            return val
    if _SHA1_HEX_RE.fullmatch(val):
        return val.upper()
    raise ValueError(
        "invalid signing identity format (expected 'Developer ID Application: ...' or 40-hex SHA-1; "
        f"got {redact_identity(val)})"
    )


def resolve_credentials(
    *,
    repo_root: str,
    cli_sign_id: str | None,
    cli_notary_profile: str | None,
    env_file_arg: str | None,
    allow_adhoc: bool,
) -> tuple[str, str | None, str]:
    """Resolve (sign_id, notary_profile, source_desc) following CLI > ENV > local.env precedence."""
    file_vals: dict[str, str] = {}
    env_file_used: str | None = None
    if env_file_arg:
        env_path = os.path.abspath(env_file_arg)
        if not os.path.isfile(env_path):
            raise FileNotFoundError(f"--env-file not found: {env_path}")
        file_vals = load_env_file(env_path)
        env_file_used = env_path
    else:
        default_env = os.path.join(repo_root, "local.env")
        if os.path.isfile(default_env):
            file_vals = load_env_file(default_env)
            env_file_used = default_env

    sign_id = (
        (cli_sign_id or "").strip()
        or os.environ.get("YIWEI_SIGN_ID", "").strip()
        or file_vals.get("YIWEI_SIGN_ID", "").strip()
    )
    notary_profile = (
        (cli_notary_profile or "").strip()
        or os.environ.get("YIWEI_NOTARY_PROFILE", "").strip()
        or file_vals.get("YIWEI_NOTARY_PROFILE", "").strip()
    )

    if not sign_id:
        if allow_adhoc:
            return "-", None, "ad-hoc (--allow-adhoc)"
        raise ValueError(
            "missing YIWEI_SIGN_ID: refusing to package an unsigned release. "
            "Configure YIWEI_SIGN_ID via --sign-id, environment variable, or untracked repo-root local.env, "
            "or pass --allow-adhoc for local development packaging."
        )

    validated_sign = validate_sign_id(sign_id, allow_adhoc=allow_adhoc)
    if validated_sign == "-":
        return "-", None, "ad-hoc (--allow-adhoc)"

    source_parts: list[str] = []
    if cli_sign_id and cli_sign_id.strip():
        source_parts.append("sign:cli")
    elif os.environ.get("YIWEI_SIGN_ID", "").strip():
        source_parts.append("sign:env")
    else:
        source_parts.append("sign:env-file")

    resolved_profile = notary_profile or None
    if resolved_profile:
        if cli_notary_profile and cli_notary_profile.strip():
            source_parts.append("notary:cli")
        elif os.environ.get("YIWEI_NOTARY_PROFILE", "").strip():
            source_parts.append("notary:env")
        else:
            source_parts.append("notary:env-file")
    else:
        source_parts.append("notary:disabled")

    if env_file_used:
        source_parts.append("local-env-loaded=yes")
    return validated_sign, resolved_profile, ", ".join(source_parts)


def detect_and_verify_version(repo_root: str, target: str) -> str:
    cmake_path = os.path.join(repo_root, "CMakeLists.txt")
    if not os.path.isfile(cmake_path):
        raise FileNotFoundError(f"CMakeLists.txt not found: {cmake_path}")
    with open(cmake_path, "r", encoding="utf-8") as fp:
        cmake_text = fp.read()
    m = _CMAKE_VERSION_RE.search(cmake_text)
    if not m:
        raise RuntimeError(f"failed to parse project(Yiwei_C VERSION ...) from {cmake_path}")
    cmake_ver = m.group(1)

    checks: list[tuple[str, str]] = []
    if target in ("all", "ime"):
        checks.append(("shell/mac/Info.plist", os.path.join(repo_root, "shell", "mac", "Info.plist")))
    if target in ("all", "tools"):
        checks.append(
            ("shell/mac/Info-Tools.plist", os.path.join(repo_root, "shell", "mac", "Info-Tools.plist"))
        )

    for rel_name, plist_path in checks:
        if not os.path.isfile(plist_path):
            raise FileNotFoundError(f"missing macOS plist: {plist_path}")
        with open(plist_path, "rb") as fp:
            plist = plistlib.load(fp)
        plist_ver = str(plist.get("CFBundleShortVersionString", "")).strip()
        if plist_ver != cmake_ver:
            raise RuntimeError(
                f"version drift detected: CMakeLists.txt={cmake_ver} != {rel_name}={plist_ver!r}"
            )
    return cmake_ver


def detect_arch(build_dir: str, target: str, dry_run: bool = False) -> tuple[str, str]:
    probe_bins: list[str] = []
    if target in ("all", "ime"):
        probe_bins.append(os.path.join(build_dir, "shell", "mac", "Yiwei.app", "Contents", "MacOS", "Yiwei"))
    if target in ("all", "tools"):
        probe_bins.append(
            os.path.join(build_dir, "shell", "mac", "YiweiTools.app", "Contents", "MacOS", "YiweiTools")
        )

    for bpath in probe_bins:
        if os.path.isfile(bpath):
            res = run_cmd(["lipo", "-archs", bpath], capture=True)
            archs = [tok for tok in res.stdout.strip().split() if tok]
            if not archs:
                raise RuntimeError(f"lipo -archs returned empty output for {bpath}")
            if len(archs) == 1:
                return archs[0], "lipo"
            return "universal", "lipo"

    if dry_run:
        mach = platform.machine().lower()
        if mach in ("arm64", "aarch64"):
            return "arm64", "host-fallback"
        if mach in ("x86_64", "amd64"):
            return "x86_64", "host-fallback"
        return mach or "arm64", "host-fallback"

    raise FileNotFoundError(
        f"built macOS app binary not found under {build_dir} (checked: {', '.join(probe_bins)})"
    )


def verify_staged_app_signature(
    app_path: str,
    *,
    is_ime: bool,
    formal: bool,
    secrets: tuple[str, ...],
) -> None:
    run_cmd(["codesign", "--verify", "--deep", "--strict", "--verbose=2", app_path], secrets=secrets)
    if not formal:
        return

    def _assert_runtime(bin_path: str, label: str) -> None:
        res = run_cmd(["codesign", "-d", "--verbose=2", bin_path], capture=True, secrets=secrets)
        combined = (res.stdout or "") + "\n" + (res.stderr or "")
        if not re.search(r"flags=.*runtime", combined):
            raise RuntimeError(f"{label} is missing Hardened Runtime flag (flags=...runtime)")

    def _assert_audio_entitlement(bin_path: str, label: str) -> None:
        res = run_cmd(["codesign", "-d", "--entitlements", ":-", bin_path], capture=True, secrets=secrets)
        combined = (res.stdout or "") + "\n" + (res.stderr or "")
        if "com.apple.security.device.audio-input" not in combined:
            raise RuntimeError(f"{label} is missing com.apple.security.device.audio-input entitlement")

    app_name = os.path.basename(app_path)
    _assert_runtime(app_path, app_name)
    macos_dir = os.path.join(app_path, "Contents", "MacOS")
    if is_ime:
        daemon_bin = os.path.join(macos_dir, "yiwei_d")
        _assert_runtime(daemon_bin, f"{app_name}/Contents/MacOS/yiwei_d")
        _assert_audio_entitlement(app_path, app_name)
        _assert_audio_entitlement(daemon_bin, f"{app_name}/Contents/MacOS/yiwei_d")
    else:
        for helper in ("yiwei_share_d", "yiwei_capture"):
            hpath = os.path.join(macos_dir, helper)
            if os.path.isfile(hpath):
                _assert_runtime(hpath, f"{app_name}/Contents/MacOS/{helper}")
    print(f"PASS  verified signature & Hardened Runtime: {app_name}")


def build_dmg(
    *,
    staged_app: str,
    dmg_stage_dir: str,
    out_dmg: str,
    volname: str,
    link_name: str,
    link_target: str,
    readme_text: str,
    sign_id: str,
    formal: bool,
    secrets: tuple[str, ...],
) -> None:
    if os.path.exists(dmg_stage_dir):
        shutil.rmtree(dmg_stage_dir)
    os.makedirs(dmg_stage_dir, exist_ok=True)

    app_name = os.path.basename(staged_app)
    dst_app = os.path.join(dmg_stage_dir, app_name)
    run_cmd(["ditto", staged_app, dst_app], secrets=secrets)
    os.symlink(link_target, os.path.join(dmg_stage_dir, link_name))
    with open(os.path.join(dmg_stage_dir, "安装说明.txt"), "w", encoding="utf-8") as fp:
        fp.write(readme_text)

    if os.path.exists(out_dmg):
        os.unlink(out_dmg)
    run_cmd(
        [
            "hdiutil",
            "create",
            "-quiet",
            "-volname",
            volname,
            "-srcfolder",
            dmg_stage_dir,
            "-fs",
            "HFS+",
            "-format",
            "UDZO",
            "-ov",
            out_dmg,
        ],
        secrets=secrets,
    )
    if formal:
        run_cmd(
            ["codesign", "--force", "--timestamp", "--sign", sign_id, out_dmg],
            secrets=secrets,
        )
        run_cmd(["codesign", "--verify", "--verbose=2", out_dmg], secrets=secrets)
        print(f"PASS  built & signed DMG ({redact_identity(sign_id)}): {os.path.basename(out_dmg)}")
    else:
        print(f"PASS  built ad-hoc DMG (unsigned): {os.path.basename(out_dmg)}")


def parse_notary_json(stdout: str) -> dict[str, object]:
    raw = (stdout or "").strip()
    if not raw:
        return {}
    try:
        parsed = json.loads(raw)
        return parsed if isinstance(parsed, dict) else {}
    except json.JSONDecodeError:
        start = raw.find("{")
        end = raw.rfind("}")
        if start != -1 and end > start:
            try:
                parsed = json.loads(raw[start : end + 1])
                return parsed if isinstance(parsed, dict) else {}
            except json.JSONDecodeError:
                return {}
        return {}


def notarize_artifact(
    artifact_path: str,
    notary_profile: str,
    secrets: tuple[str, ...],
) -> str:
    base = os.path.basename(artifact_path)
    print(f"INFO  submitting to Apple notarytool ({redact_notary_profile(notary_profile)}): {base}")
    res = run_cmd(
        [
            "xcrun",
            "notarytool",
            "submit",
            artifact_path,
            "--keychain-profile",
            notary_profile,
            "--wait",
            "--output-format",
            "json",
        ],
        capture=True,
        check=False,
        secrets=secrets,
    )
    payload = parse_notary_json(res.stdout)
    status = str(payload.get("status", "")).strip()
    sub_id = str(payload.get("id", "")).strip()
    if res.returncode != 0 or status != "Accepted":
        hint = (
            f"xcrun notarytool log {sub_id} --keychain-profile <your-profile>"
            if sub_id
            else "verify keychain profile and Apple Notary Service connectivity"
        )
        raise RuntimeError(
            f"Apple notarization failed for {base} "
            f"(exit={res.returncode}, status={status or 'unknown'}, submissionId={sub_id or 'none'}; "
            f"inspect with: {hint})"
        )
    print(f"PASS  Apple notarization Accepted (submissionId={sub_id or 'ok'}): {base}")
    return sub_id


def staple_and_verify_dmg(dmg_path: str, secrets: tuple[str, ...]) -> None:
    base = os.path.basename(dmg_path)
    run_cmd(["xcrun", "stapler", "staple", "-q", dmg_path], secrets=secrets)
    run_cmd(["xcrun", "stapler", "validate", "-q", dmg_path], secrets=secrets)
    run_cmd(
        ["spctl", "-a", "-t", "open", "--context", "context:primary-signature", "-v", dmg_path],
        secrets=secrets,
    )
    print(f"PASS  stapler validate + spctl primary-signature accepted: {base}")


def build_updater_zip(
    *,
    staged_ime_app: str,
    out_zip: str,
    notary_profile: str | None,
    formal: bool,
    secrets: tuple[str, ...],
) -> tuple[bool, bool]:
    """Package Yiwei.app with ditto; when notarizing, submit zip, staple Yiwei.app, and re-zip."""
    if os.path.exists(out_zip):
        os.unlink(out_zip)
    run_cmd(["ditto", "-c", "-k", "--keepParent", staged_ime_app, out_zip], secrets=secrets)

    if formal and notary_profile:
        notarize_artifact(out_zip, notary_profile, secrets)
        run_cmd(["xcrun", "stapler", "staple", "-q", staged_ime_app], secrets=secrets)
        run_cmd(["xcrun", "stapler", "validate", "-q", staged_ime_app], secrets=secrets)
        run_cmd(["codesign", "--verify", "--deep", "--strict", staged_ime_app], secrets=secrets)
        os.unlink(out_zip)
        run_cmd(["ditto", "-c", "-k", "--keepParent", staged_ime_app, out_zip], secrets=secrets)
        print(f"PASS  rebuilt updater zip with offline stapled Yiwei.app: {os.path.basename(out_zip)}")
        return True, True

    print(f"PASS  built updater zip: {os.path.basename(out_zip)}")
    return False, False


def run_artifact_audit(
    repo_root: str,
    artifact_path: str,
    secrets: tuple[str, ...],
    formal: bool = True,
) -> None:
    audit_script = os.path.join(repo_root, "packaging", "audit_artifact.py")
    if not os.path.isfile(audit_script):
        print(
            f"INFO  packaging/audit_artifact.py not present; skipping external audit for "
            f"{os.path.basename(artifact_path)}"
        )
        return
    cmd = [sys.executable, audit_script, artifact_path]
    if not formal:
        cmd.append("--allow-adhoc")
    res = run_cmd(cmd, capture=True, secrets=secrets)
    if res.stdout:
        print(scrub_text(res.stdout.rstrip(), secrets))
    print(f"PASS  audit_artifact.py clean: {os.path.basename(artifact_path)}")


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        while True:
            chunk = fp.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def build_arg_parser(repo_default: str) -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Build signed & notarized macOS dual DMGs (and optional updater zip) for Yiwei_C"
    )
    parser.add_argument("--repo-root", default=repo_default, help="Yiwei_C repository root")
    parser.add_argument(
        "--build-dir",
        default=None,
        help="CMake build directory (default: <repo-root>/build)",
    )
    parser.add_argument(
        "--target",
        choices=("all", "ime", "tools"),
        default="all",
        help="Packaging target: all (dual DMG), ime, or tools (default: all)",
    )
    parser.add_argument(
        "--out-dir",
        default=None,
        help="Release output directory (default: <build-dir>/release)",
    )
    parser.add_argument(
        "--rime-root",
        default=None,
        help="Optional librime dist root passed through to tools/stage_mac_app.py",
    )
    parser.add_argument(
        "--sherpa-root",
        default=None,
        help="Optional sherpa-onnx SDK root passed through to tools/stage_mac_app.py",
    )
    parser.add_argument(
        "--sign-id",
        default=None,
        help="Developer ID Application identity (fallback: ENV YIWEI_SIGN_ID or env file)",
    )
    parser.add_argument(
        "--notary-profile",
        default=None,
        help="Apple notarytool keychain profile (fallback: ENV YIWEI_NOTARY_PROFILE or env file)",
    )
    parser.add_argument(
        "--env-file",
        default=None,
        help="Optional KEY=VALUE env file (default: auto-probe <repo-root>/local.env if present)",
    )
    parser.add_argument(
        "--allow-adhoc",
        action="store_true",
        help="Allow local development packaging with ad-hoc '-' signature (blocks notarization)",
    )
    parser.add_argument(
        "--with-updater-zip",
        action="store_true",
        help="Also output Yiwei-<ver>-macOS-<arch>.zip (ditto --keepParent; stapled when notarized)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate version, credentials, paths, and print redacted execution plan without building",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    repo_default = os.path.normpath(
        os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
    )
    parser = build_arg_parser(repo_default)
    args = parser.parse_args(argv)

    repo_root = os.path.abspath(args.repo_root)
    build_dir = os.path.abspath(args.build_dir or os.path.join(repo_root, "build"))
    out_dir = os.path.abspath(args.out_dir or os.path.join(build_dir, "release"))

    stage_script = os.path.join(repo_root, "tools", "stage_mac_app.py")
    ent_ime = os.path.join(repo_root, "packaging", "mac", "entitlements-ime.plist")
    ent_tools = os.path.join(repo_root, "packaging", "mac", "entitlements-tools.plist")
    for req_label, req_path in (
        ("stage_mac_app.py", stage_script),
        ("entitlements-ime.plist", ent_ime),
        ("entitlements-tools.plist", ent_tools),
    ):
        if not os.path.isfile(req_path):
            raise FileNotFoundError(f"required macOS packaging asset missing ({req_label}): {req_path}")

    sign_id, notary_profile, cred_src = resolve_credentials(
        repo_root=repo_root,
        cli_sign_id=args.sign_id,
        cli_notary_profile=args.notary_profile,
        env_file_arg=args.env_file,
        allow_adhoc=args.allow_adhoc,
    )
    formal = sign_id != "-"
    secrets = build_secret_scrub_list(sign_id, notary_profile)

    version = detect_and_verify_version(repo_root, args.target)
    arch, arch_src = detect_arch(build_dir, args.target, dry_run=args.dry_run)

    planned_outputs: list[str] = []
    if args.target in ("all", "ime"):
        planned_outputs.append(f"Yiwei-{version}-macOS-{arch}.dmg")
        if args.with_updater_zip:
            planned_outputs.append(f"Yiwei-{version}-macOS-{arch}.zip")
    if args.target in ("all", "tools"):
        planned_outputs.append(f"YiweiTools-{version}-macOS-{arch}.dmg")

    audit_present = os.path.isfile(os.path.join(repo_root, "packaging", "audit_artifact.py"))

    print(
        f"INFO  macOS package plan: version={version}, arch={arch} ({arch_src}), target={args.target}, "
        f"mode={'formal' if formal else 'ad-hoc'}, identity={redact_identity(sign_id)}, "
        f"notary={redact_notary_profile(notary_profile)} ({cred_src})"
    )
    print(f"INFO  planned artifacts: {', '.join(planned_outputs)}")

    if args.dry_run:
        print(
            f"PASS  dry-run validation complete "
            f"(entitlements=ok, audit_artifact={'present' if audit_present else 'absent'})"
        )
        return 0

    os.makedirs(out_dir, exist_ok=True)
    artifacts_report: list[dict[str, object]] = []

    with tempfile.TemporaryDirectory(prefix="yiwei_mac_pkg_") as tmp_dir:
        stage_dir = os.path.join(tmp_dir, "stage")
        os.makedirs(stage_dir, exist_ok=True)
        staged_ime = os.path.join(stage_dir, "Yiwei.app")
        staged_tools = os.path.join(stage_dir, "YiweiTools.app")

        stage_cmd = [
            sys.executable,
            stage_script,
            "--repo-root",
            repo_root,
            "--build-dir",
            build_dir,
            "--target",
            args.target,
            "--out-app",
            staged_ime,
            "--out-tools-app",
            staged_tools,
            "--sign",
            sign_id,
        ]
        if args.rime_root:
            stage_cmd.extend(["--rime-root", os.path.abspath(args.rime_root)])
        if args.sherpa_root:
            stage_cmd.extend(["--sherpa-root", os.path.abspath(args.sherpa_root)])
        if formal:
            stage_cmd.extend([
                "--timestamp",
                "--hardened-runtime",
                "--entitlements",
                ent_ime,
                "--tools-entitlements",
                ent_tools,
            ])

        stage_res = run_cmd(stage_cmd, capture=True, secrets=secrets)
        if stage_res.stdout:
            print(scrub_text(stage_res.stdout.rstrip(), secrets))

        if args.target in ("all", "ime"):
            verify_staged_app_signature(staged_ime, is_ime=True, formal=formal, secrets=secrets)
            ime_dmg = os.path.join(out_dir, f"Yiwei-{version}-macOS-{arch}.dmg")
            build_dmg(
                staged_app=staged_ime,
                dmg_stage_dir=os.path.join(tmp_dir, "dmg_ime"),
                out_dmg=ime_dmg,
                volname="一苇输入法",
                link_name="输入法",
                link_target="/Library/Input Methods",
                readme_text=IME_INSTALL_README,
                sign_id=sign_id,
                formal=formal,
                secrets=secrets,
            )
            ime_notarized = False
            ime_stapled = False
            if formal and notary_profile:
                notarize_artifact(ime_dmg, notary_profile, secrets)
                staple_and_verify_dmg(ime_dmg, secrets)
                ime_notarized = True
                ime_stapled = True
            run_artifact_audit(repo_root, ime_dmg, secrets, formal=formal)
            artifacts_report.append({
                "filename": os.path.basename(ime_dmg),
                "kind": "ime-dmg",
                "sha256": sha256_file(ime_dmg),
                "size_bytes": os.path.getsize(ime_dmg),
                "notarized": ime_notarized,
                "stapled": ime_stapled,
            })

            if args.with_updater_zip:
                ime_zip = os.path.join(out_dir, f"Yiwei-{version}-macOS-{arch}.zip")
                zip_notarized, zip_stapled = build_updater_zip(
                    staged_ime_app=staged_ime,
                    out_zip=ime_zip,
                    notary_profile=notary_profile,
                    formal=formal,
                    secrets=secrets,
                )
                run_artifact_audit(repo_root, ime_zip, secrets, formal=formal)
                artifacts_report.append({
                    "filename": os.path.basename(ime_zip),
                    "kind": "ime-updater-zip",
                    "sha256": sha256_file(ime_zip),
                    "size_bytes": os.path.getsize(ime_zip),
                    "notarized": zip_notarized,
                    "stapled": zip_stapled,
                })

        if args.target in ("all", "tools"):
            verify_staged_app_signature(staged_tools, is_ime=False, formal=formal, secrets=secrets)
            tools_dmg = os.path.join(out_dir, f"YiweiTools-{version}-macOS-{arch}.dmg")
            build_dmg(
                staged_app=staged_tools,
                dmg_stage_dir=os.path.join(tmp_dir, "dmg_tools"),
                out_dmg=tools_dmg,
                volname="一苇工具",
                link_name="应用程序",
                link_target="/Applications",
                readme_text=TOOLS_INSTALL_README,
                sign_id=sign_id,
                formal=formal,
                secrets=secrets,
            )
            tools_notarized = False
            tools_stapled = False
            if formal and notary_profile:
                notarize_artifact(tools_dmg, notary_profile, secrets)
                staple_and_verify_dmg(tools_dmg, secrets)
                tools_notarized = True
                tools_stapled = True
            run_artifact_audit(repo_root, tools_dmg, secrets, formal=formal)
            artifacts_report.append({
                "filename": os.path.basename(tools_dmg),
                "kind": "tools-dmg",
                "sha256": sha256_file(tools_dmg),
                "size_bytes": os.path.getsize(tools_dmg),
                "notarized": tools_notarized,
                "stapled": tools_stapled,
            })

    report = {
        "version": version,
        "arch": arch,
        "target": args.target,
        "signing_mode": "developer-id" if formal else "ad-hoc",
        "identity": redact_identity(sign_id),
        "notary_profile": redact_notary_profile(notary_profile if formal else None),
        "artifacts": artifacts_report,
    }
    report_path = os.path.join(out_dir, "mac-package-report.json")
    with open(report_path, "w", encoding="utf-8") as fp:
        json.dump(report, fp, ensure_ascii=False, indent=2)
        fp.write("\n")

    print("PASS  macOS packaging complete:")
    for item in artifacts_report:
        print(f"      {item['sha256']}  {item['filename']} ({item['size_bytes']} bytes)")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:  # noqa: BLE001
        print(f"FAIL  package_mac.py: {exc}", file=sys.stderr)
        sys.exit(1)
