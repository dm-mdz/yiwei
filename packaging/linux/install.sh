#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

# Yiwei Linux user-level installer (zero root by default).

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT=""
BUNDLE_MODE=0

BUILD_DIR=""
PREFIX="${HOME}/.local"
CONFIG_DIR="${XDG_CONFIG_HOME:-${HOME}/.config}"
INSTALL_SYSTEM_IBUS_XML=0
INSTALL_AUTOSTART=1
REGISTER_GNOME_SOURCE=1
INSTALL_GNOME_EXTENSION=1
RESTART_DAEMON=1
SKIP_LDD_CHECK=0
GNOME_EXT_UUID="yiwei-candidate-style@yiwei.im"

usage() {
  cat <<'EOF'
Usage: install.sh [options]

Modes:
  Release tarball mode:  Run ./install.sh directly when bin/yiwei_d sits next to install.sh
  Source build mode:     Pass --build-dir <dir> (or run inside repo with <repo>/build present)

Options:
  --build-dir <dir>         CMake build directory containing compiled binaries (forces source mode)
  --prefix <dir>            Installation prefix (default: $HOME/.local)
  --config-dir <dir>        User config directory (default: ${XDG_CONFIG_HOME:-$HOME/.config})
  --no-autostart            Skip installing ~/.config/autostart/yiwei-tray.desktop
  --no-gnome-input-source   Skip adding ('ibus', 'yiwei') to GNOME input-sources
  --no-gnome-extension      Skip installing/enabling Yiwei GNOME Shell candidate style extension
  --no-restart              Skip restarting running yiwei_d after upgrading binaries
  --skip-ldd-check          Skip post-install ldd runtime shared library check
  --system-ibus-xml         Also copy expanded yiwei.xml to /usr/share/ibus/component/ (requires privileges)
  -h, --help                Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir)
      [[ $# -ge 2 ]] || { echo "error: --build-dir requires a value" >&2; exit 2; }
      BUILD_DIR="$2"
      shift 2
      ;;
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
    --no-autostart)
      INSTALL_AUTOSTART=0
      shift
      ;;
    --no-gnome-input-source)
      REGISTER_GNOME_SOURCE=0
      shift
      ;;
    --no-gnome-extension)
      INSTALL_GNOME_EXTENSION=0
      shift
      ;;
    --no-restart)
      RESTART_DAEMON=0
      shift
      ;;
    --skip-ldd-check)
      SKIP_LDD_CHECK=1
      shift
      ;;
    --system-ibus-xml)
      INSTALL_SYSTEM_IBUS_XML=1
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

if [[ -z "${BUILD_DIR}" && -f "${SCRIPT_DIR}/bin/yiwei_d" ]]; then
  BUNDLE_MODE=1
else
  BUNDLE_MODE=0
  REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
  if [[ -z "${BUILD_DIR}" ]]; then
    if [[ -d "${REPO_ROOT}/build" ]]; then
      BUILD_DIR="${REPO_ROOT}/build"
    else
      echo "error: --build-dir is required (or run install.sh inside an extracted Yiwei release tarball)" >&2
      exit 2
    fi
  fi
  if [[ ! -d "${BUILD_DIR}" ]]; then
    echo "error: build directory not found: ${BUILD_DIR}" >&2
    exit 2
  fi
  BUILD_DIR="$(cd "${BUILD_DIR}" && pwd)"
fi

mkdir -p "${PREFIX}" "${CONFIG_DIR}"
PREFIX="$(cd "${PREFIX}" && pwd)"
CONFIG_DIR="$(cd "${CONFIG_DIR}" && pwd)"

find_bin() {
  local name="$1"
  shift
  local cand
  for cand in "$@"; do
    if [[ -x "${cand}" && -f "${cand}" ]]; then
      printf '%s\n' "${cand}"
      return 0
    fi
  done
  if [[ "${BUNDLE_MODE}" -eq 1 ]]; then
    echo "error: bundled binary '${name}' not found under ${SCRIPT_DIR}" >&2
  else
    echo "error: built binary '${name}' not found under ${BUILD_DIR}" >&2
  fi
  return 1
}

resolve_template() {
  local name="$1"
  if [[ "${BUNDLE_MODE}" -eq 1 ]]; then
    if [[ -f "${SCRIPT_DIR}/templates/${name}" ]]; then
      printf '%s\n' "${SCRIPT_DIR}/templates/${name}"
      return 0
    elif [[ -f "${SCRIPT_DIR}/${name}" ]]; then
      printf '%s\n' "${SCRIPT_DIR}/${name}"
      return 0
    fi
  else
    if [[ -f "${SCRIPT_DIR}/${name}" ]]; then
      printf '%s\n' "${SCRIPT_DIR}/${name}"
      return 0
    elif [[ -f "${SCRIPT_DIR}/templates/${name}" ]]; then
      printf '%s\n' "${SCRIPT_DIR}/templates/${name}"
      return 0
    fi
  fi
  echo "error: missing template '${name}' under ${SCRIPT_DIR}" >&2
  return 1
}

