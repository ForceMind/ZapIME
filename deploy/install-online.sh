#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Online entry for the installer and configuration wizard verified in CI.

zapime_install_online() {
  local revision=3e6d330df0bf2af0bbefeb04c2f68e810ef74925
  local digest=c023e52d0659de4ea74527460f3769710233876f8b8b953cf573ffaee532dda0
  local -a elevate=() options=()
  # Limit optional wizard arguments. A fixed release entry never accepts an
  # override of its pinned commit or the signed-runtime/restore inputs.
  while (( $# )); do
    case "$1" in
      --external-oidc|--existing-proxy) options+=("$1"); shift ;;
      --android-signer)
        if (( $# < 2 )) || [[ ! ${2//:/} =~ ^[0-9a-fA-F]{64}$ ]]; then
          echo 'Android APK 证书 SHA-256 无效。' >&2; return 1
        fi
        options+=("$1" "$2"); shift 2 ;;
      *) echo '不支持的安装向导参数。' >&2; return 1 ;;
    esac
  done
  if (( EUID != 0 )); then
    elevate=(sudo --)
  fi
  "${elevate[@]}" bash -c '
    set -euo pipefail
    umask 077
    installer=$(mktemp)
    trap '\''rm -f -- "$installer"'\'' EXIT
    for attempt in 1 2 3; do
      if curl -fsSL --proto "=https" --proto-redir "=https" --http1.1 --connect-timeout 12 --max-time 60 \
          "https://raw.githubusercontent.com/ForceMind/ZapIME/$1/deploy/install.sh" -o "$installer"; then
        break
      fi
      (( attempt < 3 )) || { echo "下载安装脚本失败，请检查网络后重试。" >&2; exit 1; }
      echo "安装脚本下载中断，$((attempt * 2)) 秒后自动重试。" >&2
      sleep "$((attempt * 2))"
    done
    printf "%s  %s\n" "$2" "$installer" | sha256sum -c - >/dev/null ||
      { echo "安装脚本摘要不匹配，已停止。" >&2; exit 1; }
    revision="$1"
    shift 2
    bash "$installer" --wizard --ref "$revision" "$@"
  ' zapime-install "$revision" "$digest" "${options[@]}"
}

zapime_install_online "$@"
