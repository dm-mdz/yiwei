#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

# Yiwei Linux user-level uninstaller.
# Preserves user data directory (~/.local/share/yiwei/) and system keyring entries.

PREFIX="${HOME}/.local"
CONFIG_DIR="${XDG_CONFIG_HOME:-${HOME}/.config}"
REMOVE_SYSTEM_IBUS_XML=0
UNREGISTER_GNOME_SOURCE=1
GNOME_EXT_UUID="yiwei-candidate-style@yiwei.im"

usage() {
  cat <<'EOF'
Usage: uninstall.sh [options]

Options:
  --prefix <dir>              Installation prefix (default: $HOME/.local)
  --config-dir <dir>          User config directory (default: ${XDG_CONFIG_HOME:-$HOME/.config})
  --keep-gnome-input-source   Do not remove ('ibus', 'yiwei') from GNOME input-sources
  --system-ibus-xml           Also remove /usr/share/ibus/component/yiwei.xml (requires privileges)
  -h, --help                  Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --prefix)
      [[ $# -ge 2 ]] || { echo "error: --prefix requires a value" >&2; exit 2; }
      PREFIX="$2"
      shift 2
      ;;
    --config-dir)
      [[ $# -ge 2 ]] || { echo "error: --config-dir requires a value" >&2; exit 2; }
      CONFIG_DIR="$2"
      shift 2
      ;;
    --keep-gnome-input-source)
      UNREGISTER_GNOME_SOURCE=0
      shift
      ;;
    --system-ibus-xml)
      REMOVE_SYSTEM_IBUS_XML=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "error: unknown option: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

if [[ -d "${PREFIX}" ]]; then
  PREFIX="$(cd "${PREFIX}" && pwd)"
fi
if [[ -d "${CONFIG_DIR}" ]]; then
  CONFIG_DIR="$(cd "${CONFIG_DIR}" && pwd)"
fi

DEFAULT_PREFIX="$(cd "${HOME}" && printf '%s/.local' "$(pwd)")"
_XDG_RT="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
_DBUS_ADDR="${DBUS_SESSION_BUS_ADDRESS:-}"
if [[ -z "${_DBUS_ADDR}" && -S "${_XDG_RT}/bus" ]]; then
  _DBUS_ADDR="unix:path=${_XDG_RT}/bus"
fi

if [[ "${PREFIX}" == "${DEFAULT_PREFIX}" ]]; then
  if command -v gnome-extensions >/dev/null 2>&1; then
    XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
      gnome-extensions disable "${GNOME_EXT_UUID}" 2>/dev/null || true
  fi
  if command -v gsettings >/dev/null 2>&1 && command -v python3 >/dev/null 2>&1; then
    if XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
        gsettings list-schemas 2>/dev/null | grep -x 'org.gnome.shell' >/dev/null; then
      for _EXT_KEY in enabled-extensions disabled-extensions; do
        _CUR_EXT="$(XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
          gsettings get org.gnome.shell "${_EXT_KEY}" 2>/dev/null || true)"
        if [[ "${_CUR_EXT}" == *"'${GNOME_EXT_UUID}'"* ]]; then
          _FILTERED_EXT="$(python3 -c '
import ast, sys
raw = sys.argv[1].strip()
uuid = sys.argv[2]
if raw.startswith("@as "):
    raw = raw[len("@as "):]
items = [x for x in ast.literal_eval(raw) if x != uuid]
print("@as []" if not items else "[" + ", ".join(repr(x) for x in items) + "]")
' "${_CUR_EXT}" "${GNOME_EXT_UUID}" 2>/dev/null || true)"
          if [[ -n "${_FILTERED_EXT}" ]]; then
            XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
              gsettings set org.gnome.shell "${_EXT_KEY}" "${_FILTERED_EXT}" 2>/dev/null || true
          fi
        fi
      done
    fi
  fi
fi

rm -rf "${PREFIX}/share/gnome-shell/extensions/${GNOME_EXT_UUID}"