is_elf_binary() {
  local target="$1"
  [[ -f "${target}" ]] || return 1
  local magic
  magic="$(LC_ALL=C od -An -tx1 -N4 "${target}" 2>/dev/null | tr -d ' \t\r\n' || true)"
  [[ "${magic}" == "7f454c46" ]]
}

sed_escape() {
  printf '%s' "$1" | sed -e 's/[\/&|]/\\&/g'
}

install_bin_if_changed() {
  local src="$1"
  local dst="$2"
  if [[ -f "${dst}" && -x "${dst}" ]] && cmp -s "${src}" "${dst}"; then
    chmod 0755 "${dst}"
    return 0
  fi
  install -m 0755 "${src}" "${dst}"
}

find_optional_bin() {
  local cand
  for cand in "$@"; do
    if [[ -x "${cand}" && -f "${cand}" ]]; then
      printf '%s\n' "${cand}"
      return 0
    fi
  done
  return 0
}

if [[ "${BUNDLE_MODE}" -eq 1 ]]; then
  INSTALL_MODE_LABEL="tarball 发行包 (${SCRIPT_DIR})"
  BIN_DAEMON="$(find_bin yiwei_d "${SCRIPT_DIR}/bin/yiwei_d")"
  BIN_SHARE="$(find_bin yiwei_share_d "${SCRIPT_DIR}/bin/yiwei_share_d")"
  BIN_CAPTURE="$(find_optional_bin "${SCRIPT_DIR}/bin/yiwei_capture")"
  BIN_TRAY="$(find_bin yiwei_tray "${SCRIPT_DIR}/bin/yiwei_tray")"
  BIN_CTL="$(find_bin yiwei-ctl "${SCRIPT_DIR}/bin/yiwei-ctl")"
  BIN_IBUS="$(find_bin ibus-engine-yiwei "${SCRIPT_DIR}/libexec/ibus-engine-yiwei" "${SCRIPT_DIR}/bin/ibus-engine-yiwei")"
  ASSETS_DIR="${SCRIPT_DIR}/share/yiwei/icons"
  RIME_SRC_DIR="${SCRIPT_DIR}/share/yiwei/rime"
  GNOME_EXT_SRC_DIR="${SCRIPT_DIR}/share/gnome-shell/extensions/${GNOME_EXT_UUID}"
  PRIVATE_LIB_SRC_DIR="${SCRIPT_DIR}/lib/yiwei"
  PRIVATE_LIB_WHITELIST_ONLY=0
