#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
[[ $EUID == 0 ]] || { echo '请使用 sudo 运行' >&2; exit 1; }
root=${ZAPIME_INSTALL_DIR:-/opt/zapime}
[[ -f $root/config.env && -d $root/current/services/sync ]] || { echo '未找到闪电输入法服务' >&2; exit 1; }
unset ZAPIME_HOST_PORT
host_port=$(sed -n 's/^ZAPIME_HOST_PORT=//p' "$root/config.env")
if ! grep -q '^ZAPIME_HOST_PORT=' "$root/config.env"; then
  host_port=8787
fi
[[ $host_port =~ ^[1-9][0-9]{0,4}$ && $host_port -le 65535 ]] ||
  { echo '服务端口配置无效，请检查 config.env。' >&2; exit 1; }
export ZAPIME_HOST_PORT="$host_port"
export COMPOSE_PROJECT_NAME=zapime ZAPIME_ENV_FILE="$root/config.env"
cd "$root/current/services/sync"
export COMPOSE_FILE="$PWD/compose.yml"
compose=(docker compose --env-file "$ZAPIME_ENV_FILE" -f "$COMPOSE_FILE")
action=${1:-status}
case "$action" in
  status|logs|doctor|update) ;;
  *)
    exec 9>"$root/install.lock"
    flock -n 9 || { echo '已有安装或管理操作正在进行。' >&2; exit 1; }
    [[ ! -f $root/upgrade.pending ]] ||
      { echo '升级待完成，请运行 zapime status 并使用原版本继续。' >&2; exit 1; } ;;
esac

local_health() {
  curl --connect-timeout 3 --max-time 5 --fail --silent --show-error "http://127.0.0.1:$host_port/healthz"
  echo
}

show_status() {
  printf '本地地址：http://127.0.0.1:%s\n' "$host_port"
  printf '当前版本：%s\n' "$(basename "$(readlink -f "$root/current")")"
  "${compose[@]}" ps
  local container
  container=$("${compose[@]}" ps --status running -q sync)
  if [[ -n $container ]]; then
    docker inspect --format '同步服务镜像：{{.Image}}' "$container"
    "${compose[@]}" exec -T db psql -U zapime -d zapime -Atc "SELECT '数据库版本：' || version FROM zapime_schema WHERE id=1"
  fi
  if [[ -f $root/upgrade.pending ]]; then
    printf '升级待完成，目标版本：%s\n备份：%s\n阶段：%s\n' \
      "$(basename "$(sed -n '2p' "$root/upgrade.pending")")" \
      "$(sed -n '3p' "$root/upgrade.pending")" "$(sed -n '4p' "$root/upgrade.pending")"
  fi
  [[ ! -f $root/deployment-state/frozen ]] || echo '同步写入已冻结。'
  local_health
}