rm -f \
  "${PREFIX}/bin/yiwei_d" \
  "${PREFIX}/bin/yiwei_share_d" \
  "${PREFIX}/bin/yiwei_capture" \
  "${PREFIX}/bin/yiwei_tray" \
  "${PREFIX}/bin/yiwei-ctl" \
  "${PREFIX}/libexec/ibus-engine-yiwei" \
  "${PREFIX}/lib/yiwei/libsherpa-onnx-c-api.so" \
  "${PREFIX}/lib/yiwei/libonnxruntime.so" \
  "${PREFIX}/lib/yiwei/libonnxruntime_providers_shared.so" \
  "${PREFIX}/share/icons/hicolor/scalable/apps/yiwei-tray-dark.svg" \
  "${PREFIX}/share/icons/hicolor/scalable/apps/yiwei-tray-light.svg" \
  "${PREFIX}/share/icons/hicolor/scalable/apps/yiwei-tray-symbolic.svg" \
  "${PREFIX}/share/yiwei/yiwei-tray-dark.svg" \
  "${PREFIX}/share/yiwei/yiwei-tray-light.svg" \
  "${PREFIX}/share/yiwei/yiwei-tray-symbolic.svg" \
  "${PREFIX}/share/yiwei/icons/yiwei-tray-dark.svg" \
  "${PREFIX}/share/yiwei/icons/yiwei-tray-light.svg" \
  "${PREFIX}/share/yiwei/icons/yiwei-tray-symbolic.svg" \
  "${PREFIX}/share/applications/yiwei-tray.desktop" \
  "${PREFIX}/share/ibus/component/yiwei.xml" \
  "${CONFIG_DIR}/autostart/yiwei-tray.desktop" \
  "${CONFIG_DIR}/environment.d/yiwei-ibus.conf" \
  "${CONFIG_DIR}/systemd/user/yiwei-daemon.service"

for _so_ver in \
  "${PREFIX}/lib/yiwei/libsherpa-onnx-c-api.so."* \
  "${PREFIX}/lib/yiwei/libonnxruntime.so."* \
  "${PREFIX}/lib/yiwei/libonnxruntime_providers_shared.so."*; do
  if [[ -e "${_so_ver}" || -L "${_so_ver}" ]]; then
    rm -f "${_so_ver}"
  fi
done
rmdir "${PREFIX}/lib/yiwei" 2>/dev/null || true
rmdir "${PREFIX}/share/yiwei/icons" 2>/dev/null || true
rm -rf "${PREFIX}/share/yiwei/rime"

if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -f -t "${PREFIX}/share/icons/hicolor" 2>/dev/null || true
fi

if [[ "${REMOVE_SYSTEM_IBUS_XML}" -eq 1 && -f "/usr/share/ibus/component/yiwei.xml" ]]; then
  if [[ -w "/usr/share/ibus/component/yiwei.xml" || -w "/usr/share/ibus/component" ]]; then
    rm -f "/usr/share/ibus/component/yiwei.xml"
  else
    sudo rm -f "/usr/share/ibus/component/yiwei.xml"
  fi
fi

if [[ "${PREFIX}" == "${DEFAULT_PREFIX}" ]] && command -v ibus >/dev/null 2>&1; then
  ibus write-cache || true
fi

if [[ "${UNREGISTER_GNOME_SOURCE}" -eq 1 && "${PREFIX}" == "${DEFAULT_PREFIX}" ]] && \
    command -v gsettings >/dev/null 2>&1 && command -v python3 >/dev/null 2>&1; then
  if XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
      gsettings list-schemas 2>/dev/null | grep -x 'org.gnome.desktop.input-sources' >/dev/null; then
    _CUR_SRC="$(XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
      gsettings get org.gnome.desktop.input-sources sources 2>/dev/null || true)"
    if [[ "${_CUR_SRC}" == *"('ibus', 'yiwei')"* ]]; then
      _FILTERED="$(python3 -c '
import ast, sys
raw = sys.argv[1].strip()
if raw.startswith("@a(ss) "):
    raw = raw[len("@a(ss) "):]
items = [x for x in ast.literal_eval(raw) if x != ("ibus", "yiwei")]
print("[" + ", ".join(f"(\x27{a}\x27, \x27{b}\x27)" for a, b in items) + "]")
' "${_CUR_SRC}" 2>/dev/null || true)"
      if [[ -n "${_FILTERED}" ]]; then
        XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
          gsettings set org.gnome.desktop.input-sources sources "${_FILTERED}" 2>/dev/null || true
      fi
    fi
  fi
fi

echo "一苇 Linux 用户级程序已卸载（已保留用户数据目录 ${PREFIX}/share/yiwei/ 与系统钥匙串凭据）。"
