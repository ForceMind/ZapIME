#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Intended entry: curl -fsSL <repository>/deploy/install.sh | sudo bash
set +x
set -Eeuo pipefail
umask 077
ref=main
root=/opt/zapime
restore=
verified_runtime= image_archive=
official_release=0
oidc_config= oidc_jwks= oidc_subject= oidc_account= android_signer=
proxy=caddy
proxy_explicit=0
wizard=0
cn_download=0
external_oidc=0
while (( $# )); do
  case "$1" in
    --ref) ref=${2:?缺少版本提交标识}; shift 2 ;;
    --restore) restore=${2:?缺少备份绝对路径}; shift 2 ;;
    --verified-runtime) verified_runtime=${2:?缺少已验证的运行包路径}; shift 2 ;;
    --image-archive) image_archive=${2:?缺少容器镜像归档}; shift 2 ;;
    --official-release) official_release=1; shift ;;
    --existing-proxy) proxy=existing; proxy_explicit=1; shift ;;
    --wizard) wizard=1; shift ;;
    --cn) cn_download=1; shift ;;
    --external-oidc) external_oidc=1; shift ;;
    --oidc-config) oidc_config=${2:?缺少 Android OIDC 公开配置 JSON}; shift 2 ;;
    --oidc-jwks) oidc_jwks=${2:?缺少公开 JWKS}; shift 2 ;;
    --oidc-subject-file) oidc_subject=${2:?缺少身份服务主体文件}; shift 2 ;;
    --oidc-account) oidc_account=${2:?缺少已有账号 UUID}; shift 2 ;;
    --android-signer) android_signer=${2:?缺少 Android 证书 SHA-256}; shift 2 ;;
    --help)
      echo 'ZapIME: [--wizard] [--cn] [--ref main|40-hex-sha] [--restore /absolute/file.dump] [--existing-proxy] [--external-oidc]'
      echo 'OIDC: --oidc-config JSON --oidc-jwks JSON --oidc-subject-file FILE [--oidc-account UUID] [--android-signer SHA256]'
      exit ;;
    *) echo "无法识别的参数：$1" >&2; exit 1 ;;
  esac
done
[[ $EUID == 0 && $(uname -s) == Linux ]] || { echo '请在 Linux 服务器使用 sudo bash 执行此命令。' >&2; exit 1; }
[[ $ref == main || $ref =~ ^[0-9a-f]{40}$ ]] || { echo '版本必须为 main 或完整提交 SHA。' >&2; exit 1; }
if (( cn_download )) && [[ $wizard != 1 || -n $verified_runtime ]]; then
  echo '国内加速仅用于固定版本在线安装向导。' >&2
  exit 1
fi
if (( wizard )); then
  [[ -n $verified_runtime || $ref != main ]] || { echo '安装向导必须指定完整发布提交。' >&2; exit 1; }
  [[ -z $restore ]] || { echo '请使用独立的可恢复备份入口执行恢复。' >&2; exit 1; }
  [[ -z $verified_runtime || -f $verified_runtime/deploy/console_setup.py ]] || { echo '此版本早于后台安装向导。' >&2; exit 1; }
  exec 3<>/dev/tty || { echo '请在交互式 SSH 终端运行此命令。' >&2; exit 1; }
  printf '\n闪电输入法 · 服务端安装向导\n[1/5] 检查系统和 Docker Compose\n' >&3
fi
if [[ -n $verified_runtime ]]; then
  [[ $verified_runtime =~ ^/tmp/zapime-install\.[A-Za-z0-9]+$ && -d $verified_runtime && ! -L $verified_runtime &&
     $(stat -c '%u %a' "$verified_runtime") == '0 700' && -f $verified_runtime/manifest.json &&
     -f $verified_runtime/zapime-runtime.zip ]] || { echo '请使用已验证的运行包入口。' >&2; exit 1; }
elif [[ -n $image_archive ]]; then
  echo '容器镜像归档要求签名运行包入口。' >&2; exit 1
fi
if (( official_release )) && [[ -z $verified_runtime || -z $image_archive ]]; then
  echo '正式发布必须使用签名运行包及配套镜像归档。' >&2
  exit 1
fi
if [[ -f $root/upgrade.pending && -z $verified_runtime ]]; then
  echo '签名升级尚未完成，请使用同一已验证版本继续。' >&2; exit 1
