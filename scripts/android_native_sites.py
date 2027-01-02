# SPDX-License-Identifier: GPL-3.0-only
"""Two disposable password providers, one unconfigured test-only APK."""
from contextlib import contextmanager, nullcontext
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
def local_gateway(leaf, key):
    """Use only A3's existing two .test names, port mapping and ephemeral CA."""
    import http.client
    import http.server
    import ssl
    import threading
    from android_a3_oidc import LOGIN_HOST, RETURN_HOST
    routes = {}
    offline, blocked = threading.Event(), threading.Event()

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def forward(self):
            port = routes.get(self.headers.get("Host"))
            size = int(self.headers.get("Content-Length", "0"))
            if not port or not 0 <= size <= 33554432 or self.headers.get("Transfer-Encoding"):
                self.send_error(400)
                return
            if offline.is_set() and self.command == "POST" and self.path == "/v1/changes":
                # Simulate an unavailable upstream only inside the disposable
                # API 28 gateway. No host firewall, tunnel or device changes.
                blocked.set()
                self.send_error(503)
                return
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
            try:
                conn.request(self.command, self.path, self.rfile.read(size), dict(self.headers))
                response = conn.getresponse()
                body = response.read()
                self.send_response(response.status)
                for header, value in response.getheaders():
                    if header.lower() not in ("content-length", "connection", "transfer-encoding"):
                        self.send_header(header, value)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            except ConnectionRefusedError:
                self.send_error(502)
            finally:
                conn.close()

        do_GET = do_POST = do_PUT = do_DELETE = forward

    @contextmanager
    def route(folder, port, role, report):
        host = {"site_a": LOGIN_HOST, "site_b": RETURN_HOST}[role]
        routes[host] = port
        try:
            yield "https://" + host
        finally:
            del routes[host]

    route.offline = offline
    route.blocked = blocked
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(leaf, key)
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.socket = context.wrap_socket(server.socket, server_side=True)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_port, route
        finally:
            server.shutdown()
            thread.join(5)
            require(not thread.is_alive() and not routes, "gateway_cleanup")


