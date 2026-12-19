#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
cd "$(dirname "$0")"
file=${1:?用法：restore.sh /备份绝对路径/backup.dump}
[[ $file == /* && -f "$file" && -f "$file.objects.tar" ]] || { echo '恢复需要数据库备份和配套的 .objects.tar 文件' >&2; exit 1; }
compose=(docker compose)
if [[ -n ${ZAPIME_ENV_FILE:-} ]]; then compose+=(--env-file "$ZAPIME_ENV_FILE"); fi
[[ -z $("${compose[@]}" ps --status running -q sync) ]] || { echo '恢复前请停止同步服务' >&2; exit 1; }
tables=$("${compose[@]}" exec -T db psql -U zapime -d zapime -Atc "SELECT count(*) FROM pg_tables WHERE schemaname='public'")
[[ $tables == 0 ]] || { echo '只能恢复到新的空数据库' >&2; exit 1; }
"${compose[@]}" exec -T db pg_restore -U zapime -d zapime --single-transaction --exit-on-error --no-owner --no-acl < "$file"
# Browser cookies and pending OAuth handshakes are live credentials, not data
# recovery state. Never revive them from a restored snapshot. Older schemas
# without Console tables continue to restore through the same path.
"${compose[@]}" exec -T db psql -U zapime -d zapime -v ON_ERROR_STOP=1 -c '
DO $$ BEGIN
  IF to_regclass('\''public.zapime_console_sessions'\'') IS NOT NULL THEN
    UPDATE zapime_devices SET revoked_at=COALESCE(revoked_at,now())
      WHERE id IN (SELECT device_id FROM zapime_console_sessions);
    DELETE FROM zapime_console_sessions;
    DELETE FROM zapime_console_logins;
    IF to_regclass('\''public.zapime_local_tokens'\'') IS NOT NULL THEN
      DELETE FROM zapime_local_tokens;
    END IF;
  END IF;
END $$;' >/dev/null
refs=$("${compose[@]}" exec -T db psql -U zapime -d zapime -Atc "SELECT count(*) FROM zapime_operations WHERE change->>'storage_version'='2'")
if (( refs > 0 )); then
  "${compose[@]}" run --rm --no-deps -T sync import-objects < "$file.objects.tar"
fi
"${compose[@]}" run --rm --no-deps -T sync verify-objects
echo '数据库与对象导入完成，浏览器会话已失效。请确认已恢复原控制台主密钥后再启动同步，客户端仍需保留恢复资料。'
