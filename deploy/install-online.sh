#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Official HTTPS entry and updater. The release publisher substitutes only
# the two first-install constants. The installed updater uses local trust.

release_main() {
  set -Eeuo pipefail
  umask 077
  local version='0.1.0-server.50570530411.1' key_hash='fbf362685a57980367f82121cfc98a4537472f0748ba011980aeeb4e5de37536'
  local root=/opt/zapime update=0 direct=0
  local -a wizard_args=()
  while (( $# )); do
    case "$1" in
      --update) update=1; shift ;;
      --direct) direct=1; shift ;;
      --existing-proxy|--external-oidc) wizard_args+=("$1"); shift ;;
      --android-signer)
        (( $# >= 2 )) && [[ ${2//:/} =~ ^[0-9a-fA-F]{64}$ ]] ||
          { echo 'Android APK 证书 SHA-256 无效。' >&2; exit 1; }
        wizard_args+=("$1" "$2"); shift 2 ;;
      *) echo '用法：安装入口 [--direct]，或 sudo zapime update [--direct]' >&2; exit 1 ;;
    esac
  done
  if (( update && ${#wizard_args[@]} )); then
    echo '升级沿用原有配置。请使用 sudo zapime update [--direct]。' >&2
    exit 1
  fi
  [[ $(uname -s) == Linux ]] || { echo '请在 Linux 服务器上运行。' >&2; exit 1; }
  local architecture
  case $(uname -m) in
    x86_64|amd64) architecture=amd64 ;;
    aarch64|arm64) architecture=arm64 ;;
    *) echo '仅支持 Linux amd64 和 arm64。' >&2; exit 1 ;;
  esac
  # No Git, compiler or Docker registry access is required on a host with
  # the Docker runtime and these verification tools already available.
  local tool
  local -a missing=()
  for tool in curl openssl python3 sha256sum; do
    command -v "$tool" >/dev/null || missing+=("$tool")
  done
  if (( ${#missing[@]} )); then
    echo '正在安装下载和签名校验所需工具…'
    if command -v apt-get >/dev/null; then
      DEBIAN_FRONTEND=noninteractive apt-get update -qq
      DEBIAN_FRONTEND=noninteractive apt-get install -y -qq ca-certificates curl openssl python3 coreutils
    elif command -v dnf >/dev/null; then
      dnf install -y ca-certificates curl openssl python3 coreutils
    elif command -v yum >/dev/null; then
      yum install -y ca-certificates curl openssl python3 coreutils
    elif command -v apk >/dev/null; then
      apk add ca-certificates curl openssl python3 coreutils
    elif command -v pacman >/dev/null; then
      pacman -S --needed --noconfirm ca-certificates curl openssl python coreutils
    elif command -v zypper >/dev/null; then
      zypper --non-interactive install ca-certificates curl openssl python3 coreutils
    else
      printf '请安装缺少的工具：%s\n' "${missing[*]}" >&2
      exit 1
    fi
  fi
  for tool in curl openssl python3 sha256sum; do
    command -v "$tool" >/dev/null || { echo "缺少 $tool" >&2; exit 1; }
  done

  local work
  work=$(mktemp -d /tmp/zapime-release.XXXXXXXX)
  # Trap captures the created path before the function's local variables
  # leave their scope.
  trap "rm -rf -- '$work'" EXIT
  trap 'exit 130' INT
  trap 'exit 143' TERM

  download() {
    local url=$1 output=$2 limit=$3 seconds=$4 use_proxy=$5
    local attempt prefix size
    for attempt in 1 2 3; do
      prefix=
      if (( use_proxy && ! direct && attempt < 3 )); then prefix=https://gh-proxy.com/; fi
      printf '正在下载 %s（第 %s/3 次，%s）…\n' "${output##*/}" "$attempt" "${prefix:-GitHub 官方线路}"
      if curl -q --fail --silent --show-error --location --http1.1 --proto '=https' --proto-redir '=https' \
          --connect-timeout 12 --speed-limit 128 --speed-time 60 --max-time "$seconds" --max-filesize "$limit" \
          --output "$output" "${prefix}$url"; then
        size=$(wc -c < "$output")
        if (( size > 0 && size <= limit )); then return 0; fi
      fi
      rm -f -- "$output"
      (( attempt == 3 )) || sleep "$((attempt * 2))"
    done
    echo '下载失败，现有安装和资料已保留。请检查网络后重试。' >&2
    return 1
  }

  if (( update )); then
    [[ -f $root/release-trust.sha256 && -f $root/current/manifest.json ]] ||
      { echo '当前安装没有正式发布信任。请检查安装版本。' >&2; exit 1; }
    key_hash=$(cat "$root/release-trust.sha256")
    local pending_target=
    if [[ -e $root/upgrade.pending || -L $root/upgrade.pending ]]; then
      pending_target=$(sed -n '2p' "$root/upgrade.pending")
      [[ $pending_target =~ ^/opt/zapime/releases/[a-f0-9]{40}-[a-f0-9]{64}$ &&
          -f $pending_target/manifest.json ]] ||
        { echo '待恢复的升级状态无效，请运行 sudo zapime status。' >&2; exit 1; }
      version=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["version"])' "$pending_target/manifest.json")
      echo "继续完成待恢复升级 $version。"
    else
      # The official API discovers candidates. The persistent pinned key
      # authenticates the selected version before it can be installed.
      download 'https://api.github.com/repos/ForceMind/ZapIME/releases?per_page=100' "$work/releases.json" 8388608 90 0
      version=$(python3 -I - "$root/current/manifest.json" "$work/releases.json" <<'PY'
import json
import re
import sys

pattern = re.compile(r"0\.1\.0-server\.([1-9][0-9]{0,18})\.([1-9][0-9]{0,18})")
current = json.load(open(sys.argv[1]))["version"]
match = pattern.fullmatch(current)
if not match:
    raise SystemExit("当前版本不属于正式发布序列。")
installed = tuple(map(int, match.groups()))
releases = json.load(open(sys.argv[2]))
if not isinstance(releases, list):
    raise SystemExit("发布列表格式不正确。")
candidates = {}
for release in releases:
    if not isinstance(release, dict) or release.get("draft") is not False or release.get("prerelease") is not False:
        continue
    tag = release.get("tag_name")
    if isinstance(tag, str) and tag.startswith("server-v"):
        candidate = pattern.fullmatch(tag[len("server-v"):])
        if candidate:
            candidates[tuple(map(int, candidate.groups()))] = candidate.group()
if not candidates:
    raise SystemExit("未找到可用的正式服务端发布。")
latest = max(candidates)
if latest <= installed:
    print(current)
else:
    print(candidates[latest])
PY
)
      local installed_version
      installed_version=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["version"])' "$root/current/manifest.json")
      if [[ $version == "$installed_version" ]]; then
        echo "当前已是最新版本 $version。"
        return 0
      fi
    fi
  fi
  [[ $version =~ ^0\.1\.0-server\.[1-9][0-9]{0,18}\.[1-9][0-9]{0,18}$ && $key_hash =~ ^[a-f0-9]{64}$ ]] ||
    { echo '正式发布版本或可信公钥指纹无效。' >&2; exit 1; }

  local base="https://github.com/ForceMind/ZapIME/releases/download/server-v$version"
  local archive="zapime-server-$architecture.tar.gz"
  printf '闪电输入法 · 服务端 %s (%s)\n' "$version" "$architecture"
  download "$base/release-public.pem" "$work/release-public.pem" 16384 90 1
  printf '%s  %s\n' "$key_hash" "$work/release-public.pem" | sha256sum -c - >/dev/null ||
    { echo '发布公钥与可信指纹不符。' >&2; exit 1; }
  download "$base/server.json" "$work/server.json" 65536 90 1
  download "$base/server.sig" "$work/server.sig" 16384 90 1
  openssl dgst -sha256 -verify "$work/release-public.pem" -signature "$work/server.sig" "$work/server.json" >/dev/null 2>&1 ||
    { echo '发布清单签名不符。' >&2; exit 1; }
  local metadata expected_size expected_hash
  metadata=$(python3 -I - "$work/server.json" "$version" "$architecture" <<'PY'
import json
import re
import sys

def pairs(items):
    result = {}
    for key, value in items:
        if key in result:
            raise ValueError("duplicate key")
        result[key] = value
    return result

data = json.load(open(sys.argv[1]), object_pairs_hook=pairs)
assert set(data) == {"format", "version", "source", "archives"}
assert type(data["format"]) is int and data["format"] == 1
assert data["version"] == sys.argv[2]
assert re.fullmatch(r"[a-f0-9]{40}", data["source"])
assert set(data["archives"]) == {"amd64", "arm64"}
for item in data["archives"].values():
    assert set(item) == {"sha256", "size"}
    assert re.fullmatch(r"[a-f0-9]{64}", item["sha256"])
    assert type(item["size"]) is int and 0 < item["size"] < 2147483648
item = data["archives"][sys.argv[3]]
print(item["size"], item["sha256"])
PY
) || { echo '发布清单结构或版本无效。' >&2; exit 1; }
  read -r expected_size expected_hash <<< "$metadata"
  download "$base/$archive" "$work/$archive" "$expected_size" 3600 1
  [[ $(wc -c < "$work/$archive") -eq $expected_size ]] &&
    printf '%s  %s\n' "$expected_hash" "$work/$archive" | sha256sum -c - >/dev/null ||
    { echo '镜像包长度或 SHA-256 不符。' >&2; exit 1; }

  # Verify the outer archive before extracting any bytes. Explicit member
  # names and bounded sizes reject links, traversal and duplicate entries.
  python3 -I - "$work" "$archive" "$version" "$architecture" <<'PY' ||
import json
from pathlib import Path
import shutil
import sys
import tarfile
from zipfile import ZipFile

work = Path(sys.argv[1])
expected = {
    "bootstrap.sh": 262144,
    "images.tar": 2147483648,
    "runtime/release-public.pem": 16384,
    "runtime/zapime-runtime.zip": 1048576,
    "runtime/zapime-runtime.sig": 16384,
}
bundle = work / "bundle"
bundle.mkdir()
(bundle / "runtime").mkdir()
with tarfile.open(work / sys.argv[2], "r:gz") as package:
    seen = set()
    for member in package:
        name = member.name
        if name == "runtime" and member.isdir():
            if name in seen:
                raise ValueError("duplicate directory")
            seen.add(name)
            continue
        if name not in expected or name in seen or not member.isfile() or not 0 < member.size <= expected[name]:
            raise ValueError("invalid release member")
        seen.add(name)
        with package.extractfile(member) as source, (bundle / name).open("xb") as destination:
            shutil.copyfileobj(source, destination, 1024 * 1024)
    if not set(expected) <= seen:
        raise ValueError("missing release member")
if (bundle / "runtime/release-public.pem").read_bytes() != (work / "release-public.pem").read_bytes():
    raise ValueError("release key differs")
with ZipFile(bundle / "runtime/zapime-runtime.zip") as runtime:
    info = runtime.getinfo("manifest.json")
    if not 0 < info.file_size <= 4096:
        raise ValueError("invalid runtime manifest")
    manifest = json.loads(runtime.read(info))
    release = json.loads((work / "server.json").read_bytes())
    if (manifest.get("version") != sys.argv[3] or manifest.get("architecture") != sys.argv[4]
            or manifest.get("source") != release["source"]):
        raise ValueError("runtime version, architecture or source differs")
PY
    { echo '镜像包结构无效。' >&2; exit 1; }
  rm -f -- "$work/$archive"
  echo '发布签名和镜像包校验通过。'
  local -a install_args=(--official-release --image-archive "$work/bundle/images.tar")
  (( update )) || install_args+=(--wizard "${wizard_args[@]}")
  bash "$work/bundle/bootstrap.sh" --install --bundle "$work/bundle/runtime" \
    --version "$version" --key-sha256 "$key_hash" -- "${install_args[@]}"
}

if (( EUID == 0 )); then
  release_main "$@"
else
  # The command is also invoked via bash <(curl ...), where a script path
  # may be a non-seekable descriptor unavailable to sudo.
  sudo -- bash -c "$(declare -f release_main)
release_main \"\$@\"" zapime-release "$@"
fi
