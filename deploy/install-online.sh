#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Online entry for the installer and configuration wizard verified in CI.

zapime_install_online() {
  local revision=8c0b272c516a7078cb2d38b66f141b4572714127
  local digest=089260c630d6fa85d2a9c77f0d1e48539936b89efd03052dddeba19739a27dd1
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