doctor() {
  local host instance code result=0 assetlinks
  local_health || result=1
  host=$(sed -n 's/^ZAPIME_HOST=//p' "$ZAPIME_ENV_FILE")
  instance=$(sed -n 's/^ZAPIME_INSTALLATION_ID=//p' "$ZAPIME_ENV_FILE")
  code=$(curl --connect-timeout 3 --max-time 5 --fail --silent -o /dev/null -w '%{http_code}' \
      "https://$host/.well-known/zapime-deploy/$instance") || code=0
  if [[ $code == 204 ]]; then echo '公网 HTTPS [通过]'
  else echo '公网 HTTPS [待检查] 请核对域名解析和反向代理。'; result=1; fi
  if grep -Fxq 'ZAPIME_BUILTIN_ACCOUNTS=1' "$ZAPIME_ENV_FILE"; then
    "${compose[@]}" exec -T sync zapime-sync local-admin-status |
      python3 -I -c 'import json,sys; d=json.load(sys.stdin); print("本地管理员 [已就绪]" if d.get("ready") is True else "本地管理员 [未就绪]"); sys.exit(d.get("ready") is not True)' || result=1
    echo '通用客户端可在「账号与同步」中填写服务器地址。'
  elif [[ -f $root/oidc/android.json ]]; then
    echo '外部登录 [已配置] 浏览器登录需要已关联签名的安卓包。'
  else
    echo '外部登录 [待配置]'; result=1
  fi
  if [[ -f $root/builtin/android.json || -f $root/oidc/android.json ]]; then
    assetlinks=$(sed -n 's/^ZAPIME_ASSETLINKS=//p' "$ZAPIME_ENV_FILE")
    if [[ $assetlinks == \'*\' ]]; then assetlinks=${assetlinks:1:${#assetlinks}-2}; fi
    if [[ -z $assetlinks && -f $root/builtin/android.json && ! -f $root/oidc/android.json ]]; then
      echo '安卓应用链接 [可选] 内置账号登录不需要回跳证书。'
    elif [[ $assetlinks == "$root/"* && -f $assetlinks && $code == 204 ]] &&
      curl --connect-timeout 3 --max-time 5 --fail --silent --max-filesize 8192 -w '\n%{http_code}' "https://$host/.well-known/assetlinks.json" |
        python3 -c 'import json,sys; body,status=sys.stdin.read(8200).rsplit("\n",1); sys.exit(status != "200" or json.loads(body) != json.load(open(sys.argv[1])))' "$assetlinks" 2>/dev/null; then
      echo '安卓应用链接 [通过]'
    else echo '安卓应用链接 [待检查]'; result=1; fi
  fi
  return "$result"
}

case "$action" in
  reissue-admin)
    [[ $# == 1 ]] || exit 2
    python3 -I "$root/current/deploy/console_setup.py" "$root" --reissue-admin "$COMPOSE_FILE" </dev/tty >/dev/tty ;;
  status) show_status ;;
  doctor) doctor ;;
  update)
    if [[ $# == 1 || ( $# == 2 && $2 == --direct ) ]]; then
      [[ -f $root/release-trust.sha256 && -f $root/current/deploy/release.sh ]] ||
        { echo '当前安装缺少正式发布更新器，请使用匹配原签名的发布包。' >&2; exit 1; }
      shift
      exec bash "$root/current/deploy/release.sh" --update "$@"
    fi
    [[ $# == 3 || $# == 4 ]] || { echo '用法：zapime update <HTTPS发布目录或安装包绝对目录> 版本号 [镜像包]' >&2; exit 1; }
    [[ -f $root/release-trust.sha256 && -f $root/current/deploy/bootstrap.sh ]] ||
      { echo '此更新方式需要已配置的可信发布签名。' >&2; exit 1; }
    kind=--source
    if [[ $2 == /* ]]; then kind=--bundle; fi
    args=()
    [[ $# != 4 ]] || args+=(--image-archive "$4")
    exec bash "$root/current/deploy/bootstrap.sh" --install "$kind" "$2" --version "$3" \
      --key-sha256 "$(cat "$root/release-trust.sha256")" -- "${args[@]}" ;;
  logs) "${compose[@]}" logs --tail 100 sync ;;
  stop) "${compose[@]}" --profile https stop ;;
  start)
    mode=$(sed -n 's/^ZAPIME_HTTPS_MODE=//p' "$ZAPIME_ENV_FILE")
    if [[ ${mode:-caddy} == caddy ]]; then "${compose[@]}" --profile https up -d --wait; else "${compose[@]}" up -d --wait db sync; fi ;;
  backup)
    destination=${2:-$root/backups/$(date -u +%Y%m%dT%H%M%SZ).dump}
    install -d -m 700 "$root/backups"
    bash backup.sh "$destination" ;;
  restore)
    [[ $# == 2 ]] || { echo '用法：zapime restore /备份绝对路径/backup.dump（要求空数据库，先停止同步）' >&2; exit 1; }
    bash restore.sh "$2" ;;
  restore-objects)
    [[ $# == 2 && -f $2 ]] || { echo '用法：zapime restore-objects /absolute/path/backup.dump.objects.tar' >&2; exit 1; }
    "${compose[@]}" run --rm --no-deps -T sync import-objects < "$2"
    "${compose[@]}" run --rm --no-deps -T sync verify-objects ;;
  verify-objects) "${compose[@]}" run --rm --no-deps -T sync verify-objects ;;
  check-storage) "${compose[@]}" run --rm --no-deps -T sync check-storage ;;
  recover-device)
    [[ $# == 2 ]] || { echo '用法：zapime recover-device device-uuid' >&2; exit 1; }
    "${compose[@]}" run --rm --no-deps -T sync recover-device "$2" ;;
  *) echo '用法：zapime {status|doctor|logs|reissue-admin|update [--direct]|start|stop|backup [file]|restore file|restore-objects file|verify-objects|check-storage|recover-device uuid}' >&2; exit 1 ;;
esac