@contextmanager
def site(folder, report, role, username, password, route, pair, registration=False):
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
    if pair:
        port, assigned = pair[0 if role == "site_a" else 1]
    with (nullcontext(assigned) if pair else route(folder, port, role, report)) as origin:
        require(re.fullmatch(r"https://(?:[a-z0-9-]+\.trycloudflare\.com|a3-oidc\.example\.test|return-a3\.example\.test)", origin), "origin")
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
                                         registration_open=registration, oidc_enabled=False)).encode())
            child = subprocess.Popen([str(binary)], env=env, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)
            try:
                def health():
                    require(child.poll() is None, "server_exited")
                    if route is tunnel:
                        return read_https(origin, "/console/api/local/native-config")
                    import http.client
                    local = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
                    try:
                        local.request("GET", "/console/api/local/native-config", headers={"Host": origin[8:]})
                        reply = local.getresponse()
                        return reply.status, reply.read()
                    except OSError:
                        return 0, b""
                    finally:
                        local.close()
                wait_for(health,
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
                require(child.poll() is not None, "server_cleanup")
                report[role + "_stopped"] = True
        finally:
            query("DROP SCHEMA " + schema + " CASCADE")


def exercise(folder, report, api, adb, *, route=tunnel, verify=guard, package=None, pair=None):
    identity = verify(adb, api)
    require(not adb.shell("pm", "path", MAIN_PACKAGE, check=False), "existing_installation")
    marker = "/data/local/tmp/s7-" + identity + ".xml"
    adb.run("shell", "test", "!", "-e", marker)
    report["stage"] = "generic_build"
    if package is None:
        apks, _ = build_apks(folder, "", "", "", generic=True)
        package = apks[0]
    username = "demo" + secrets.token_hex(5)
    admin = "admin" + secrets.token_hex(5)
    first, second = secrets.token_hex(14), secrets.token_hex(14)

    def stage(name):
        report["stage"] = name

    def nodes():
        return [n for n in window_nodes(adb, marker) if n.get("package") == MAIN_PACKAGE]

    def visible(value, *, direction=None):
        # UIAutomator only returns the visible part of a ScrollView. Opening
        # the IME or expanding email can move the inline feedback off screen.
        from android_a3_oidc import bounds
        swipes = 0

        def locate(rows):
            nonlocal swipes
            if any(value in n.get("text", "") for n in rows):
                return True
            if direction and swipes < 2:
                for node in rows:
                    area = bounds(node)
                    if node.get("class") != "android.widget.ScrollView" or not area or area[3]-area[1] <= 160:
                        continue
                    x = str((area[0]+area[2])//2)
                    top, bottom = str(area[1]+60), str(area[3]-40)
                    start, end = (top, bottom) if direction == "top" else (bottom, top)
                    adb.run("shell", "input", "swipe", x, start, x, end, "300")
                    swipes += 1
                    break
            return False

        wait_for(nodes, locate, 55, "state_missing")

    def click(label):
        from android_a3_oidc import bounds
        rows = nodes()
        if label.startswith("s7-") and not any(label in (n.get("content-desc"), n.get("text")) for n in rows):
            # The expanded optional fields may leave the page scrolled below
            # the username. Return the owned form to its top before locating.
            for node in rows:
                area = bounds(node)
                if node.get("scrollable") == "true" and area and area[3]-area[1] > 160:
                    x = str((area[0]+area[2])//2)
                    adb.run("shell", "input", "swipe", x, str(area[1]+60), x, str(area[3]-40), "300")
                    break
        click_text(adb, marker, label, scroll=True)

    def fill(label, value, replace=0):
        require(re.fullmatch(r"(?:https://(?:[a-z0-9-]+\.trycloudflare\.com|a3-oidc\.example\.test|return-a3\.example\.test)|[a-z0-9@.]+)", value), "input")
        click(label)
        def focused():
            return next((n for n in nodes() if n.get("content-desc") == label
                         and n.get("focused") == "true"), None)
        wait_for(focused, lambda n: n is not None, 15, "focus")
        adb.run("shell", "input", "keyevent", "KEYCODE_MOVE_END")
        if replace:
            require(1 <= replace <= 64, "replace_length")
            adb.run("shell", "input", "keyevent", *(["KEYCODE_DEL"] * replace))
        checked([*adb.command, "shell", "-T"], "input", data=("input text " + value + "\n").encode())
        if label not in ("s7-password", "s7-register-password"):
            wait_for(focused, lambda n: n is not None and n.get("text") == value, 12, "input_mismatch")
        if "mInputShown=true" in adb.shell("dumpsys", "input_method"):
            adb.run("shell", "input", "keyevent", "KEYCODE_BACK")
            wait_for(lambda: adb.shell("dumpsys", "input_method"),
                     lambda s: "mInputShown=true" not in s, 8, "keyboard")

    def home(label):
        adb.run("shell", "am", "start", "-W", "--activity-clear-top", "-n", MAIN_PACKAGE + "/.MainActivity")
        click(label)

    def login(origin, password, switch=False):
        connect(origin, switch)
        fill("s7-username", username)
        fill("s7-password", password)
        click("s7-login")

    def connect(origin, switch=False):
        if switch:
            click("s7-switch")
        fill("s7-server", origin)
        click("s7-detect")
        wait_for(nodes, lambda rows: any(n.get("content-desc") == "s7-next" and
                                         n.get("enabled") == "true" for n in rows), 35, "detection")
        click("s7-next")

    def enabled(label, value):
        from android_a3_oidc import bounds
        swipes = 0
        def state():
            nonlocal swipes
            rows = nodes()
            matching = [n for n in rows if n.get("content-desc") == label]
            if matching:
                return any(n.get("enabled") == value for n in matching)
            if swipes < 2:
                for node in rows:
                    area = bounds(node)
                    if node.get("scrollable") == "true" and area and area[3]-area[1] > 160:
                        x = str((area[0]+area[2])//2)
                        adb.run("shell", "input", "swipe", x, str(area[3]-40), x, str(area[1]+60), "300")
                        swipes += 1
                        break
            return False
        wait_for(state, bool, 20, "enabled_state")

    def register(count):
        click("s7-register")
        enabled("s7-submit-register", "false")
        fill("s7-register-username", admin)
        fill("s7-register-password", first[:8])
        stage("short_password")
        visible("还差 4 个", direction="bottom")
        enabled("s7-submit-register", "false")
        require(count("local_accounts") == 1 and count("local_limits") == 0, "invalid_registration_request")
        fill("s7-register-password", first[8:])
        enabled("s7-submit-register", "true")
        click("显示密码")
        visible_control("隐藏密码")
        click("隐藏密码")
        click("s7-submit-register")
        stage("duplicate_username")
        visible("用户名已被使用", direction="top")
        enabled("s7-submit-register", "false")
        require(count("local_accounts") == 1 and count("automatic_devices") == 0, "duplicate_register")
        stage("correct_username")
        fill("s7-register-username", username, replace=len(admin))
        fill("s7-register-password", first)
        click("s7-add-email")
        fill("s7-register-email", "bad")
        stage("invalid_email")
        visible("请输入有效邮箱", direction="bottom")
        enabled("s7-submit-register", "false")
        stage("correct_email")
        fill("s7-register-email", "synthetic@example.test", replace=3)
        enabled("s7-submit-register", "true")
        click("s7-submit-register")
        stage("registration_success")
        visible("注册成功", direction="top")
        require(count("local_accounts") == 2 and count("automatic_devices") == count("operations") == 0,
                "register_enrolled_or_uploaded")
        wait_for(nodes, lambda rows: any(n.get("content-desc") == "s7-username" and n.get("text") == username
                                         for n in rows), 15, "registered_username_retained")
        stage("login_after_registration")
        enabled("s7-login", "false")
        fill("s7-password", first)
        click("s7-login")

    def visible_control(label):
        wait_for(nodes, lambda rows: any(n.get("content-desc") == label for n in rows), 15, "control_missing")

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
    with site(folder, report, "site_a", admin, first, route, pair, registration=True) as (a, count_a), \
            site(folder, report, "site_b", username, second, route, pair) as (b, count_b):
        require(a != b, "distinct_sites")
        verify(adb, api)
        try:
            stage("register_a")
            initial = Path(package).with_name("previous.apk") if api == 28 else package
            adb.run("install", "-t", str(initial), timeout=60)
            home("账号与同步")
            connect(a)
            register(count_a)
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
            if api == 28:
                stage("reject_wrong_signer")
                verify(adb, api)
                wrong = Path(package).with_name("incompatible.apk")
                rejected = adb.run("install", "-r", "-t", str(wrong), timeout=60, check=False)
                require(rejected.returncode != 0 and
                        "INSTALL_FAILED_UPDATE_INCOMPATIBLE" in rejected.stdout + rejected.stderr,
                        "wrong_signer_not_rejected")
                require("versionCode=2 " in adb.shell("dumpsys", "package", MAIN_PACKAGE), "previous_version")
                stage("upgrade_signed_in")
                adb.run("install", "-r", "-t", str(package), timeout=60)
                require("versionCode=6 " in adb.shell("dumpsys", "package", MAIN_PACKAGE), "new_version")
                home("账号与同步")
                visible("已登录")
                visible(a)
                visible("本轮同步已检查")
                home("个人资料 · 离线管理与备份")
                visible("已保存 1 条")
                require(count_a("automatic_devices") == 1 and count_a("operations") == 1,
                        "upgrade_duplicate_registration_or_upload")
                report["signed_in_upgrade"] = "PASS"
            stage("rejected_b")
            home("账号与同步")
            connect(b, True)
            click("s7-register")
            visible("当前服务器未开放注册")
            click("s7-back-login")
            fill("s7-username", username)
            fill("s7-password", first)
            click("s7-login")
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
            if api == 28:
                stage("background_pending")
                verify(adb, api)
                route.offline.set()
                try:
                    fill("personal-code", "bg")
                    fill("personal-text", "backgroundphrase")
                    click("保存到本机")
                    visible("已保存 2 条")
                    require(route.blocked.wait(50), "pending_upload_not_attempted")
                    require(count_a("operations") == 1, "unavailable_upload_accepted")
                    stage("background_exit")
                    adb.run("shell", "input", "keyevent", "KEYCODE_HOME")
                    wait_for(nodes, lambda rows: not rows, 15, "activity_still_visible")
                    verify(adb, api)
                    adb.run("shell", "am", "kill", MAIN_PACKAGE)
                    wait_for(lambda: adb.shell("pidof", MAIN_PACKAGE, check=False),
                             lambda pid: not pid, 15, "old_process_still_alive")
                    require(count_a("operations") == 1, "unexpected_early_upload")
                finally:
                    route.offline.clear()
                stage("background_restart")
                # Exercise the OS JobService without waiting for its periodic
                # window. This is not evidence of natural wake-up latency.
                verify(adb, api)
                adb.run("shell", "cmd", "jobscheduler", "run", "-f", MAIN_PACKAGE, "7401")
                wait_for(lambda: count_a("operations WHERE kind=3"), lambda n: n == 2,
                         60, "background_upload_missing")
                require(not nodes(), "unexpected_activity_launch")
                home("账号与同步")
                visible("本轮同步已检查")
                home("个人资料 · 离线管理与备份")
                visible("已保存 2 条")
                require(count_a("automatic_devices") == 1 and count_a("operations") == 2
                        and count_b("operations") == 0, "duplicate_or_wrong_site_after_restart")
                report["background_job_after_process_exit"] = "PASS"
            stage("verified")
        finally:
            verify(adb, api)
            adb.run("shell", "rm", "-f", marker)
            adb.run("shell", "test", "!", "-e", marker)
            if adb.shell("pm", "path", MAIN_PACKAGE, check=False):
                adb.run("uninstall", MAIN_PACKAGE)
            require(not adb.shell("pm", "path", MAIN_PACKAGE, check=False), "app_cleanup")
            report["app_removed"] = True


def main(pair=None):
    report = {"status": "FAIL", "cleanup": {}}
    try:
        api = int(sys.argv[1])
        require(api in (35, 36), "unsupported_emulator")
        with tempfile.TemporaryDirectory(prefix="s7-private-") as tmp:
            exercise(Path(tmp), report, api, Adb([str(shutil.which("adb")), "-s", "emulator-5554"]), pair=pair)
        require(len(report["cleanup"]) == (0 if pair else 4) and report["app_removed"] and report["site_a_stopped"] and report["site_b_stopped"] and all(report["cleanup"].values()), "cleanup_incomplete")
        report["status"] = "PASS"
    except Rejected as error:
        report["failure"] = str(error)
    except (OSError, subprocess.TimeoutExpired, ValueError, KeyError) as error:
        report["failure"] = type(error).__name__
    finally:
        print(json.dumps(report))
        (OUTPUT / "s7-report.json").write_text(json.dumps(report))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
