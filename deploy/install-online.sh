#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Online entry for the installer and configuration wizard verified in CI.

zapime_install_online() {
  local revision=f3e44c56ae6bb641c73326e06decc34f87cab468
  local digest=40ecce54c6758baa4e91712fd647fdbfa3aa82f4b59808a9d710ade9821b7798
  local -a elevate=()
  if (( EUID != 0 )); then
    elevate=(sudo --)
  fi
  "${elevate[@]}" bash -c '
    set -euo pipefail
    umask 077
    installer=$(mktemp)
    trap '\''rm -f -- "$installer"'\'' EXIT
    curl -fsSL --proto "=https" --proto-redir "=https" \
      "https://raw.githubusercontent.com/ForceMind/ZapIME/$1/deploy/install.sh" -o "$installer"
    printf "%s  %s\n" "$2" "$installer" | sha256sum -c - >/dev/null
    bash "$installer" --wizard --ref "$1"
  ' zapime-install "$revision" "$digest"
}

zapime_install_online
