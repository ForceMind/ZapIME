# SPDX-License-Identifier: GPL-3.0-only
"""Fresh CI emulator, disposable database and stock browser. No credential logging."""
from contextlib import nullcontext
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile

from android_a3_modern_oidc import (
    OUTPUT, MAIN_PACKAGE, Adb, Rejected, bounds, build_apks, checked, click_text,
    guard, read_https, require, stock_browser, tunnel, wait_for, window_nodes,
)
from android_a3_oidc import open_sync_account


def exercise(report, adb, api, folder, pair=None):
    identity = guard(adb, api)
    require(not adb.shell("pm", "path", MAIN_PACKAGE, check=False), "existing_installation")
    marker = "/data/local/tmp/builtin-" + identity + ".xml"
    adb.run("shell", "test", "!", "-e", marker)
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    report["stage"] = "isolated_https"
    if pair:
        port, assigned = pair[0]
    with (nullcontext(assigned) if pair else tunnel(folder, port, "builtin", report)) as origin:
        apks, fingerprint = build_apks(folder, origin, origin, "zapime-native", builtin=True)
        master = folder / "master"
        master.write_bytes(secrets.token_bytes(32))
        master.chmod(0o600)
        links = folder / "links.json"
        relation = "delegate_permission/common.handle_all_urls"
        links.write_text(json.dumps([{"relation": [relation], "target": {
            "namespace": "android_app", "package_name": MAIN_PACKAGE,
            "sha256_cert_fingerprints": [fingerprint]}, "relation_extensions": {
                relation: {"dynamic_app_link_components": [
                    {"/": "/account-login/callback"}, {"/": "*", "exclude": True}]}}}]))
        # Only this job's fresh synthetic PostgreSQL instance is accepted.
        db = os.environ["ZAPIME_TEST_DATABASE_URL"]
        require(db == "postgres://postgres:zapime-a3-ci-only@localhost:5432/zapime_a3_test?sslmode=disable",
                "unexpected_test_database")
        schema = "builtin_" + secrets.token_hex(8)
        sqlenv = dict(os.environ, PGHOST="localhost", PGUSER="postgres", PGPASSWORD="zapime-a3-ci-only",
                      PGDATABASE="zapime_a3_test")

        def query(statement):
            return checked(["psql", "-XAt", "-v", "ON_ERROR_STOP=1", "-c", statement],
                           "builtin_db_probe", env=sqlenv).strip()

        query("CREATE SCHEMA " + schema)
        env = dict(PATH=os.environ["PATH"], DATABASE_URL=db + "&search_path=" + schema,
                   ZAPIME_LISTEN="127.0.0.1:" + str(port), ZAPIME_OBJECT_BACKEND="postgres",
                   ZAPIME_CONSOLE_ORIGIN=origin, ZAPIME_BUILTIN_ACCOUNTS="1", ZAPIME_OIDC_AUTO_ENROLL="1",
                   ZAPIME_CONSOLE_MASTER_KEY_FILE=str(master), ZAPIME_ASSETLINKS_FILE=str(links))
        username, password = "demo" + secrets.token_hex(5), secrets.token_hex(14)
        binary = OUTPUT / "sync-host-fixture"
        report["stage"] = "bootstrap"
        checked([binary, "bootstrap-local-admin"], "builtin_first_admin", env=env,
                data=json.dumps({"username": username, "password": password, "registration_open": False,
                                 "oidc_enabled": False}).encode())
        child = subprocess.Popen([str(binary)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                 stdin=subprocess.DEVNULL)
        try:
            report["stage"] = "app_links"
            def association():
                require(child.poll() is None, "builtin_server_exited")
                result = read_https(origin, "/.well-known/assetlinks.json")
                report["association_http"] = result[0]
                return result
            asset = wait_for(association,
                             lambda result: result[0] == 200, 90, "assetlinks_unavailable")
            require(json.loads(asset[1]) == json.loads(links.read_bytes()), "app_links_mismatch")
            guard(adb, api)
            adb.run("install", "-t", str(apks[0]), timeout=60)
            adb.run("shell", "pm", "verify-app-links", "--re-verify", MAIN_PACKAGE)
            verified = re.compile(r"(?m)^\s+" + re.escape(origin[8:]) + r": verified\s*$")
            wait_for(lambda: adb.shell("pm", "get-app-links", "--user", "cur", MAIN_PACKAGE),
                     verified.search, 100, "builtin_domain_unverified")
            report["stage"] = "select_scope"
            browser = stock_browser(adb, origin)
            open_sync_account(adb, marker)
            click_text(adb, marker, "常用短语", scroll=True)
            click_text(adb, marker, "登录并开启同步", scroll=True)
            report["stage"] = "browser_login"

            def fields():
                return [bounds(n) for n in window_nodes(adb, marker) if n.get("package") == browser
                        and n.get("class") == "android.widget.EditText" and bounds(n)
                        and n.get("resource-id") not in (browser + ":id/url_bar", browser + ":id/search_box_text")
                        and n.get("editable", "true") == "true"]

            def enter(value):
                checked([*adb.command, "shell", "-T"], "builtin_browser_input",
                        data=("input text " + value + "\n").encode())

            boxes = wait_for(fields, lambda b: len(b) >= 2, 45, "builtin_fields_missing")
            x, y, right, bottom = boxes[-2]
            adb.run("shell", "input", "tap", str((x + right)//2), str((y + bottom)//2))
            def focused_field(index):
                edits = [n for n in window_nodes(adb, marker) if n.get("package") == browser
                         and n.get("class") == "android.widget.EditText"
                         and n.get("resource-id") not in (browser + ":id/url_bar", browser + ":id/search_box_text")]
                return len(edits) >= 2 and edits[index].get("focused") == "true"

            wait_for(lambda: focused_field(-2), bool, 12, "username_focus_missing")
            enter(username)
            adb.run("shell", "input", "keyevent", "KEYCODE_TAB")
            wait_for(lambda: focused_field(-1), bool, 12, "password_focus_missing")
            enter(password)
            adb.run("shell", "input", "keyevent", "KEYCODE_ENTER")
            report["stage"] = "verified_return"
            wait_for(lambda: adb.shell("dumpsys", "activity", "activities"),
                     lambda raw: any("resumedactivity" in line.lower() and MAIN_PACKAGE in line
                                     and "AccountSyncActivity" in line for line in raw.splitlines()),
                     40, "builtin_callback_missing")
            report["stage"] = "scoped_sync"
            # Never emit a hierarchy, account ID, browser URL, token or user data.
            labels = {"正在准备同步": "preparing", "正在初始化加密同步": "key_init",
                      "同步准备未完成": "setup_failed", "正在检查已有资料": "checking",
                      "授权失效": "revoked", "需要恢复同步密钥": "recovery", "已登录": "signed_in",
                      "本轮同步未完成": "transfer_failed", "有待发资料": "origin", "等待网络恢复": "offline",
                      "正在发送": "sending", "登录已过期": "expired", "暂时无法": "unavailable",
                      "未通过核对": "unverified", "无法完成登录": "exchange_failed",
                      "正在核对设备": "device_check", "请在浏览器": "waiting",
                      "连接中断": "network", "登录闪电账号": "initial", "同步已关闭": "off",
                      "本轮同步已检查": "synced"}
            def observe():
                nodes = window_nodes(adb, marker)
                states = sorted({label for n in nodes if n.get("package") == MAIN_PACKAGE
                                 for pattern, label in labels.items() if pattern in n.get("text", "")})
                if states and states != report.get("last_state"):
                    report["last_state"] = states
                return "synced" in states
            try:
                wait_for(observe, bool, 45, "builtin_sync_incomplete")
            finally:
                report["db_counts"] = [int(query("SELECT count(*) FROM " + schema + "." + table))
                                       for table in ("zapime_automatic_devices", "zapime_account_keys",
                                                     "zapime_console_keys", "zapime_operations")]
            require(query("SET search_path TO " + schema + "; SELECT count(*) FROM zapime_automatic_devices d "
                          "JOIN zapime_account_keys k USING (account_id) JOIN zapime_local_accounts a USING (account_id) "
                          "WHERE k.registered_by=d.device_id").splitlines()[-1] == b"1", "builtin_device_key_missing")
            report["verified_return_and_sync"] = "PASS"
            report["stage"] = "return_home"
            # NEW_TASK alone may just bring the existing account screen to front.
            adb.run("shell", "am", "start", "-W", "--activity-clear-top", "-n", MAIN_PACKAGE + "/.MainActivity")
            wait_for(lambda: adb.shell("dumpsys", "activity", "activities"),
                     lambda raw: any("resumedactivity" in line.lower() and MAIN_PACKAGE in line
                                     and "MainActivity" in line for line in raw.splitlines()),
                     15, "home_not_resumed")
            click_text(adb, marker, "个人资料 · 离线管理与备份", scroll=True)
            def visible(label):
                nodes = window_nodes(adb, marker)
                for n in nodes:
                    if n.get("package") != MAIN_PACKAGE:
                        continue
                    value = n.get("text", "")
                    require(not value.startswith("资料打开失败"), "store_open_failed")
                    require(not value.startswith("保存失败"), "edit_rejected")
                    if label in value:
                        return True
                return False

            def fill(label, value):
                click_text(adb, marker, label, scroll=True)
                def field():
                    return next((n for n in window_nodes(adb, marker) if n.get("package") == MAIN_PACKAGE
                                 and n.get("content-desc") == label and n.get("focused") == "true"), None)
                wait_for(field, lambda n: n is not None, 12, "phrase_focus_missing")
                enter(value)
                wait_for(field, lambda n: n is not None and n.get("text") == value, 12, "phrase_input_missing")
                if "mInputShown=true" in adb.shell("dumpsys", "input_method"):
                    adb.run("shell", "input", "keyevent", "KEYCODE_BACK")
                    wait_for(lambda: adb.shell("dumpsys", "input_method"),
                             lambda s: "mInputShown=true" not in s, 8, "keyboard_still_visible")

            report["stage"] = "local_store"
            wait_for(lambda: visible("已保存 0 条"), bool, 30, "store_not_ready")
            report["stage"] = "phrase_code"
            fill("personal-code", "cs")
            report["stage"] = "phrase_text"
            fill("personal-text", "syntheticphrase")
            report["stage"] = "save_phrase"
            click_text(adb, marker, "保存到本机", scroll=True)
            wait_for(lambda: visible("已保存 1 条"), bool, 15, "local_save_not_observed")
            report["local_save"] = "PASS"
            report["stage"] = "check_automatic_upload"
            try:
                wait_for(lambda: query("SELECT count(*) FROM " + schema + ".zapime_operations WHERE kind=3"),
                         lambda value: value == b"1", 60, "phrase_upload_not_observed")
            except Rejected:
                adb.run("shell", "input", "keyevent", "KEYCODE_BACK")
                click_text(adb, marker, "账号与同步", scroll=True)
                observe()
                raise
            require(query("SELECT count(*) FROM " + schema + ".zapime_operations") == b"1",
                    "unexpected_additional_upload")
            report["phrase_upload"] = "PASS"
        finally:
            child.terminate()
            try:
                child.wait(timeout=8)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait(timeout=5)
            guard(adb, api)
            adb.run("shell", "rm", "-f", marker)
            adb.run("shell", "test", "!", "-e", marker)
            if adb.shell("pm", "path", MAIN_PACKAGE, check=False):
                adb.run("uninstall", MAIN_PACKAGE)
            report["cleanup"]["app"] = not adb.shell("pm", "path", MAIN_PACKAGE, check=False)
            report["cleanup"]["server"] = child.poll() is not None


def main(pair=None):
    api = int(sys.argv[1])
    report = {"status": "FAIL", "api": api, "cleanup": {}}
    try:
        require(api in (35, 36), "unsupported_emulator")
        with tempfile.TemporaryDirectory(prefix="builtin-private-") as tmp:
            exercise(report, Adb([str(shutil.which("adb")), "-s", "emulator-5554"]), api, Path(tmp), pair)
        require(len(report["cleanup"]) == (2 if pair else 4) and all(report["cleanup"].values()), "cleanup_incomplete")
        report["status"] = "PASS"
    except Rejected as error:
        report["failure"] = str(error)
    except (OSError, subprocess.TimeoutExpired, ValueError, KeyError) as error:
        report["failure"] = type(error).__name__
    finally:
        print(json.dumps(report))
        (OUTPUT / "builtin-report.json").write_text(json.dumps(report))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