else
  INSTALL_MODE_LABEL="源码构建目录 (${BUILD_DIR})"
  BIN_DAEMON="$(find_bin yiwei_d "${BUILD_DIR}/src/yiwei_d" "${BUILD_DIR}/yiwei_d")"
  BIN_SHARE="$(find_bin yiwei_share_d "${BUILD_DIR}/src/yiwei_share_d" "${BUILD_DIR}/yiwei_share_d")"
  BIN_CAPTURE="$(find_optional_bin "${BUILD_DIR}/src/yiwei_capture" "${BUILD_DIR}/yiwei_capture")"
  BIN_TRAY="$(find_bin yiwei_tray "${BUILD_DIR}/shell/linux/tray/yiwei_tray" "${BUILD_DIR}/yiwei_tray")"
  BIN_CTL="$(find_bin yiwei-ctl "${BUILD_DIR}/shell/linux/yiwei-ctl" "${BUILD_DIR}/yiwei-ctl")"
  BIN_IBUS="$(find_bin ibus-engine-yiwei "${BUILD_DIR}/shell/linux/ibus/ibus-engine-yiwei" "${BUILD_DIR}/ibus-engine-yiwei")"
  ASSETS_DIR="${REPO_ROOT}/shell/linux/assets"
  RIME_SRC_DIR="${BUILD_DIR}/data/rime"
  GNOME_EXT_SRC_DIR="${REPO_ROOT}/shell/linux/gnome-extension/${GNOME_EXT_UUID}"
  PRIVATE_LIB_SRC_DIR=""
  PRIVATE_LIB_WHITELIST_ONLY=0
  if [[ -d "${BUILD_DIR}/lib/yiwei" ]]; then
    PRIVATE_LIB_SRC_DIR="${BUILD_DIR}/lib/yiwei"
  elif [[ -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    _CMAKE_SHERPA_ROOT="$(sed -n 's/^YW_SHERPA_ROOT:[^=]*=//p' "${BUILD_DIR}/CMakeCache.txt" | head -n 1 || true)"
    if [[ -n "${_CMAKE_SHERPA_ROOT}" && -d "${_CMAKE_SHERPA_ROOT}/lib" ]]; then
      PRIVATE_LIB_SRC_DIR="${_CMAKE_SHERPA_ROOT}/lib"
      PRIVATE_LIB_WHITELIST_ONLY=1
    fi
  fi
fi

BIN_DIR="${PREFIX}/bin"
LIBEXEC_DIR="${PREFIX}/libexec"
LIB_YIWEI_DIR="${PREFIX}/lib/yiwei"
ICON_HICOLOR_DIR="${PREFIX}/share/icons/hicolor/scalable/apps"
SHARE_YIWEI_DIR="${PREFIX}/share/yiwei"
SHARE_YIWEI_ICONS_DIR="${SHARE_YIWEI_DIR}/icons"
SHARE_YIWEI_RIME_DIR="${SHARE_YIWEI_DIR}/rime"
APPS_DIR="${PREFIX}/share/applications"
IBUS_COMP_DIR="${PREFIX}/share/ibus/component"
GNOME_EXT_DST_DIR="${PREFIX}/share/gnome-shell/extensions/${GNOME_EXT_UUID}"
ENV_D_DIR="${CONFIG_DIR}/environment.d"
AUTOSTART_DIR="${CONFIG_DIR}/autostart"
SYSTEMD_USER_DIR="${CONFIG_DIR}/systemd/user"

install -d -m 0755 \
  "${BIN_DIR}" \
  "${LIBEXEC_DIR}" \
  "${ICON_HICOLOR_DIR}" \
  "${SHARE_YIWEI_DIR}" \
  "${SHARE_YIWEI_ICONS_DIR}" \
  "${APPS_DIR}" \
  "${IBUS_COMP_DIR}" \
  "${ENV_D_DIR}" \
  "${SYSTEMD_USER_DIR}"

install_bin_if_changed "${BIN_DAEMON}" "${BIN_DIR}/yiwei_d"
install_bin_if_changed "${BIN_SHARE}" "${BIN_DIR}/yiwei_share_d"
CAPTURE_STATUS="未发现 yiwei_capture（已跳过）"
if [[ -n "${BIN_CAPTURE}" ]]; then
  install_bin_if_changed "${BIN_CAPTURE}" "${BIN_DIR}/yiwei_capture"
  CAPTURE_STATUS="${BIN_DIR}/yiwei_capture"
fi
install_bin_if_changed "${BIN_TRAY}" "${BIN_DIR}/yiwei_tray"
install_bin_if_changed "${BIN_CTL}" "${BIN_DIR}/yiwei-ctl"
install_bin_if_changed "${BIN_IBUS}" "${LIBEXEC_DIR}/ibus-engine-yiwei"

LIB_YIWEI_STATUS="未附带私有 SDK 动态库（已跳过）"
if [[ -n "${PRIVATE_LIB_SRC_DIR}" && -d "${PRIVATE_LIB_SRC_DIR}" ]]; then
  _LIB_COPIED=0
  for _so_src in "${PRIVATE_LIB_SRC_DIR}"/*.so*; do
    [[ -e "${_so_src}" || -L "${_so_src}" ]] || continue
    _so_base="$(basename "${_so_src}")"
    if [[ "${_so_base}" == libsherpa-onnx-cxx-api.so* ]]; then
      continue
    fi
    if [[ "${PRIVATE_LIB_WHITELIST_ONLY}" -eq 1 ]]; then
      case "${_so_base}" in
        libsherpa-onnx-c-api.so|libsherpa-onnx-c-api.so.*|libonnxruntime.so|libonnxruntime.so.*|libonnxruntime_providers_shared.so|libonnxruntime_providers_shared.so.*)
          ;;
        *)
          continue
          ;;
      esac
    fi
    if [[ "${_LIB_COPIED}" -eq 0 ]]; then
      install -d -m 0755 "${LIB_YIWEI_DIR}"
    fi
    if [[ -L "${_so_src}" ]]; then
      ln -sfn "$(readlink "${_so_src}")" "${LIB_YIWEI_DIR}/${_so_base}"
      _LIB_COPIED=$((_LIB_COPIED + 1))
    elif [[ -f "${_so_src}" ]]; then
      install_bin_if_changed "${_so_src}" "${LIB_YIWEI_DIR}/${_so_base}"
      _LIB_COPIED=$((_LIB_COPIED + 1))
    fi
  done
  if [[ "${_LIB_COPIED}" -gt 0 ]]; then
    LIB_YIWEI_STATUS="已安装 ${_LIB_COPIED} 个私有 SDK 库至 ${LIB_YIWEI_DIR}"
  fi
fi

for svg in yiwei-tray-dark.svg yiwei-tray-light.svg yiwei-tray-symbolic.svg; do
  if [[ ! -f "${ASSETS_DIR}/${svg}" ]]; then
    echo "error: missing icon asset ${ASSETS_DIR}/${svg}" >&2
    exit 1
  fi
  install -m 0644 "${ASSETS_DIR}/${svg}" "${ICON_HICOLOR_DIR}/${svg}"
  install -m 0644 "${ASSETS_DIR}/${svg}" "${SHARE_YIWEI_DIR}/${svg}"
  install -m 0644 "${ASSETS_DIR}/${svg}" "${SHARE_YIWEI_ICONS_DIR}/${svg}"
done
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
  gtk-update-icon-cache -f -t "${PREFIX}/share/icons/hicolor" 2>/dev/null || true
fi

DAEMON_ARGS=""
RIME_STATUS="未发现 Rime 词库目录（已跳过）"
if [[ -d "${RIME_SRC_DIR}" ]]; then
  _RIME_COPIED=0
  for _rime_file in default.yaml yiwei.dict.yaml yiwei.schema.yaml; do
    if [[ -f "${RIME_SRC_DIR}/${_rime_file}" ]]; then
      if [[ "${_RIME_COPIED}" -eq 0 ]]; then
        install -d -m 0755 "${SHARE_YIWEI_RIME_DIR}"
      fi
      install -m 0644 "${RIME_SRC_DIR}/${_rime_file}" "${SHARE_YIWEI_RIME_DIR}/${_rime_file}"
      _RIME_COPIED=$((_RIME_COPIED + 1))
    elif [[ "${BUNDLE_MODE}" -eq 1 ]]; then
      echo "error: missing required Rime core file ${RIME_SRC_DIR}/${_rime_file}" >&2
      exit 1
    fi
  done
  if [[ "${_RIME_COPIED}" -gt 0 ]]; then
    DAEMON_ARGS=" --rime-dir ${SHARE_YIWEI_RIME_DIR}"
    RIME_STATUS="已安装 ${_RIME_COPIED}/3 份核心词库至 ${SHARE_YIWEI_RIME_DIR}"
  fi
elif [[ "${BUNDLE_MODE}" -eq 1 ]]; then
  echo "error: missing Rime data directory ${RIME_SRC_DIR}" >&2
  exit 1
fi

ABS_IBUS_EXEC="${LIBEXEC_DIR}/ibus-engine-yiwei"
ABS_TRAY_EXEC="${BIN_DIR}/yiwei_tray"
ABS_DAEMON_EXEC="${BIN_DIR}/yiwei_d"
ABS_ICON_PATH="${ICON_HICOLOR_DIR}/yiwei-tray-dark.svg"

ESC_IBUS_EXEC="$(sed_escape "${ABS_IBUS_EXEC}")"
ESC_TRAY_EXEC="$(sed_escape "${ABS_TRAY_EXEC}")"
ESC_DAEMON_EXEC="$(sed_escape "${ABS_DAEMON_EXEC}")"
ESC_DAEMON_ARGS="$(sed_escape "${DAEMON_ARGS}")"
ESC_ICON_PATH="$(sed_escape "${ABS_ICON_PATH}")"

TPL_IBUS_XML="$(resolve_template yiwei.xml.in)"
TPL_DESKTOP="$(resolve_template yiwei-tray.desktop.in)"
TPL_SERVICE="$(resolve_template yiwei-daemon.service.in)"

IBUS_XML_OUT="${IBUS_COMP_DIR}/yiwei.xml"
sed \
  -e "s|@YW_IBUS_ENGINE_EXEC@|${ESC_IBUS_EXEC}|g" \
  -e "s|@YW_ICON_PATH@|${ESC_ICON_PATH}|g" \
  "${TPL_IBUS_XML}" > "${IBUS_XML_OUT}"
chmod 0644 "${IBUS_XML_OUT}"

DESKTOP_OUT="${APPS_DIR}/yiwei-tray.desktop"
sed \
  -e "s|@YW_TRAY_EXEC@|${ESC_TRAY_EXEC}|g" \
  -e "s|@YW_ICON_PATH@|${ESC_ICON_PATH}|g" \
  "${TPL_DESKTOP}" > "${DESKTOP_OUT}"
chmod 0644 "${DESKTOP_OUT}"

if [[ "${INSTALL_AUTOSTART}" -eq 1 ]]; then
  install -d -m 0755 "${AUTOSTART_DIR}"
  install -m 0644 "${DESKTOP_OUT}" "${AUTOSTART_DIR}/yiwei-tray.desktop"
fi

GNOME_EXT_STATUS="已跳过（--no-gnome-extension）"
if [[ "${INSTALL_GNOME_EXTENSION}" -eq 1 ]]; then
  install -d -m 0755 "${GNOME_EXT_DST_DIR}"
  for ext_file in metadata.json extension.js ctl.js tray.js voicebar.js orb.js toolboxMenu.js stylesheet.css; do
    if [[ ! -f "${GNOME_EXT_SRC_DIR}/${ext_file}" ]]; then
      echo "error: missing GNOME extension asset ${GNOME_EXT_SRC_DIR}/${ext_file}" >&2
      exit 1
    fi
    install -m 0644 "${GNOME_EXT_SRC_DIR}/${ext_file}" "${GNOME_EXT_DST_DIR}/${ext_file}"
  done
  if [[ -f "${GNOME_EXT_SRC_DIR}/yiwei-tray-symbolic.svg" ]]; then
    install -m 0644 "${GNOME_EXT_SRC_DIR}/yiwei-tray-symbolic.svg" "${GNOME_EXT_DST_DIR}/yiwei-tray-symbolic.svg"
  else
    install -m 0644 "${ASSETS_DIR}/yiwei-tray-symbolic.svg" "${GNOME_EXT_DST_DIR}/yiwei-tray-symbolic.svg"
  fi
  GNOME_EXT_STATUS="已安装至 ${GNOME_EXT_DST_DIR}（非默认前缀，未修改 GNOME enabled-extensions）"
fi

SERVICE_OUT="${SYSTEMD_USER_DIR}/yiwei-daemon.service"
sed \
  -e "s|@YW_DAEMON_EXEC@|${ESC_DAEMON_EXEC}|g" \
  -e "s|@YW_DAEMON_ARGS@|${ESC_DAEMON_ARGS}|g" \
  "${TPL_SERVICE}" > "${SERVICE_OUT}"
chmod 0644 "${SERVICE_OUT}"

ENV_CONF_OUT="${ENV_D_DIR}/yiwei-ibus.conf"
cat > "${ENV_CONF_OUT}" <<EOF
IBUS_COMPONENT_PATH=${IBUS_COMP_DIR}:/usr/share/ibus/component
EOF
chmod 0644 "${ENV_CONF_OUT}"

if [[ "${INSTALL_SYSTEM_IBUS_XML}" -eq 1 ]]; then
  SYS_IBUS_DIR="/usr/share/ibus/component"
  if [[ -w "${SYS_IBUS_DIR}" ]]; then
    install -m 0644 "${IBUS_XML_OUT}" "${SYS_IBUS_DIR}/yiwei.xml"
  else
    sudo install -m 0644 "${IBUS_XML_OUT}" "${SYS_IBUS_DIR}/yiwei.xml"
  fi
  echo "已安装系统级 IBus 组件声明：${SYS_IBUS_DIR}/yiwei.xml"
fi

GNOME_SOURCE_STATUS="已跳过（非默认前缀或显式关闭）"
DEFAULT_PREFIX="$(cd "${HOME}" && printf '%s/.local' "$(pwd)")"
DEFAULT_CONFIG_DIR="${XDG_CONFIG_HOME:-${HOME}/.config}"
if [[ -d "${DEFAULT_CONFIG_DIR}" ]]; then
  DEFAULT_CONFIG_DIR="$(cd "${DEFAULT_CONFIG_DIR}" && pwd)"
fi
_XDG_RT="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
_DBUS_ADDR="${DBUS_SESSION_BUS_ADDRESS:-}"
if [[ -z "${_DBUS_ADDR}" && -S "${_XDG_RT}/bus" ]]; then
  _DBUS_ADDR="unix:path=${_XDG_RT}/bus"
fi

if [[ "${PREFIX}" == "${DEFAULT_PREFIX}" ]] && command -v ibus >/dev/null 2>&1; then
  IBUS_COMPONENT_PATH="${IBUS_COMP_DIR}:/usr/share/ibus/component" ibus write-cache || true
fi

if [[ "${REGISTER_GNOME_SOURCE}" -eq 1 && "${PREFIX}" == "${DEFAULT_PREFIX}" ]]; then
  if command -v gsettings >/dev/null 2>&1; then
    if XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
        gsettings list-schemas 2>/dev/null | grep -x 'org.gnome.desktop.input-sources' >/dev/null; then
      if _CUR_SRC="$(XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
          gsettings get org.gnome.desktop.input-sources sources 2>/dev/null)"; then
        if [[ "${_CUR_SRC}" == *"('ibus', 'yiwei')"* ]]; then
          GNOME_SOURCE_STATUS="已存在 ('ibus', 'yiwei')"
        else
          _TRIM_SRC="${_CUR_SRC#@a(ss) }"
          if [[ "${_TRIM_SRC}" == "[]" ]]; then
            _NEW_SRC="[('ibus', 'yiwei')]"
          elif [[ "${_TRIM_SRC}" == "["*"]" ]]; then
            _NEW_SRC="${_TRIM_SRC%]}, ('ibus', 'yiwei')]"
          else
            _NEW_SRC=""
          fi
          if [[ -n "${_NEW_SRC}" ]] && \
              XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
              gsettings set org.gnome.desktop.input-sources sources "${_NEW_SRC}" 2>/dev/null; then
            GNOME_SOURCE_STATUS="已自动注册 ('ibus', 'yiwei')"
          else
            GNOME_SOURCE_STATUS="未自动写入（当前无可用 GNOME 会话，请登录后手动添加或重跑 install.sh）"
          fi
        fi
      else
        GNOME_SOURCE_STATUS="未自动写入（无法读取现有 GNOME 输入源，避免覆盖原配置）"
      fi
    else
      GNOME_SOURCE_STATUS="已跳过（未检测到 GNOME input-sources schema）"
    fi
  else
    GNOME_SOURCE_STATUS="已跳过（未安装 gsettings）"
  fi
fi

if [[ "${INSTALL_GNOME_EXTENSION}" -eq 1 && "${PREFIX}" == "${DEFAULT_PREFIX}" ]]; then
  if command -v gsettings >/dev/null 2>&1; then
    if XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
        gsettings list-schemas 2>/dev/null | grep -x 'org.gnome.shell' >/dev/null; then
      _EXT_ENABLED_OK=0
      if _CUR_EXT="$(XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
          gsettings get org.gnome.shell enabled-extensions 2>/dev/null)"; then
        if [[ "${_CUR_EXT}" == *"'${GNOME_EXT_UUID}'"* ]]; then
          _EXT_ENABLED_OK=1
          GNOME_EXT_STATUS="已安装且已启用（${GNOME_EXT_UUID}）"
        else
          _TRIM_EXT="${_CUR_EXT#@as }"
          if [[ "${_TRIM_EXT}" == "[]" ]]; then
            _NEW_EXT="['${GNOME_EXT_UUID}']"
          elif [[ "${_TRIM_EXT}" == "["*"]" ]]; then
            _NEW_EXT="${_TRIM_EXT%]}, '${GNOME_EXT_UUID}']"
          else
            _NEW_EXT=""
          fi
          if [[ -n "${_NEW_EXT}" ]] && \
              XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
              gsettings set org.gnome.shell enabled-extensions "${_NEW_EXT}" 2>/dev/null; then
            _EXT_ENABLED_OK=1
            GNOME_EXT_STATUS="已安装并自动写入 enabled-extensions（${GNOME_EXT_UUID}）"
          else
            GNOME_EXT_STATUS="已安装至 ${GNOME_EXT_DST_DIR}（无法写入 enabled-extensions，请登录后启用）"
          fi
        fi
      else
        GNOME_EXT_STATUS="已安装至 ${GNOME_EXT_DST_DIR}（无法读取 enabled-extensions）"
      fi

      if _CUR_DIS="$(XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
          gsettings get org.gnome.shell disabled-extensions 2>/dev/null)"; then
        if [[ "${_CUR_DIS}" == *"'${GNOME_EXT_UUID}'"* ]] && command -v python3 >/dev/null 2>&1; then
          _FILTERED_DIS="$(python3 -c '
import ast, sys
raw = sys.argv[1].strip()
uuid = sys.argv[2]
if raw.startswith("@as "):
    raw = raw[len("@as "):]
items = [x for x in ast.literal_eval(raw) if x != uuid]
print("@as []" if not items else "[" + ", ".join(repr(x) for x in items) + "]")
' "${_CUR_DIS}" "${GNOME_EXT_UUID}" 2>/dev/null || true)"
          if [[ -n "${_FILTERED_DIS}" ]]; then
            XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
              gsettings set org.gnome.shell disabled-extensions "${_FILTERED_DIS}" 2>/dev/null || true
          fi
        fi
      fi

      if command -v gnome-extensions >/dev/null 2>&1; then
        if XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
            gnome-extensions enable "${GNOME_EXT_UUID}" 2>/dev/null; then
          if [[ "${_EXT_ENABLED_OK}" -eq 0 ]]; then
            GNOME_EXT_STATUS="已安装并经 gnome-extensions 启用（${GNOME_EXT_UUID}）"
          fi
        fi
      fi
    else
      GNOME_EXT_STATUS="已安装至 ${GNOME_EXT_DST_DIR}（未检测到 org.gnome.shell schema）"
    fi
  else
    GNOME_EXT_STATUS="已安装至 ${GNOME_EXT_DST_DIR}（未安装 gsettings）"
  fi
fi

is_old_yiwei_daemon_exe() {
  local exe="$1"
  if [[ "${exe}" == "${ABS_DAEMON_EXEC}" || "${exe}" == "${ABS_DAEMON_EXEC} (deleted)" ]]; then
    return 0
  fi
  if [[ "${PREFIX}" == "${DEFAULT_PREFIX}" && ( "${exe}" == */yiwei_d || "${exe}" == */"yiwei_d (deleted)" ) ]]; then
    return 0
  fi
  return 1
}

