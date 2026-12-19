#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Online entry for the installer and configuration wizard verified in CI.

zapime_install_online() {
  local revision=ce5e4df4f1b3ef9262d7fa76b9374c35647b64cd
  local digest=a68ce558d88e5c722940cc3496e53a07030dde9d35d0ce621d222ff61347ba6a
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
    curl -fsSL --proto "=https" --proto-redir "=https" \
      "https://raw.githubusercontent.com/ForceMind/ZapIME/$1/deploy/install.sh" -o "$installer" ||
      { echo "下载安装脚本失败，请检查网络后重试。" >&2; exit 1; }
    printf "%s  %s\n" "$2" "$installer" | sha256sum -c - >/dev/null ||
      { echo "安装脚本摘要不匹配，已停止。" >&2; exit 1; }
    revision="$1"
    shift 2
    bash "$installer" --wizard --ref "$revision" "$@"
  ' zapime-install "$revision" "$digest" "${options[@]}"
}

zapime_install_online "$@"