fi
[[ -z $restore || ( $restore == /* && -f $restore && -f $restore.objects.tar ) ]] || { echo '恢复需要使用绝对路径并同时提供两个备份文件。' >&2; exit 1; }
if [[ -n $oidc_config || -n $oidc_jwks || -n $oidc_subject || -n $oidc_account || ( $wizard == 0 && -n $android_signer ) ]]; then
  [[ -f $oidc_config && -f $oidc_jwks && -f $oidc_subject ]] || { echo 'OIDC 需要配置文件、公开 JWKS 与已验证的身份主体文件。' >&2; exit 1; }
  if [[ ( -e $root/current || -n $restore ) && ! -f $root/oidc/binding.json && -z $oidc_account ]]; then
    echo '为已有数据库启用 OIDC 时，请选择原 ZapIME 账号 UUID。' >&2; exit 1
  fi
fi
if [[ -n $android_signer && ! ${android_signer//:/} =~ ^[0-9a-fA-F]{64}$ ]]; then
  echo 'Android APK 签名指纹无效。' >&2; exit 1
fi
# Never silently adopt an unrelated directory, symlink, or existing database.
[[ ! -L $root ]] || { echo '安装目录不可使用符号链接。' >&2; exit 1; }
if [[ -e $root && ! -f $root/installation-v1 ]]; then echo "$root 已存在且由其他程序管理。" >&2; exit 1; fi
ID= VERSION_CODENAME=
if [[ -r /etc/os-release ]]; then source /etc/os-release; fi
case $(uname -m) in x86_64|aarch64|arm64) ;; *) echo '请使用 x86_64 或 arm64 架构。' >&2; exit 1 ;; esac
install_dependencies() {
  local missing=() tools=(curl openssl python3 flock) tool
  local git_package=()
  if [[ -z $verified_runtime && $cn_download == 0 ]]; then tools+=(git); git_package+=(git); fi
  for tool in "${tools[@]}"; do
    command -v "$tool" >/dev/null || missing+=("$tool")
  done
  if (( ${#missing[@]} )); then
    if command -v apt-get >/dev/null; then
      apt-get update -qq
      apt-get install -y -qq ca-certificates curl "${git_package[@]}" openssl python3 util-linux
    elif command -v dnf >/dev/null; then
      dnf install -y ca-certificates curl "${git_package[@]}" openssl python3 util-linux
    elif command -v yum >/dev/null; then
      yum install -y ca-certificates curl "${git_package[@]}" openssl python3 util-linux
    elif command -v apk >/dev/null; then
      apk add ca-certificates curl "${git_package[@]}" openssl python3 util-linux
    elif command -v pacman >/dev/null; then
      pacman -S --needed --noconfirm ca-certificates curl "${git_package[@]}" openssl python util-linux
    elif command -v zypper >/dev/null; then
      zypper --non-interactive install ca-certificates curl "${git_package[@]}" openssl python3 util-linux
    else
      printf '请安装缺少的依赖：%s\n' "${missing[*]}" >&2
      return 1
    fi
  fi
  for tool in "${tools[@]}"; do
    command -v "$tool" >/dev/null || { echo "缺少依赖：$tool" >&2; return 1; }
  done
}
export DEBIAN_FRONTEND=noninteractive
install_dependencies
# Re-running preserves the protected configuration and database; no down -v.
install -d -m 700 "$root" "$root/releases" "$root/backups"
exec 9>"$root/install.lock"
flock -n 9 || { echo '已有 ZapIME 安装或升级正在执行。' >&2; exit 1; }
printf 'zapime-installer-v1\n' > "$root/installation-v1"
trap 'echo "安装已停止（第 $LINENO 行）。原数据和配置已保留，请检查错误后重跑同一命令。" >&2' ERR
if (( official_release )); then
  # Recheck against durable state with the installation lock held. Two
  # downloaders may have selected different versions concurrently.
  decision=$(python3 -I - "$root" "$verified_runtime" "$wizard" <<'PY'
import hashlib
import json
from pathlib import Path
import re
import sys

root, candidate = map(Path, sys.argv[1:3])
wizard = sys.argv[3] == "1"
pattern = re.compile(r"0\.1\.0-server\.([1-9][0-9]{0,18})\.([1-9][0-9]{0,18})")
def release_version(manifest):
    match = pattern.fullmatch(manifest["version"])
    if not match:
        raise SystemExit("正式发布版本格式无效。")
    return tuple(map(int, match.groups()))

manifest = json.loads((candidate / "manifest.json").read_bytes())
requested = release_version(manifest)
bundle_hash = hashlib.sha256((candidate / "zapime-runtime.zip").read_bytes()).hexdigest()
target = root / "releases" / (manifest["source"] + "-" + bundle_hash)
current = root / "current"
journal = root / "upgrade.pending"
if journal.exists() or journal.is_symlink():
    lines = journal.read_text(encoding="ascii").splitlines()
    if len(lines) != 4 or lines[1] != str(target) or wizard:
        raise SystemExit("已有待完成升级，请运行 sudo zapime update 继续原版本。")
elif current.exists() or current.is_symlink():
    try:
        installed = release_version(json.loads((current / "manifest.json").read_bytes()))
    except (OSError, ValueError, KeyError):
        raise SystemExit("已安装版本不属于正式发布序列，请先检查原安装。")
    if requested < installed:
        raise SystemExit("拒绝安装低于当前版本的正式发布。")
    if requested == installed:
        if current.resolve() != target:
            raise SystemExit("当前版本的运行包摘要不一致。")
        if not wizard:
            print("current")
            sys.exit(0)
    elif wizard:
        raise SystemExit("已安装服务，请运行 sudo zapime update 升级。")
elif not wizard:
    raise SystemExit("当前尚未安装正式发布，请先运行安装命令。")
print("proceed")
PY
)
  if [[ $decision == current ]]; then
    echo '当前已是此版本。'
    exit 0
  fi
fi
if ! command -v docker >/dev/null; then
  case "$ID" in
    ubuntu|debian)
      [[ $VERSION_CODENAME =~ ^[a-z0-9]+$ ]] || { echo '请先安装 Docker Engine 和 Compose v2。' >&2; exit 1; }
      if dpkg-query -W -f='${db:Status-Status}' containerd runc docker.io podman-docker 2>/dev/null | grep -q installed; then
        echo '检测到已有容器软件包，请通过系统软件源安装 Docker Engine 和 Compose v2。' >&2; exit 1
      fi
      install -d -m 755 /etc/apt/keyrings
      curl -fsSL "https://download.docker.com/linux/$ID/gpg" -o /etc/apt/keyrings/zapime-docker.asc
      chmod 644 /etc/apt/keyrings/zapime-docker.asc
      cat > /etc/apt/sources.list.d/zapime-docker.sources <<APT
Types: deb
URIs: https://download.docker.com/linux/$ID
Suites: $VERSION_CODENAME
Components: stable
Architectures: $(dpkg --print-architecture)
Signed-By: /etc/apt/keyrings/zapime-docker.asc
APT
      apt-get update -qq
      apt-get install -y -qq docker-ce docker-ce-cli containerd.io docker-buildx-plugin docker-compose-plugin ;;
    alpine) apk add docker docker-cli-compose ;;
    arch|manjaro) pacman -S --needed --noconfirm docker docker-compose ;;
    fedora|rhel|centos|rocky|almalinux|ol)
      rpm_manager=dnf
      command -v dnf >/dev/null || rpm_manager=yum
      if "$rpm_manager" -q list --available docker-ce docker-compose-plugin >/dev/null 2>&1; then
        "$rpm_manager" install -y docker-ce docker-ce-cli containerd.io docker-compose-plugin
      elif [[ $ID == fedora ]]; then
        "$rpm_manager" install -y moby-engine docker-compose
      else
        echo '请启用 Docker Engine 和 Compose v2 软件源后重试。' >&2; exit 1
      fi ;;
    opensuse*|sles) zypper --non-interactive install docker docker-compose ;;
    *)
      echo '请使用本发行版的软件源安装 Docker Engine 和 Compose v2 后重试。' >&2
      exit 1 ;;
  esac
  if command -v systemctl >/dev/null && [[ -d /run/systemd/system ]]; then
    systemctl enable --now docker
  elif command -v rc-service >/dev/null && [[ -d /run/openrc ]]; then
    rc-update add docker default
    rc-service docker start
  fi
fi
docker info >/dev/null
docker compose version >/dev/null || { echo '需要 Docker Compose v2。' >&2; exit 1; }
prepare_runtime_images() {
  local metadata architecture expected reference candidate
  python3 -I - "$verified_runtime" "$image_archive" <<'PY'
import hashlib
import json
import os
from pathlib import Path
import stat
import sys

work = Path(sys.argv[1])
manifest = json.loads((work / "manifest.json").read_bytes())
archive_hash = manifest["archive_sha256"]
archive_input = sys.argv[2]
if archive_hash and not archive_input:
    raise SystemExit("请提供签名发布版本的离线镜像归档。")
if archive_input:
    if not archive_hash:
        raise SystemExit("此签名版本未声明离线镜像归档。")
    fd = os.open(archive_input, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
    with os.fdopen(fd, "rb") as source:
        if not stat.S_ISREG(os.fstat(source.fileno()).st_mode):
            raise SystemExit("请使用普通镜像归档文件。")
        digest = hashlib.sha256()
        with (work / "images.tar").open("xb") as target:
            for data in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(data)
                target.write(data)
    if digest.hexdigest() != archive_hash:
        raise SystemExit("镜像归档摘要不匹配。")
lines = [manifest["architecture"]]
for image in manifest["images"].values():
    lines.append(image["reference"] + " " + image["id"])
(work / "images.txt").write_text("\n".join(lines) + "\n")
PY
  if [[ -n $image_archive ]]; then
    {
      read -r architecture
      while read -r reference expected; do
        metadata=$(docker image inspect --format '{{.Id}}' "$reference" 2>/dev/null) || metadata=
        [[ -z $metadata || $metadata == "$expected" ]] ||
          { echo '离线镜像标签已用于其他镜像，请使用不同发布标签。' >&2; return 1; }
      done
    } < "$verified_runtime/images.txt"
    docker image load --input "$verified_runtime/images.tar" >/dev/null
    rm -f -- "$verified_runtime/images.tar"
  fi
  {
    read -r architecture
    while read -r reference expected; do
      metadata=$(docker image inspect --format '{{.Id}} {{.Architecture}} {{.Os}}' "$reference" 2>/dev/null) || metadata=
      candidate="$expected $architecture linux"
      if [[ $metadata != "$candidate" && -z $image_archive && $reference == *@sha256:* ]]; then
        docker pull --platform "linux/$architecture" "$reference" >/dev/null
        metadata=$(docker image inspect --format '{{.Id}} {{.Architecture}} {{.Os}}' "$reference")
      fi
      [[ $metadata == "$candidate" ]] || {
        printf '容器镜像 %s 校验失败\n预期 %s\n实际 %s\n' "$reference" "$candidate" "${metadata:-unavailable}" >&2
        return 1
      }
    done
  } < "$verified_runtime/images.txt"
}
if [[ -n $verified_runtime ]]; then
  trust=$(sha256sum "$verified_runtime/release-public.pem")
  trust=${trust%% *}
  if [[ -f $root/release-trust.sha256 ]]; then
    [[ $(cat "$root/release-trust.sha256") == "$trust" ]] ||
      { echo '发布签名者与现有信任的签名者不符。' >&2; exit 1; }
  fi
  prepare_runtime_images
  if [[ ! -f $root/release-trust.sha256 ]]; then
    printf '%s\n' "$trust" > "$root/release-trust.sha256"
  fi
fi
check_caddy_ports() {
  python3 - <<'PY'
import socket
for port in (80, 443):
    with socket.socket() as listener:
        try:
            listener.bind(("0.0.0.0", port))
        except OSError:
            raise SystemExit(f"端口 {port} 已被占用。请选择已有 HTTPS 代理。")
PY
}
# A fresh wizard starts with an independent marker and no public origin.
# Publish the marker before creating the config, so an interrupted install has
# one durable way to resume and cannot be opened by the ordinary installer.
install -d -m 755 "$root/deployment-state"
installing="$root/deployment-state/installing"
# Synchronize pending installation state and directory entries before publishing
# the public origin or allowing the initial service to be reached.
flush_state() {
  python3 -I - "$@" <<'PY'
import os
import sys
for path in sys.argv[1:]:
    descriptor = os.open(path, os.O_RDONLY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)
PY
}
if [[ -e $installing || -L $installing ]]; then
  (( wizard )) || { echo '首次安装尚未完成，请使用相同安装向导继续。' >&2; exit 1; }
  [[ -f $installing && ! -L $installing ]] || { echo '首次安装状态文件无效。' >&2; exit 1; }
fi
if [[ ! -f $root/config.env && $wizard == 1 ]]; then
  [[ ! -e $root/current && ! -L $root/current ]] || { echo '原配置缺失，请恢复原配置后重试。' >&2; exit 1; }
  [[ ! -e $root/deployment-state/frozen && ! -L $root/deployment-state/frozen ]] ||
    { echo '检测到升级冻结状态，请先完成原升级流程。' >&2; exit 1; }
  install -m 0644 /dev/null "$installing"
  flush_state "$installing" "$root/deployment-state" "$root"
  installation_id=$(openssl rand -hex 16)
  password=$(openssl rand -hex 32)
  config=$(mktemp "$root/config.env.incoming.XXXXXX")
  printf 'ZAPIME_INSTALLATION_ID=%s\nPOSTGRES_PASSWORD=%s\nZAPIME_HOST=\nZAPIME_OBJECT_BACKEND=postgres\nZAPIME_HTTPS_MODE=existing\n' \
    "$installation_id" "$password" > "$config"
  flush_state "$config"
  ln "$config" "$root/config.env"; rm -f "$config"
  flush_state "$root"
  unset password
elif [[ ! -f $root/config.env ]]; then
  exec 3<>/dev/tty || { echo 'First run needs a terminal to enter your R2 settings' >&2; exit 1; }
  printf '\nZapIME · private R2 storage\nCreate an R2 Standard PRIVATE bucket and bucket-scoped Object Read & Write credentials first.\nFree tier is metered, not an unlimited free plan.\n' >&3
  read -r -p 'HTTPS domain (DNS must point to this server): ' domain <&3
  if [[ -n $verified_runtime && $proxy_explicit != 1 ]]; then
    read -r -p 'HTTPS mode [caddy/existing] (caddy): ' selected_proxy <&3
    proxy=${selected_proxy:-caddy}
    [[ $proxy == caddy || $proxy == existing ]] || { echo 'Select caddy or existing.' >&2; exit 1; }
  fi
  read -r -p 'Cloudflare Account ID (32 hex): ' account <&3
  read -r -p 'R2 bucket name: ' bucket <&3
  read -r -p 'R2 jurisdiction [default/eu/us/fedramp] (default): ' jurisdiction <&3
  read -r -s -p 'R2 Access Key ID: ' access <&3; printf '\n' >&3
  read -r -s -p 'R2 Secret Access Key: ' secret <&3; printf '\n' >&3
  [[ $account =~ ^[0-9a-fA-F]{32}$ && $access =~ ^[0-9a-fA-F]{32}$ && $secret =~ ^[0-9a-fA-F]{64}$ && $bucket =~ ^[a-z0-9][a-z0-9.-]{1,61}[a-z0-9]$ ]] || { echo 'Invalid R2 settings' >&2; exit 1; }
  [[ ${#domain} -le 253 && $domain == *.* && $domain =~ ^[a-zA-Z0-9]([a-zA-Z0-9.-]*[a-zA-Z0-9])?$ && $domain != *..* ]] || { echo 'Enter a domain only, without a URL or path' >&2; exit 1; }
  case ${jurisdiction:-default} in default) endpoint="https://$account.r2.cloudflarestorage.com" ;; eu|us|fedramp) endpoint="https://$account.$jurisdiction.r2.cloudflarestorage.com" ;; *) echo 'Invalid jurisdiction' >&2; exit 1 ;; esac
  installation_id=$(openssl rand -hex 16)
  password=$(openssl rand -hex 32)
  config=$(mktemp "$root/config.env.incoming.XXXXXX")
  printf 'ZAPIME_INSTALLATION_ID=%s\nPOSTGRES_PASSWORD=%s\nZAPIME_HOST=%s\nZAPIME_OBJECT_BACKEND=s3\nZAPIME_S3_ENDPOINT=%s\nZAPIME_S3_BUCKET=%s\nZAPIME_S3_ACCESS_KEY_ID=%s\nZAPIME_S3_SECRET_ACCESS_KEY=%s\nZAPIME_S3_REGION=auto\nZAPIME_HTTPS_MODE=%s\n' "$installation_id" "$password" "$domain" "$endpoint" "$bucket" "$access" "$secret" "$proxy" > "$config"
  ln "$config" "$root/config.env"; rm -f "$config"
  unset secret access password
fi
if [[ $wizard == 0 && -n $verified_runtime && ! -e $root/current && ! -f $root/oidc/binding.json && -z $oidc_config ]] &&
  ! grep -Fxq 'ZAPIME_BUILTIN_ACCOUNTS=1' "$root/config.env" &&
  { exec 3<>/dev/tty; } 2>/dev/null; then
  echo 'Android sign-in requires a compatible OIDC provider.' >&3
  read -r -p 'Configure Android sign-in now? [y/N]: ' choose_oidc <&3
  if [[ $choose_oidc == y || $choose_oidc == Y ]]; then
    read -r -p 'Public Android OIDC configuration JSON path: ' oidc_config <&3
    read -r -p 'Verified public JWKS JSON path: ' oidc_jwks <&3
    read -r -p 'Verified OIDC subject file path: ' oidc_subject <&3
    read -r -p 'Android APK certificate SHA-256 (Enter if not signed yet): ' android_signer <&3
    if [[ -n $restore ]]; then read -r -p 'Existing ZapIME account UUID: ' oidc_account <&3; fi
    [[ -f $oidc_config && -f $oidc_jwks && -f $oidc_subject && ( -z $restore || -n $oidc_account ) ]] ||
      { echo 'OIDC inputs incomplete. Rerun with the same server configuration.' >&2; exit 1; }
  fi
fi
if [[ $proxy_explicit == 1 ]]; then
  if [[ -e $root/current && ( -n $verified_runtime || $wizard == 1 ) ]] &&
    [[ $(sed -n 's/^ZAPIME_HTTPS_MODE=//p' "$root/config.env") != existing ]]; then
    echo '请先完成签名版本更新，再单独更改 HTTPS 接入方式。' >&2; exit 1
  fi
  if ! grep -Fxq 'ZAPIME_HTTPS_MODE=existing' "$root/config.env"; then
    config=$(mktemp "$root/config.env.incoming.XXXXXX")
    sed '/^ZAPIME_HTTPS_MODE=/d' "$root/config.env" > "$config"
    printf 'ZAPIME_HTTPS_MODE=existing\n' >> "$config"
    flush_state "$config"
    mv -Tf -- "$config" "$root/config.env"
    flush_state "$root"
  fi
else
  proxy=$(sed -n 's/^ZAPIME_HTTPS_MODE=//p' "$root/config.env")
  proxy=${proxy:-caddy}
fi
[[ $proxy == caddy || $proxy == existing ]] || { echo '受保护配置中的 HTTPS 接入方式无效。' >&2; exit 1; }
local_first=0
if [[ -e $installing ]]; then
  local_first=1
  [[ ! -e $root/deployment-state/frozen && ! -L $root/deployment-state/frozen ]] ||
    { echo '检测到升级冻结状态，请先完成原升级流程。' >&2; exit 1; }
  [[ $(sed -n 's/^ZAPIME_OBJECT_BACKEND=//p' "$root/config.env") == postgres ]] ||
    { echo '首次安装状态与原存储配置不符。' >&2; exit 1; }
fi
if ! grep -Fxq "ZAPIME_DEPLOYMENT_STATE=$root/deployment-state" "$root/config.env"; then
  printf 'ZAPIME_DEPLOYMENT_STATE=%s/deployment-state\n' "$root" >> "$root/config.env"
fi
# Refuse a pre-existing Compose project/volume belonging to another installation.
installation_id=$(sed -n 's/^ZAPIME_INSTALLATION_ID=//p' "$root/config.env")
[[ $installation_id =~ ^[0-9a-f]{32}$ ]] || { echo '受保护配置中的安装 ID 无效。' >&2; exit 1; }
for container in $(docker ps -aq --filter label=com.docker.compose.project=zapime); do
  owner=$(docker inspect --format '{{index .Config.Labels "io.zapime.installation"}}' "$container")
  [[ $owner == "$installation_id" ]] || { echo '检测到其他实例的 zapime Compose 项目，已保留其原数据。' >&2; exit 1; }
done
for volume in zapime_zapime-db zapime_zapime-caddy; do
  if docker volume inspect "$volume" >/dev/null 2>&1; then
    owner=$(docker volume inspect --format '{{index .Labels "io.zapime.installation"}}' "$volume")
    [[ $owner == "$installation_id" ]] || { echo '检测到其他实例的 ZapIME 数据卷，已保留其原数据。' >&2; exit 1; }
  fi
done
# Clone only the server and deployment tools; never download input-method models.
staging=$(mktemp -d "$root/releases/incoming.XXXXXX")
if [[ -n $verified_runtime ]]; then
  cp -R -- "$verified_runtime"/{deploy,services,scripts,manifest.json} "$staging/"
  sha=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["source"])' "$staging/manifest.json")
  bundle_id=$(sha256sum "$verified_runtime/zapime-runtime.zip")
  release="$root/releases/$sha-${bundle_id%% *}"
else
  # Each attempt owns a fresh directory under the locked installation.
  # Checkout also accesses the network for the selected blobs.
  sha=
  git_attempts=(1 2 3)
  if (( cn_download )); then
    echo '国内下载加速已启用，跳过 Git 拉取。'
    git_attempts=()
  fi
  for attempt in "${git_attempts[@]}"; do
    printf '正在精简下载服务端源码（第 %s/3 次）…\n' "$attempt"
    client=(git -C "$staging" -c http.version=HTTP/1.1 -c http.lowSpeedLimit=128 -c http.lowSpeedTime=30)
    "${client[@]}" init -q
    "${client[@]}" remote add origin https://github.com/ForceMind/ZapIME.git
    "${client[@]}" config --local remote.origin.promisor true
    "${client[@]}" config --local remote.origin.partialclonefilter blob:none
    "${client[@]}" sparse-checkout init --cone
    "${client[@]}" sparse-checkout set services/sync deploy scripts
    if LC_ALL=C GIT_TERMINAL_PROMPT=0 "${client[@]}" fetch -q --depth 1 --no-tags --filter=blob:none origin "$ref" 2>"$staging/.git/download-error" &&
       LC_ALL=C GIT_TERMINAL_PROMPT=0 "${client[@]}" checkout -q --detach FETCH_HEAD 2>>"$staging/.git/download-error"; then
      sha=$("${client[@]}" rev-parse HEAD)
      [[ $ref == main || $sha == "$ref" ]] || { echo '下载版本不匹配，已停止。' >&2; exit 1; }
      rm -f -- "$staging/.git/download-error"
      break
    fi
    unsupported=0
    if grep -Fq 'dumb http transport does not support' "$staging/.git/download-error"; then
      unsupported=1
      echo '当前网络不支持 Git 浅拉取。' >&2
    fi
    [[ $staging == "$root/releases/incoming."?????? ]] || exit 1
    rm -rf -- "$staging"
    if (( unsupported || attempt == 3 )); then break; fi
    echo "Git 下载中断，$((attempt * 2)) 秒后自动重试。" >&2
    sleep "$((attempt * 2))"
    staging=$(mktemp -d "$root/releases/incoming.XXXXXX")
  done
  if [[ -z $sha ]]; then
    (( wizard )) || { echo 'Git 下载失败，请检查网络后重试。' >&2; exit 1; }
    echo '下载 HTTPS 精简源码包。'
    if (( ! cn_download )); then staging=$(mktemp -d "$root/releases/incoming.XXXXXX"); fi
    archive="$staging/server-source.tar.gz"
    for attempt in 1 2 3; do
      prefix=
      if (( cn_download && attempt < 3 )); then prefix=https://gh-proxy.com/; fi
      if (( cn_download && attempt == 3 )); then echo '加速线路不可用，正在尝试 GitHub 直连。'; fi
      if curl -fsSL --proto '=https' --proto-redir '=https' --http1.1 --connect-timeout 12 --max-time 90 --max-filesize 2097152 \
          "${prefix}https://raw.githubusercontent.com/ForceMind/ZapIME/$ref/deploy/server-source.tar.gz" -o "$archive"; then
        break
      fi
      if (( attempt == 3 )); then
        rm -f -- "$archive"
        rmdir "$staging"
        echo '源码包下载失败，配置已保留。请检查网络后重跑同一命令。' >&2
        exit 1
      fi
      echo "源码包下载中断，$((attempt * 2)) 秒后自动重试。" >&2
      sleep "$((attempt * 2))"
    done
    # Generated from the runtime inputs listed in the install smoke test.
    expected=14e1056cb3d66beb79a2aff013250771efec8dd625a7f70093ac1cca3f07d801
    if ! printf '%s  %s\n' "$expected" "$archive" | sha256sum -c - >/dev/null; then
      rm -f -- "$archive"
      rmdir "$staging"
      echo '源码包摘要不匹配，已停止。' >&2
      exit 1
    fi
    python3 -I - "$archive" <<'PY'
from pathlib import Path
import sys
import tarfile

archive = Path(sys.argv[1])
with tarfile.open(archive, 'r:gz') as package:
    for item in package:
        if item.isdir():
            continue
        path = Path(item.name)
        if not item.isfile() or path.is_absolute() or '..' in path.parts:
            raise SystemExit('源码包包含无效文件。')
        dest = archive.parent / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open('xb') as output:
            output.write(package.extractfile(item).read())
        dest.chmod(0o755 if item.mode & 0o111 else 0o644)
PY
    rm -f -- "$archive"
    sha=$ref
    printf '%s\n' "$sha" > "$staging/source-revision"
    echo 'HTTPS 精简源码包校验通过。'
  fi
  release="$root/releases/$sha"
fi
# Only this public empty association list is mounted into the unprivileged
# service before an optional APK signer exists. Archives unpack under umask 077.
empty_links="$staging/services/sync/assetlinks-disabled.json"
if [[ -e $empty_links || -L $empty_links ]]; then
  [[ -f $empty_links && ! -L $empty_links && $(cat "$empty_links") == '[]' ]] ||
    { echo '默认 Android 应用关联文件异常。' >&2; exit 1; }
  chmod 0444 "$empty_links"
fi
if [[ -d $release ]]; then rm -rf "$staging"; else mv "$staging" "$release"; fi
unset ZAPIME_HOST_PORT
host_port=$(sed -n 's/^ZAPIME_HOST_PORT=//p' "$root/config.env")
if ! grep -q '^ZAPIME_HOST_PORT=' "$root/config.env"; then
  host_port=8787
fi
[[ $host_port =~ ^[1-9][0-9]{0,4}$ && $host_port -le 65535 ]] ||
  { echo '服务端口配置无效，请检查 config.env。' >&2; exit 1; }
export ZAPIME_HOST_PORT="$host_port"
export COMPOSE_PROJECT_NAME=zapime ZAPIME_ENV_FILE="$root/config.env"
compose=(docker compose --env-file "$root/config.env" -f "$release/services/sync/compose.yml")
if [[ -e $root/current ]]; then
  [[ -z $restore ]] || { echo '恢复仅支持全新安装。' >&2; exit 1; }
  current_release=$(readlink -f "$root/current")
  if (( wizard )) && [[ $current_release != "$release" ]]; then
    echo '检测到另一个已安装版本。请用现有升级入口升级，完成后再运行向导。' >&2
    exit 1
  fi
  if [[ -z $verified_runtime && $wizard == 0 ]]; then
    # The outer lock is held here; use the previous Compose file directly.
    COMPOSE_FILE="$root/current/services/sync/compose.yml" bash "$root/current/services/sync/backup.sh" \
      "$root/backups/legacy-$(date -u +%Y%m%dT%H%M%SZ)-$(openssl rand -hex 4).dump"
  elif [[ -n $oidc_config && $(readlink -f "$root/current") != "$release" ]]; then
    echo '请先在当前版本配置 OIDC，再更新版本。' >&2; exit 1
  fi
fi
https_verified=0
domain=$(sed -n 's/^ZAPIME_HOST=//p' "$root/config.env")
# Never change an installed endpoint, including upgrades from the implicit 8787.
choose_host_port() {
  local running suggested choice= config published
  running=$("${compose[@]}" ps --status running -q sync)
  if [[ -n $running ]]; then
    [[ $(docker port "$running" 8787/tcp) == "127.0.0.1:$host_port" ]] ||
      { echo '已运行服务的端口与配置不一致，请先检查。' >&2; exit 1; }
    return
  fi
  while true; do
    published=$(docker ps --format '{{.Ports}}')
    suggested=$(python3 -I - "$host_port" "${choice:-}" "$published" <<'PY'
import errno, re, socket, sys
start = int(sys.argv[1])
used = {int(p) for p in re.findall(r'(?:127\.0\.0\.1|0\.0\.0\.0|\[::\]):(\d+)->\d+/tcp', sys.argv[3])}
def available(port):
    if port in used:
        return False
    with socket.socket() as probe:
        probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            probe.bind(('127.0.0.1', port))
            probe.listen(1)
        except OSError as error:
            if error.errno in (errno.EADDRINUSE, errno.EACCES):
                return False
            raise
        return True
if sys.argv[2]:
    print('ok' if available(int(sys.argv[2])) else 'busy')
else:
    for offset in range(65535):
        port = (start - 1 + offset) % 65535 + 1
        if available(port):
            print(port)
            break
    else:
        sys.exit('没有可用的服务端口。')
PY
)
    if [[ $suggested == ok ]]; then break; fi
    if [[ $suggested == busy ]]; then
      printf '端口 %s 已被占用或不可用，请重新选择。\n' "$choice" >&3
      choice=
      continue
    fi
    if [[ $suggested != "$host_port" ]]; then
      printf '端口 %s 已被占用或不可用。\n' "$host_port" >&3
    elif grep -q '^ZAPIME_HOST_PORT=' "$root/config.env"; then
      return
    fi
    printf '推荐端口：%s\n' "$suggested" >&3
    IFS= read -r -p '服务端口（回车接受推荐，输入 q 退出）：' choice <&3 || choice=q
    [[ $choice != q ]] || exit 2
    choice=${choice:-$suggested}
    if ! [[ $choice =~ ^[1-9][0-9]{0,4}$ && $choice -le 65535 ]]; then
      echo '请输入 1 到 65535 之间的端口号。' >&3
      choice=
    fi
  done
  config=$(mktemp "$root/config.env.incoming.XXXXXX")
  sed '/^ZAPIME_HOST_PORT=/d' "$root/config.env" > "$config"
  printf 'ZAPIME_HOST_PORT=%s\n' "$choice" >> "$config"
  flush_state "$config"
  mv -Tf -- "$config" "$root/config.env"
  flush_state "$root"
  host_port=$choice
  export ZAPIME_HOST_PORT="$host_port"
}
if (( local_first )) && [[ -z $domain && ! -e $root/current ]]; then
  choose_host_port
fi
verify_public_https() {
  local code
  code=$(curl --connect-timeout 3 --max-time 5 --fail --silent -o /dev/null -w '%{http_code}' \
    "https://$domain/.well-known/zapime-deploy/$installation_id") || return 1
  [[ $code == 204 ]] || return 1
  curl --connect-timeout 3 --max-time 5 --fail --silent --max-filesize 8192 -w '\n%{http_code}' "https://$domain/healthz" | \
    python3 -c 'import json,sys; body, status = sys.stdin.read(8200).rsplit("\n", 1); v=json.loads(body); sys.exit(not (status == "200" and v.get("status")=="ready" and v.get("protocol")==1))' 2>/dev/null
}
wait_local_sync() {
  local_sync_ready=0
  for attempt in {1..20}; do
    if curl --noproxy 127.0.0.1 --connect-timeout 1 --max-time 2 --fail --silent \
        "http://127.0.0.1:$host_port/healthz" >/dev/null; then
      local_sync_ready=1
      break
    fi
    sleep 1
  done
  [[ $local_sync_ready == 1 ]] || { echo '同步容器已启动，但 HTTP 健康检查未通过。' >&2; exit 1; }
}
if (( wizard )); then
  printf '\n[2/5] 安装并启动服务（默认使用本机数据库）\n' >&3
fi
if [[ $proxy == caddy && $local_first == 0 && ! -e $root/current && -z $("${compose[@]}" ps --status running -q https) ]]; then
  check_caddy_ports
fi
if [[ -z $verified_runtime ]]; then "${compose[@]}" build sync; fi
storage_backend=$(sed -n 's/^ZAPIME_OBJECT_BACKEND=//p' "$root/config.env")
if [[ $storage_backend == s3 ]]; then
  "${compose[@]}" run --rm --no-deps -T sync check-storage
  if (( wizard )); then echo '外部存储读写检查 [通过]'; else echo 'Storage [PASS] S3 write, read and delete checked.'; fi
fi
if [[ -n $verified_runtime ]]; then
  source "$release/deploy/upgrade.sh"
  begin_upgrade
fi
"${compose[@]}" up -d --wait db
if [[ $storage_backend != s3 ]]; then
  "${compose[@]}" run --rm --no-deps -T sync check-storage
  if (( local_first )); then
    echo '本地存储检查 [通过]'
  elif (( wizard )); then
    echo '资料存储检查 [通过]'
  else
    echo 'Storage [PASS] PostgreSQL configuration checked.'
  fi
fi
if (( local_first )); then
  if [[ $proxy == existing ]]; then "${compose[@]}" stop https; fi
  "${compose[@]}" up -d --wait sync
  wait_local_sync
  # Confirm that this running instance is still protected during the handoff.
  [[ $(curl --noproxy 127.0.0.1 --connect-timeout 2 --max-time 5 --silent -o /dev/null -w '%{http_code}' \
    "http://127.0.0.1:$host_port/console/") == 503 ]] || { echo '首装保护尚未生效，请检查服务后重试。' >&2; exit 1; }
  printf '\n本地服务已启动，服务端口：%s\n本地地址：http://127.0.0.1:%s\n' "$host_port" "$host_port" >&3
  printf '\n[3/5] 配置公开 HTTPS\n' >&3
  if [[ -z $domain ]]; then
    if (( ! proxy_explicit )); then
      while :; do
        read -r -p 'HTTPS 接入方式 [tunnel/caddy]（默认 tunnel）：' selected_proxy <&3 || exit 2
        case ${selected_proxy:-tunnel} in
          tunnel) proxy=existing; break ;;
          caddy)
            if [[ -n $("${compose[@]}" ps --status running -q https) ]] || check_caddy_ports; then
              proxy=caddy; break
            fi ;;
          *) echo '请选择 tunnel 或 caddy。' >&2 ;;
        esac
      done
    fi
    if [[ $proxy == existing ]]; then
      # Discard only a Caddy container started by this pending installation.
      "${compose[@]}" stop https
      printf '请在 Cloudflare 创建或复用隧道，公开主机名的服务类型选择 HTTP。\n服务地址填写 http://127.0.0.1:%s。\n' "$host_port" >&3
      read -r -p '隧道配置完成后按回车继续（输入 q 退出）：' again <&3 || again=q
      [[ $again != q ]] || { echo '首次安装待继续，请再次执行同一条安装命令。' >&2; exit 2; }
    else
      printf '请先让域名解析到本服务器，并开放入站 80 和 443 端口。\n' >&3
    fi
    while :; do
      read -r -p '请输入 HTTPS 访问域名（仅主机名）：' domain <&3 || domain=q
      [[ $domain != q ]] || { echo '首次安装待继续，请再次执行同一条安装命令。' >&2; exit 2; }
      if [[ ${#domain} -gt 253 || $domain != *.* || ! $domain =~ ^[a-zA-Z0-9]([a-zA-Z0-9.-]*[a-zA-Z0-9])?$ || $domain == *..* ]]; then
        echo '请输入有效域名，不含协议、端口或路径。' >&2
        continue
      fi
      domain=${domain,,}
      if [[ $proxy == caddy ]]; then
        # Start Caddy with this tentative hostname without persisting it.
        ZAPIME_HOST="$domain" "${compose[@]}" --profile https up -d --wait
      fi
      count=3
      [[ $proxy != caddy ]] || count=30
      for (( attempt=1; attempt<=count; attempt++ )); do
        if verify_public_https; then https_verified=1; break; fi
        [[ $attempt == "$count" ]] || sleep 2
      done
      if [[ $https_verified == 1 ]]; then
        # This origin is now the account identity. Save it before creating any
        # administrator or key material, and never change it during retries.
        config=$(mktemp "$root/config.env.incoming.XXXXXX")
        sed '/^ZAPIME_HOST=/d; /^ZAPIME_HTTPS_MODE=/d' "$root/config.env" > "$config"
        printf 'ZAPIME_HOST=%s\nZAPIME_HTTPS_MODE=%s\n' "$domain" "$proxy" >> "$config"
        flush_state "$config"
        mv -Tf -- "$config" "$root/config.env"
        flush_state "$root"
        break
      fi
      echo 'HTTPS 校验失败，请检查隧道、DNS 和证书，或重新填写域名。' >&2
    done
  else
    # The saved origin can already have an account bound to it. A retry must
    # use this identity and re-verify its actual instance route.
    printf '继续已核验的服务器域名 https://%s\n' "$domain" >&3
    if [[ $proxy == caddy ]]; then "${compose[@]}" --profile https up -d --wait; fi
    until verify_public_https; do
      read -r -p 'HTTPS 尚未就绪，检查配置后按回车重试（输入 q 退出）：' again <&3 || again=q
      [[ $again != q ]] || exit 2
    done
    https_verified=1
  fi
  printf 'HTTPS [通过] https://%s\n' "$domain" >&3
fi
if [[ -n $oidc_config ]]; then
  oidc_args=()
  [[ -z $android_signer ]] || oidc_args+=(--signer "$android_signer")
  [[ -z $oidc_account ]] || oidc_args+=(--account "$oidc_account")
  python3 "$release/deploy/oidc_setup.py" "$root" "$oidc_config" "$oidc_jwks" "$oidc_subject" "${oidc_args[@]}"
fi
if (( wizard )); then
  printf '\n[4/5] 初始化管理员和后台托管密钥\n' >&3
  console_args=()
  [[ -z $android_signer ]] || console_args+=(--android-signer "$android_signer")
  python3 -I "$release/deploy/console_setup.py" "$root" --builtin-prepare "${console_args[@]}" <&3 >&3
fi
if [[ -n $restore ]]; then bash "$release/services/sync/restore.sh" "$restore"; fi
if (( wizard )); then
  printf '\n检查首位本地管理员，首次创建时将自动生成登录信息。\n' >&3
  bootstrap_args=()
  (( ! external_oidc )) || bootstrap_args+=(--external-oidc)
  python3 -I "$release/deploy/console_setup.py" "$root" --bootstrap-admin "$release/services/sync/compose.yml" "${console_args[@]}" "${bootstrap_args[@]}" <&3 >&3 || {
    result=$?
    if [[ $result == 2 ]]; then echo "已暂停，重跑同一命令可继续。" >&3; fi
    exit "$result"
  }
elif [[ -f $root/oidc/binding.json ]]; then
  case $(cat "$root/oidc/binding-mode") in
    bootstrap) bind=bootstrap-oidc-account ;;
    bind) bind=bind-oidc-account ;;
    *) echo 'OIDC 绑定方式无效。' >&2; exit 1 ;;
  esac
  "${compose[@]}" run --rm --no-deps -T sync "$bind" < "$root/oidc/binding.json"
fi
if [[ $proxy == existing ]]; then "${compose[@]}" stop https; fi
"${compose[@]}" up -d --wait sync
wait_local_sync
if [[ ! -f $root/owner.json && ! -f $root/oidc/binding.json && -z $restore ]] && ! grep -Fxq 'ZAPIME_BUILTIN_ACCOUNTS=1' "$root/config.env"; then
  owner=$(mktemp "$root/owner.json.incoming.XXXXXX")
  "${compose[@]}" exec -T sync zapime-sync provision 'Server owner' > "$owner"
  ln "$owner" "$root/owner.json"; rm -f "$owner"
fi
https_verified=0
domain=$(sed -n 's/^ZAPIME_HOST=//p' "$root/config.env")
verify_public_app_link() {
  local assetlinks
  [[ $https_verified == 1 ]] || return 1
  assetlinks=$(sed -n 's/^ZAPIME_ASSETLINKS=//p' "$root/config.env")
  if [[ $assetlinks == \'*\' ]]; then assetlinks=${assetlinks:1:${#assetlinks}-2}; fi
  [[ $assetlinks == "$root/"* && -f $assetlinks ]] || return 1
  curl --connect-timeout 3 --max-time 5 --fail --silent --max-filesize 8192 -w '\n%{http_code}' \
    "https://$domain/.well-known/assetlinks.json" |
    python3 -c 'import json,sys; body, status = sys.stdin.read(8200).rsplit("\n",1); sys.exit(status != "200" or json.loads(body) != json.load(open(sys.argv[1])))' \
      "$assetlinks" 2>/dev/null
}
if [[ $proxy == caddy ]]; then
  "${compose[@]}" --profile https up -d --wait
  # Verify the domain and certificate; do not claim success from localhost alone.
  for attempt in {1..30}; do
    if verify_public_https; then https_verified=1; break; fi
    sleep 2
  done
  [[ $https_verified == 1 || $wizard == 1 ]] || { echo '本地服务已就绪，公开 HTTPS 未连接到本实例。请检查 DNS、端口和 Caddy 日志后重试。' >&2; exit 1; }
else
  for attempt in {1..3}; do
    if verify_public_https; then https_verified=1; break; fi
    [[ $attempt == 3 ]] || sleep 1
  done
fi
if [[ -n $verified_runtime ]]; then
  if [[ ${upgrading:-0} == 1 && -f $root/public-https.verified && $https_verified != 1 ]]; then
    echo '此前核验的公开路由目前不可用，新版本保持冻结。' >&2; exit 1
  fi
  if [[ ${upgrading:-0} == 1 && -f $root/public-app-link.verified ]] && ! verify_public_app_link; then
    echo '此前核验的 Android 应用关联目前不可用，新版本保持冻结。' >&2; exit 1
  fi
  verify_upgrade
fi
if (( local_first )); then
  until [[ $https_verified == 1 ]]; do
    read -r -p 'HTTPS 尚未就绪，检查配置后按回车重试（输入 q 退出）：' again <&3 || again=q
    [[ $again != q ]] || exit 2
    if verify_public_https; then https_verified=1; fi
  done
  # The account status command can also check schema/storage. Finish it while
  # the HTTP interface is still locked, before the operator opens the backend.
  admin_account=$("${compose[@]}" run --rm --no-deps -T sync local-admin-status |
    python3 -I -c 'import json,sys,uuid; data=json.load(sys.stdin); assert data.get("ready") is True; print(uuid.UUID(data["account_id"]))')
fi
if [[ $https_verified == 1 ]]; then : > "$root/public-https.verified"; fi
ln -sfn "$release" "$root/current.next"; mv -Tf "$root/current.next" "$root/current"
if [[ -n $verified_runtime ]]; then finish_upgrade; fi
install -m 755 "$release/deploy/manage.sh" /usr/local/bin/zapime
# Daily recoverable backup, no automatic deletion of user archives.
if [[ -d /run/systemd/system ]]; then
  cat > /etc/systemd/system/zapime-backup.service <<'UNIT'
[Unit]
Description=ZapIME database and ciphertext object backup
After=docker.service
[Service]
Type=oneshot
UMask=0077
ExecStart=/usr/local/bin/zapime backup
UNIT
  cat > /etc/systemd/system/zapime-backup.timer <<'UNIT'
[Unit]
Description=Daily ZapIME backup
[Timer]
OnCalendar=daily
Persistent=true
[Install]
WantedBy=timers.target
UNIT
  systemctl daemon-reload
  systemctl enable --now zapime-backup.timer >/dev/null
fi
# Only this installation's barrier is removed. The existing upgrade freeze
# and journal are independent. At this point the verified release is current,
# the administrator exists, and the public instance has been rechecked.
if (( local_first )); then
  flush_state "$root"
  rm -f -- "$installing"
  flush_state "$root/deployment-state"
fi
app_link_verified=0
if verify_public_app_link; then
  : > "$root/public-app-link.verified"
  app_link_verified=1
fi
if (( wizard )); then
  printf '\n服务已部署，版本 %s\n管理命令：sudo zapime\n' "$sha" >&3
  if [[ $https_verified == 1 ]]; then printf 'HTTPS [通过] https://%s\n' "$domain" >&3; fi
  if [[ $app_link_verified == 1 ]]; then echo 'Android 应用关联 [通过]' >&3; fi
else
printf '\nZapIME installed: %s\nStatus: sudo zapime status\nStorage check: sudo zapime check-storage\nBackup: sudo zapime backup\n' "$sha"
if [[ -f $root/owner.json ]]; then echo 'Access credentials: /opt/zapime/owner.json (root only; E2EE keys are client-owned)'; fi
if [[ $https_verified == 1 ]]; then printf 'HTTPS [PASS] https://%s\n' "$domain"
else echo "HTTPS [待配置] 请将现有反向代理指向 127.0.0.1:$host_port。"; fi
if grep -Fxq 'ZAPIME_BUILTIN_ACCOUNTS=1' "$root/config.env"; then
  echo 'Local accounts [CONFIGURED] Public client configuration: /opt/zapime/builtin/android.json and /opt/zapime/builtin/windows.json'
  if [[ $app_link_verified == 1 ]]; then
    echo 'App Link [PASS] Public association matches the selected APK certificate.'
  else
    echo 'App Link [PENDING] Set the candidate APK certificate fingerprint to verify public association.'
  fi
  if [[ -f $root/oidc/binding.json ]]; then echo 'External OIDC [CONFIGURED]'; else echo 'External OIDC [OPTIONAL / NOT CONFIGURED]'; fi
elif [[ -f $root/oidc/binding.json ]]; then
  echo 'OIDC [CONFIGURED] Account binding persisted. Validate actual browser login with the candidate APK.'
  echo 'Android deployment JSON: /opt/zapime/oidc/android.json'
  if [[ $app_link_verified == 1 ]]; then
    echo 'App Link [PASS] Public association matches the selected APK certificate.'
  else
    echo 'App Link [PENDING] Publish the association for the candidate APK signer and verify public HTTPS.'
  fi
else echo 'OIDC [PENDING] Provide the verified identity configuration for Android sign-in.'; fi
fi

configure_tunnel_connector() {
  local name=zapime-tunnel folder="$root/tunnel" token_file staged token owner
  local replace=${1:-0} managed=0
  local image='cloudflare/cloudflared@sha256:55c7e3e8d89d5e8d20b75a82f3602cbf98e06db406e73e282073cfdc5a9a3af6'
  token_file="$folder/token"
  if docker container inspect "$name" >/dev/null 2>&1; then
    owner=$(docker container inspect --format '{{index .Config.Labels "io.zapime.installation"}}' "$name") || return 1
    if [[ $owner != "$installation_id" ]]; then
      echo '检测到自管 Tunnel 容器。请在 Cloudflare 中复用该连接器。' >&2
      return 0
    fi
    managed=1
  fi
  [[ ! -L $folder && ! -L $token_file ]] || { echo 'Tunnel 凭据路径不可使用符号链接。' >&2; return 1; }
  if [[ ! -f $token_file || $replace == 1 ]]; then
    printf '如果这台服务器尚未运行 Tunnel 连接器，可在 Cloudflare 创建 Tunnel 后粘贴连接器 token。已有连接器请直接回车。\n' >&3
    read -r -s -p 'Cloudflare Tunnel 连接器令牌（复用已有连接器直接回车）：' token <&3 || return 1
    printf '\n' >&3
    [[ -n $token ]] || return 0
    [[ ${#token} -ge 32 && ${#token} -le 4096 && $token =~ ^[A-Za-z0-9_+/=-]+$ ]] ||
      { echo 'Tunnel token 格式不符，请输入 Cloudflare 的连接器 token。' >&2; return 1; }
    install -d -o root -g 65532 -m 0750 "$folder" || return 1
    staged=$(mktemp "$folder/token.incoming.XXXXXX") || return 1
    if ! printf '%s\n' "$token" > "$staged" || ! chown 0:65532 "$staged" || ! chmod 0640 "$staged"; then
      rm -f -- "$staged"
      return 1
    fi
    unset token
    if [[ $replace == 1 ]]; then
      if ! mv -Tf -- "$staged" "$token_file"; then rm -f -- "$staged"; return 1; fi
    else
      if ! ln -- "$staged" "$token_file"; then rm -f -- "$staged"; return 1; fi
      rm -f -- "$staged"
    fi
  fi
  if [[ $managed == 1 ]]; then
    if [[ $replace == 1 ]]; then
      docker restart "$name" >/dev/null
    else
      docker start "$name" >/dev/null
    fi
    return
  fi
  docker run -d --name "$name" --label "io.zapime.installation=$installation_id" \
    --restart unless-stopped --network host --user 65532:65532 --read-only --cap-drop ALL \
    --security-opt no-new-privileges --log-driver local \
    -v "$token_file:/run/zapime-tunnel-token:ro,Z" \
    "$image" tunnel --no-autoupdate run --token-file /run/zapime-tunnel-token >/dev/null
}

if (( wizard )); then
  printf '\n[5/5] 验证公开 HTTPS 和首位管理员登录\n' >&3
  if [[ $https_verified == 0 && $proxy == existing ]]; then
    printf '请在 Cloudflare 将公开主机 %s 指向 http://127.0.0.1:%s。\n' "$domain" "$host_port" >&3
    echo '已有连接器可在 Cloudflare 中自行配置。' >&3
  fi
  until [[ $https_verified == 1 ]]; do
    if [[ $proxy == existing ]]; then
      printf '请将宿主机 Cloudflare Tunnel 的公开主机 %s 指向 http://127.0.0.1:%s。\n' "$domain" "$host_port" >&3
      echo '输入 r 可重新输入由本安装管理的连接器 token。' >&3
    else
      printf '请检查域名 %s 的 DNS 和入站 80/443。\n' "$domain" >&3
    fi
    read -r -p 'HTTPS 配置完成后按回车检查（输入 q 退出）：' again <&3 || again=q
    [[ $again != q ]] || { echo 'HTTPS [待核验] 可再次执行同一命令继续检查。' >&2; exit 2; }
    if [[ $again == r && $proxy == existing ]]; then
      configure_tunnel_connector 1 || echo 'Tunnel 连接器还未就绪，可重新输入 token 或检查现有连接器。' >&2
    fi
    if verify_public_https; then
      https_verified=1
      : > "$root/public-https.verified"
      printf 'HTTPS [通过] https://%s\n' "$domain" >&3
    fi
  done
  admin_url="https://$domain/console/admin/"
  user_url="https://$domain/console/"
  if [[ $(curl -sS --connect-timeout 3 --max-time 8 -o /dev/null -w '%{http_code}' "$admin_url") != 200 ||
        $(curl -sS --connect-timeout 3 --max-time 8 -o /dev/null -w '%{http_code}' "https://$domain/console/api/session") != 401 ]]; then
    echo '管理后台 [待就绪] 后台或会话入口未就绪。请检查公开路由后重试。' >&2
    exit 2
  fi
  # Resolve the bootstrap identity before inviting a login. The status command
  # also runs schema checks and must finish before the interactive handoff.
  if [[ -z ${admin_account:-} ]]; then
    admin_account=$("${compose[@]}" run --rm --no-deps -T sync local-admin-status |
      python3 -I -c 'import json,sys,uuid; data=json.load(sys.stdin); assert data.get("ready") is True; print(uuid.UUID(data["account_id"]))')
  fi
  printf '管理后台 [就绪]\n用户中心 %s\n管理后台 %s\n' "$user_url" "$admin_url" >&3
  admin_session_ready() {
    local result
    result=$("${compose[@]}" exec -T db psql -X -U zapime -d zapime -Atq -v ON_ERROR_STOP=1 -c "
      SELECT EXISTS(
        SELECT 1 FROM zapime_console_sessions s
        JOIN zapime_devices d ON d.id=s.device_id AND d.account_id=s.account_id AND d.token_hash=s.device_token_hash
        JOIN zapime_accounts a ON a.id=s.account_id
        JOIN zapime_oidc_subjects b ON b.account_id=s.account_id AND b.issuer=s.issuer AND b.subject=s.subject
        JOIN zapime_local_accounts u ON u.account_id=s.account_id
        WHERE s.account_id='$admin_account' AND s.expires_at>clock_timestamp()
          AND NOT u.initial_password AND u.is_admin
          AND a.disabled_at IS NULL AND d.revoked_at IS NULL AND d.expires_at>clock_timestamp()
          AND EXISTS(
            SELECT 1 FROM zapime_console_audit l
            WHERE l.actor_account_id=s.account_id AND l.target_account_id=s.account_id
              AND l.actor_issuer=s.issuer AND l.actor_subject=s.subject AND l.action='accounts.list'
              AND l.created_at>=s.expires_at-interval '30 minutes'
          )
      )" ) || return 1
    [[ $result == t ]]
  }
  printf '请打开管理后台。首次登录请修改初始密码，再登录进入用户管理。验证完成后自动结束。\n' >&3
  printf '输入 q 回车可退出等待。若遗失初始密码，退出后执行 sudo zapime reissue-admin。\n' >&3
  deadline=$((SECONDS+900))
  until admin_session_ready; do
    if (( SECONDS >= deadline )); then again=q
    elif read -r -t 3 again <&3; then :
    elif (( $? <= 128 )); then again=q
    else continue; fi
    [[ $again != q ]] || { echo '管理员登录 [待核验] 服务已运行，可重跑同一命令继续检查。' >&3; exit 2; }
  done
  printf '\n安装成功，管理员登录 [通过]\n管理后台：%s\n用户中心：%s\n运维命令：sudo zapime status / doctor / backup\n' "$admin_url" "$user_url" >&3
fi