wait_pids_exit() {
  local max_ticks="$1"
  shift
  local tick=0
  local alive=0
  local pid=""
  while [[ "${tick}" -lt "${max_ticks}" ]]; do
    alive=0
    for pid in "$@"; do
      if kill -0 "${pid}" 2>/dev/null; then
        alive=1
        break
      fi
    done
    if [[ "${alive}" -eq 0 ]]; then
      return 0
    fi
    sleep 0.1
    tick=$((tick + 1))
  done
  return 1
}

LDD_CHECK_STATUS="已跳过（--skip-ldd-check）"
if [[ "${SKIP_LDD_CHECK}" -eq 0 ]]; then
  if ! command -v ldd >/dev/null 2>&1; then
    LDD_CHECK_STATUS="已跳过（当前系统未提供 ldd）"
  else
    _LDD_BINS=("${BIN_DIR}/yiwei_d" "${BIN_DIR}/yiwei_tray" "${LIBEXEC_DIR}/ibus-engine-yiwei" "${BIN_DIR}/yiwei_share_d" "${BIN_DIR}/yiwei-ctl")
    if [[ -n "${BIN_CAPTURE}" && -f "${BIN_DIR}/yiwei_capture" ]]; then
      _LDD_BINS+=("${BIN_DIR}/yiwei_capture")
    fi
    _LDD_CHECKED=0
    _LDD_MISSING=()
    for _bin in "${_LDD_BINS[@]}"; do
      if ! is_elf_binary "${_bin}"; then
        continue
      fi
      _LDD_CHECKED=$((_LDD_CHECKED + 1))
      _ldd_out="$(LC_ALL=C ldd "${_bin}" 2>&1 || true)"
      while IFS= read -r _line; do
        if [[ "${_line}" == *"not found"* ]]; then
          _lib_name="$(printf '%s' "${_line}" | awk '{print $1}')"
          _LDD_MISSING+=("$(basename "${_bin}"): ${_lib_name}")
        fi
      done <<< "${_ldd_out}"
    done

    if [[ "${#_LDD_MISSING[@]}" -gt 0 ]]; then
      echo "error: 检测到缺失运行时共享库，安装已中止：" >&2
      for _m in "${_LDD_MISSING[@]}"; do
        echo "  - ${_m} (not found)" >&2
      done
      echo "" >&2
      echo "请安装系统运行时依赖后重试（测试沙箱可传 --skip-ldd-check）：" >&2
      echo "  Ubuntu / Debian:" >&2
      echo "    sudo apt install librime1 libgtk-4-1 libibus-1.0-5 libcurl4 libsecret-1-0 ibus" >&2
      echo "  Fedora:" >&2
      echo "    sudo dnf install librime gtk4 ibus-libs libcurl libsecret ibus" >&2
      exit 1
    elif [[ "${_LDD_CHECKED}" -eq 0 ]]; then
      LDD_CHECK_STATUS="已跳过（未检测到 ELF 动态可执行文件）"
    else
      LDD_CHECK_STATUS="通过（已检查 ${_LDD_CHECKED} 个 ELF 二进制，0 缺库）"
    fi
  fi
