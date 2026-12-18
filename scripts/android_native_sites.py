# SPDX-License-Identifier: GPL-3.0-only
"""Two disposable password providers, one unconfigured test-only APK."""
from contextlib import contextmanager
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
    OUTPUT, MAIN_PACKAGE, Adb, Rejected, build_apks, checked, click_text, guard,
    read_https, require, tunnel, wait_for, window_nodes,
)


@contextmanager
def site(folder, report, role, username, password):
    db = os.environ["ZAPIME_TEST_DATABASE_URL"]
    require(db == "postgres://postgres:zapime-a3-ci-only@localhost:5432/zapime_a3_test?sslmode=disable",
            "unexpected_database")
    schema = "native_" + secrets.token_hex(8)

    def query(statement):
        return checked(["psql", "-XAt", "-v", "ON_ERROR_STOP=1", "-c", statement], "db_probe",
                       env=dict(os.environ, PGHOST="localhost", PGUSER="postgres",
                                PGPASSWORD="zapime-a3-ci-only", PGDATABASE="zapime_a3_test")).strip()

    def count(table):
        return int(query("SELECT count(*) FROM " + schema + ".zapime_" + table))

    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    with tunnel(folder, port, role, report) as origin:
        require(re.fullmatch(r"https://[a-z0-9-]+\.trycloudflare\.com", origin), "origin")
        key = folder / role
        key.write_bytes(secrets.token_bytes(32))
        key.chmod(0o600)
        env = dict(PATH=os.environ["PATH"], DATABASE_URL=db + "&search_path=" + schema,
                   ZAPIME_LISTEN="127.0.0.1:" + str(port), ZAPIME_OBJECT_BACKEND="postgres",
                   ZAPIME_CONSOLE_ORIGIN=origin, ZAPIME_BUILTIN_ACCOUNTS="1",
                   ZAPIME_OIDC_AUTO_ENROLL="1", ZAPIME_CONSOLE_MASTER_KEY_FILE=str(key))
        binary = OUTPUT / "sync-host-fixture"
        query("CREATE SCHEMA " + schema)
        try:
            checked([binary, "bootstrap-local-admin"], "bootstrap", env=env,
                    data=json.dumps(dict(username=username, password=password,
                                         registration_open=False, oidc_enabled=False)).encode())
            child = subprocess.Popen([str(binary)], env=env, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
            try:
                wait_for(lambda: read_https(origin, "/console/api/local/native-config"),
                         lambda pair: pair[0] == 200 and json.loads(pair[1])["origin"] == origin,
                         90, "native_unreachable")
                yield origin, count
            finally:
                child.terminate()
                try:
                    child.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait(timeout=5)
                report["cleanup"][role + "_server"] = child.poll() is not None
        finally:
            query("DROP SCHEMA " + schema + " CASCADE")


def exercise(folder, report, api, adb):
    identity = guard(adb, api)
    require(not adb.shell("pm", "path", MAIN_PACKAGE, check=False), "existing_installation")
    marker = "/data/local/tmp/s7-" + identity + ".xml"
    adb.run("shell", "test", "!", "-e", marker)
    report["stage"] = "generic_build"
    apks, _ = build_apks(folder, "", "", "", generic=True)
    username = "demo" + secrets.token_hex(5)
    first, second = secrets.token_hex(14), secrets.token_hex(14)

    def stage(name):
        report["stage"] = name

    def nodes():
        return [n for n in window_nodes(adb, marker) if n.get("package") == MAIN_PACKAGE]

    def visible(value):
        wait_for(nodes, lambda rows: any(value in n.get("text", "") for n in rows), 55, "state_missing")

    def click(label):
        click_text(adb, marker, label, scroll=True)

    def fill(label, value):
        require(re.fullmatch(r"(?:https://[a-z0-9-]+\.trycloudflare\.com|[a-z0-9]+)", value), "input")
        click(label)
        def focused():
            return next((n for n in nodes() if n.get("content-desc") == label
                         and n.get("focused") == "true"), None)
        wait_for(focused, lambda n: n is not None, 15, "focus")
        checked([*adb.command, "shell", "-T"], "input", data=("input text " + value + "\n").encode())
        if label != "s7-password":
            wait_for(focused, lambda n: n is not None and n.get("text") == value, 12, "input_mismatch")
        if "mInputShown=true" in adb.shell("dumpsys", "input_method"):
            adb.run("shell", "input", "keyevent", "KEYCODE_BACK")
            wait_for(lambda: adb.shell("dumpsys", "input_method"),
                     lambda s: "mInputShown=true" not in s, 8, "keyboard")

    def home(label):
        adb.run("shell", "am", "start", "-W", "--activity-clear-top", "-n", MAIN_PACKAGE + "/.MainActivity")
        click(label)

    def login(origin, password, switch=False):
        if switch:
            click("s7-switch")
        fill("s7-server", origin)
        click("s7-detect")
        wait_for(nodes, lambda rows: any(n.get("content-desc") == "s7-next" and
                                         n.get("enabled") == "true" for n in rows), 35, "detection")
        click("s7-next")
        fill("s7-username", username)
        fill("s7-password", password)
        click("s7-login")

    def consent(count):
        visible("登录成功")
        require(count("automatic_devices") == count("operations") == 0, "implicit_sync")
        boxes = [n for n in nodes() if n.get("class") == "android.widget.CheckBox"]
        require(len(boxes) == 4 and all(n.get("checked") == "false" for n in boxes), "default_scope")
        click("常用短语")
        click("s7-first-sync")
        visible("本轮同步已检查")
        require(count("automatic_devices") == 1, "missing_device")

    stage("temporary_sites")
    with site(folder, report, "site_a", username, first) as (a, count_a), \
            site(folder, report, "site_b", username, second) as (b, count_b):
        require(a != b, "distinct_sites")
        guard(adb, api)
        try:
            stage("login_a")
            adb.run("install", "-t", str(apks[0]), timeout=60)
            home("账号与同步")
            login(a, first)
            stage("consent_a")
            consent(count_a)
            stage("phrase_a")
            home("个人资料 · 离线管理与备份")
            visible("已保存 0 条")
            fill("personal-code", "cs")
            fill("personal-text", "syntheticphrase")
            click("保存到本机")
            visible("已保存 1 条")
            wait_for(lambda: count_a("operations WHERE kind=3"), lambda n: n == 1, 65, "upload_a")
            stage("rejected_b")
            home("账号与同步")
            login(b, first, True)
            visible("账号或密码错误")
            require(count_b("automatic_devices") == 0, "unexpected_enrollment")
            home("个人资料 · 离线管理与备份")
            visible("已保存 1 条")
            stage("login_b")
            home("账号与同步")
            login(b, second, True)
            stage("consent_b")
            consent(count_b)
            home("个人资料 · 离线管理与备份")
            visible("已保存 0 条")
            stage("return_a")
            home("账号与同步")
            login(a, first, True)
            visible(a)
            home("个人资料 · 离线管理与备份")
            visible("已保存 1 条")
            require(count_b("operations") == 0 and count_a("operations") == 1, "cross_site_data")
            stage("verified")
        finally:
            guard(adb, api)
            adb.run("shell", "rm", "-f", marker)
            adb.run("shell", "test", "!", "-e", marker)
            if adb.shell("pm", "path", MAIN_PACKAGE, check=False):
                adb.run("uninstall", MAIN_PACKAGE)
            report["cleanup"]["app"] = not adb.shell("pm", "path", MAIN_PACKAGE, check=False)


if __name__ == "__main__":
    report = {"status": "FAIL", "cleanup": {}}
    try:
        api = int(sys.argv[1])
        require(api in (35, 36), "unsupported_emulator")
        with tempfile.TemporaryDirectory(prefix="s7-private-") as tmp:
            exercise(Path(tmp), report, api, Adb([str(shutil.which("adb")), "-s", "emulator-5554"]))
        require(len(report["cleanup"]) == 7 and all(report["cleanup"].values()), "cleanup_incomplete")
        report["status"] = "PASS"
    except Rejected as error:
        report["failure"] = str(error)
    except (OSError, subprocess.TimeoutExpired, ValueError, KeyError) as error:
        report["failure"] = type(error).__name__
    finally:
        print(json.dumps(report))
        (OUTPUT / "s7-report.json").write_text(json.dumps(report))
    sys.exit(0 if report["status"] == "PASS" else 1)