fi

DAEMON_RESTART_STATUS="已跳过（--no-restart）"
if [[ "${RESTART_DAEMON}" -eq 1 ]]; then
  _SYSTEMD_RESTARTED=0
  if [[ "${PREFIX}" == "${DEFAULT_PREFIX}" && "${CONFIG_DIR}" == "${DEFAULT_CONFIG_DIR}" ]] && \
      command -v systemctl >/dev/null 2>&1 && [[ -S "${_XDG_RT}/bus" || -n "${_DBUS_ADDR}" ]]; then
    if XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
        systemctl --user is-active --quiet yiwei-daemon.service 2>/dev/null; then
      XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
        systemctl --user daemon-reload 2>/dev/null || true
      if XDG_RUNTIME_DIR="${_XDG_RT}" DBUS_SESSION_BUS_ADDRESS="${_DBUS_ADDR}" \
          systemctl --user restart yiwei-daemon.service 2>/dev/null; then
        _SYSTEMD_RESTARTED=1
        DAEMON_RESTART_STATUS="已通过 systemd --user 重启 yiwei-daemon.service"
      fi
    fi
  fi

  if [[ "${_SYSTEMD_RESTARTED}" -eq 0 ]]; then
    _OLD_PIDS=()
    for _PROC in /proc/[0-9]*; do
      [[ -d "${_PROC}" && -O "${_PROC}" ]] || continue
      _EXE="$(readlink "${_PROC}/exe" 2>/dev/null || true)"
      [[ -n "${_EXE}" ]] || continue
      if is_old_yiwei_daemon_exe "${_EXE}"; then
        _OLD_PIDS+=("${_PROC#/proc/}")
      fi
    done

    if [[ ${#_OLD_PIDS[@]} -eq 0 ]]; then
      DAEMON_RESTART_STATUS="未检测到运行中的旧 yiwei_d（无需重启）"
    else
      for _PID in "${_OLD_PIDS[@]}"; do
        kill -TERM "${_PID}" 2>/dev/null || true
      done
      if ! wait_pids_exit 50 "${_OLD_PIDS[@]}"; then
        for _PID in "${_OLD_PIDS[@]}"; do
          if kill -0 "${_PID}" 2>/dev/null; then
            _CUR_EXE="$(readlink "/proc/${_PID}/exe" 2>/dev/null || true)"
            if [[ -n "${_CUR_EXE}" ]] && is_old_yiwei_daemon_exe "${_CUR_EXE}"; then
              kill -KILL "${_PID}" 2>/dev/null || true
            fi
          fi
        done
        wait_pids_exit 10 "${_OLD_PIDS[@]}" || true
      fi

      _STALE_SHARE_PIDS=()
      for _PROC in /proc/[0-9]*; do
        [[ -d "${_PROC}" && -O "${_PROC}" ]] || continue
        _EXE="$(readlink "${_PROC}/exe" 2>/dev/null || true)"
        if [[ "${_EXE}" == "${BIN_DIR}/yiwei_share_d (deleted)" || "${_EXE}" == "${BIN_DIR}/yiwei_capture (deleted)" ]]; then
          _STALE_SHARE_PIDS+=("${_PROC#/proc/}")
        fi
      done
      if [[ ${#_STALE_SHARE_PIDS[@]} -gt 0 ]]; then
        for _PID in "${_STALE_SHARE_PIDS[@]}"; do
          kill -TERM "${_PID}" 2>/dev/null || true
        done
        wait_pids_exit 20 "${_STALE_SHARE_PIDS[@]}" || true
      fi

      _ENV_ARGS=("XDG_RUNTIME_DIR=${_XDG_RT}")
      if [[ -n "${_DBUS_ADDR}" ]]; then
        _ENV_ARGS+=("DBUS_SESSION_BUS_ADDRESS=${_DBUS_ADDR}")
      fi
      _LAUNCH_ARGS=()
      if [[ -d "${SHARE_YIWEI_RIME_DIR}" ]]; then
        _LAUNCH_ARGS+=(--rime-dir "${SHARE_YIWEI_RIME_DIR}")
      fi

      if command -v setsid >/dev/null 2>&1; then
        env "${_ENV_ARGS[@]}" setsid -f "${ABS_DAEMON_EXEC}" \
          ${_LAUNCH_ARGS[@]+"${_LAUNCH_ARGS[@]}"} </dev/null >/dev/null 2>&1
      else
        env "${_ENV_ARGS[@]}" nohup "${ABS_DAEMON_EXEC}" \
          ${_LAUNCH_ARGS[@]+"${_LAUNCH_ARGS[@]}"} </dev/null >/dev/null 2>&1 &
        disown 2>/dev/null || true
      fi

      _NEW_PID=""
      _TICK=0
      while [[ "${_TICK}" -lt 20 ]]; do
        for _PROC in /proc/[0-9]*; do
          [[ -d "${_PROC}" && -O "${_PROC}" ]] || continue
          _EXE="$(readlink "${_PROC}/exe" 2>/dev/null || true)"
          if [[ "${_EXE}" == "${ABS_DAEMON_EXEC}" ]]; then
            _NEW_PID="${_PROC#/proc/}"
            break
          fi
        done
        if [[ -n "${_NEW_PID}" ]]; then
          break
        fi
        sleep 0.1
        _TICK=$((_TICK + 1))
      done

      if [[ -n "${_NEW_PID}" ]]; then
        DAEMON_RESTART_STATUS="已优雅重启旧 yiwei_d（PID: ${_OLD_PIDS[*]} -> ${_NEW_PID}）"
      else
        DAEMON_RESTART_STATUS="已停止旧 yiwei_d（PID: ${_OLD_PIDS[*]}），但新进程未在 2s 内就绪"
      fi
    fi
  fi
fi

echo "一苇 Linux 用户级安装完成：${PREFIX}"
echo "  - 安装模式：${INSTALL_MODE_LABEL}"
echo "  - 守护进程：${BIN_DIR}/yiwei_d, ${BIN_DIR}/yiwei_share_d"
echo "  - 私有运行库：${LIB_YIWEI_STATUS}"
echo "  - 核心词库：${RIME_STATUS}"
echo "  - 截图工作进程：${CAPTURE_STATUS}"
echo "  - 运行库检查：${LDD_CHECK_STATUS}"
echo "  - 守护进程重启：${DAEMON_RESTART_STATUS}"
echo "  - 托盘与控制：${BIN_DIR}/yiwei_tray, ${BIN_DIR}/yiwei-ctl"
echo "  - IBus 引擎：${LIBEXEC_DIR}/ibus-engine-yiwei"
echo "  - IBus 组件：${IBUS_XML_OUT}"
echo "  - 环境配置：${ENV_CONF_OUT}"
echo "  - GNOME 输入源：${GNOME_SOURCE_STATUS}"
echo "  - GNOME 候选框样式扩展：${GNOME_EXT_STATUS}"
echo "  - 提示：首次经 environment.d 注册需注销重登 GNOME 会话生效；如需当场生效可按需执行 --system-ibus-xml 单文件授权。"
