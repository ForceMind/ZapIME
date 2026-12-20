#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Configure local account login and the optional external identity provider.

The calling installer holds its installation lock. Initial administrator
credentials are generated locally and sent to the service CLI
over stdin. External providers use the existing public Code + PKCE policy.
"""

import argparse
from contextlib import contextmanager
import getpass
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import secrets
import stat
import subprocess
import sys
import tempfile
import urllib.request
import uuid
import warnings

sys.path.insert(0, str(Path(__file__).resolve().parent))
import oidc_setup as oidc
from android_account_login_config import origin as https_origin

MAX_PLAN = 128 * 1024
KEY_RECEIPT = "console-key.json"
PENDING = "console-setup.pending.json"
EXTERNAL_CHOICE = "external-login.choice"
ADMIN_RECEIPT = "builtin/admin.json"


class Terminal:
    def show_initial(self, origin, username, password):
        # Never pass the initial secret to stdout, redirected logs or subprocess args.
        with open("/dev/tty", "w", encoding="utf-8") as tty:
            print(f"\n管理后台：{origin}/console/admin/\n管理员用户名：{username}\n初始密码：{password}\n"
                  "初始密码仅显示一次，请存入密码管理器。首次登录后请设置新密码。", file=tty, flush=True)

    def ask(self, prompt, *, secret=False):
        if secret:
            if not sys.stdin.isatty():
                with open("/dev/tty", "r", encoding="utf-8"):
                    pass  # Fail instead of falling back to echoed credentials.
            with warnings.catch_warnings():
                warnings.simplefilter("error", getpass.GetPassWarning)
                value = getpass.getpass(prompt, stream=sys.stdout)
        elif sys.stdin.isatty():
            value = input(prompt)
        else:
            with open("/dev/tty", "r", encoding="utf-8") as source, open("/dev/tty", "w", encoding="utf-8") as output:
                print(prompt, end="", file=output, flush=True)
                value = source.readline()
                if value == "":
                    raise EOFError("terminal closed")
                value = value.rstrip("\r\n")
        if len(value) > 4096 or any(not c.isprintable() for c in value):
            raise ValueError("terminal input invalid")
        return value


def dotenv_decode(value):
    value = value.strip()
    if not value.startswith("'"):
        if value.startswith('"'):
            return json.loads(value)
        return value.split(" #", 1)[0].rstrip()
    # compose-go single-quoted values preserve backslashes except escaped '.
    quoted = re.fullmatch(r"'((?:[^'\\]|\\.)*)'\s*", value)
    if quoted is None:
        raise ValueError("dotenv quoted value invalid")
    return re.sub(r"\\(.)", lambda token: "'" if token.group(1) == "'" else token.group(0), quoted.group(1))


def dotenv_quote(value):
    if not isinstance(value, str) or len(value) > 8192 or any(not c.isprintable() for c in value):
        raise ValueError("dotenv value invalid")
    encoded = "'" + value.replace("'", "\\'") + "'"
    if dotenv_decode(encoded) != value:
        raise ValueError("dotenv value cannot be represented without changing it")
    return encoded


def settings(root):
    lines, _ = oidc.read_env(root / "config.env")
    values = {}
    for line in lines:
        if "=" not in line or line.lstrip().startswith("#"):
            continue
        key, value = line.split("=", 1)
        key = key.strip()
        if key in {"ZAPIME_HOST", "ZAPIME_BUILTIN_ACCOUNTS", "ZAPIME_ASSETLINKS"} or key.startswith(("ZAPIME_OIDC_", "ZAPIME_CONSOLE_")):
            if key in values:
                raise ValueError("duplicate managed configuration")
            values[key] = dotenv_decode(value)
    return lines, values


def exact_uuid(value):
    parsed = uuid.UUID(value)
    if str(parsed) != value or parsed.int == 0:
        raise ValueError("invalid existing account")
    return value


def private_json(path, limit=MAX_PLAN):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or (os.name == "posix" and (info.st_uid != 0 or info.st_mode & 0o077)):
        raise ValueError("private state permissions invalid")
    return json.loads(oidc.read_limited(path, limit))


def sync_directory(path):
    descriptor = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def create_only(path, raw, mode, gid=0):
    descriptor, temporary = tempfile.mkstemp(prefix=".console-", dir=path.parent)
    try:
        with os.fdopen(descriptor, "wb") as output:
            os.fchmod(output.fileno(), mode)
            os.fchown(output.fileno(), 0, gid)
            output.write(raw)
            output.flush()
            os.fsync(output.fileno())
        os.link(temporary, path)  # Atomic, no overwrite, including symlinks.
        sync_directory(path.parent)
    finally:
        Path(temporary).unlink(missing_ok=True)


def master_key(root, values):
    receipt_path = root / KEY_RECEIPT
    receipt = private_json(receipt_path, 8192) if receipt_path.exists() or receipt_path.is_symlink() else None
    configured = bool(values.get("ZAPIME_CONSOLE_ORIGIN") or values.get("ZAPIME_CONSOLE_MASTER_KEY_FILE") or values.get("ZAPIME_CONSOLE_SECRET_DIR"))
    source = values.get("ZAPIME_CONSOLE_SECRET_DIR") or (receipt or {}).get("source") or str(root / "console-secrets")
    wire = values.get("ZAPIME_CONSOLE_MASTER_KEY_FILE") or (receipt or {}).get("file") or "/run/zapime-console/master.key"
    container_file = PurePosixPath(wire)
    if (not Path(source).is_absolute() or container_file.parent != PurePosixPath("/run/zapime-console")
            or not re.fullmatch(r"[A-Za-z0-9._-]{1,100}", container_file.name)):
        raise ValueError("console key path invalid")
    folder = Path(source)
    name = folder / container_file.name
    if receipt is not None and (set(receipt) != {"format", "source", "file", "sha256"} or receipt["format"] != 1
                                or receipt["source"] != source or receipt["file"] != wire):
        raise ValueError("console key receipt conflicts with configuration")
    if not name.exists() and not name.is_symlink() and (configured or receipt is not None):
        raise ValueError("existing console master key missing; restore the original key")
    created_directory = False
    try:
        folder.mkdir(mode=0o750)
        created_directory = True
    except FileExistsError:
        pass
    if created_directory:
        os.chown(folder, 0, 65532)
        os.chmod(folder, 0o750)
    info = folder.lstat()
    traversable = bool(info.st_mode & 0o001 or info.st_gid == 65532 and info.st_mode & 0o010)
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o022 or not traversable:
        raise ValueError("console key directory permissions invalid; existing permissions retained")
    if not name.exists() and not name.is_symlink():
        create_only(name, secrets.token_bytes(32), 0o640, 65532)
    info = name.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or info.st_gid != 65532 or info.st_mode & 0o777 != 0o640:
        raise ValueError("console key permissions invalid; existing permissions retained")
    raw = oidc.read_limited(name, 32)
    if len(raw) != 32:
        raise ValueError("console master key length invalid")
    digest = hashlib.sha256(raw).hexdigest()
    if receipt is not None and receipt["sha256"] != digest:
        raise ValueError("console master key differs from its receipt")
    if receipt is None:
        # Publish the key first. An interrupted receipt write can adopt that
        # same valid file; a later missing key with a receipt fails closed.
        create_only(receipt_path, oidc.json_bytes({"format": 1, "source": source, "file": wire, "sha256": digest}), 0o600)
    return {"ZAPIME_CONSOLE_SECRET_DIR": source, "ZAPIME_CONSOLE_MASTER_KEY_FILE": wire}


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *_args, **_kwargs):
        raise ValueError("JWKS redirect refused")


def compatible_jwks(raw):
    document = json.loads(raw)
    if not isinstance(document, dict) or set(document) != {"keys"} or not isinstance(document["keys"], list) or not 1 <= len(document["keys"]) <= 64:
        raise ValueError("JWKS shape invalid")
    selected, seen = [], set()
    for key in document["keys"]:
        if not isinstance(key, dict) or set(key) & {"d", "p", "q", "dp", "dq", "qi", "oth", "k"}:
            raise ValueError("JWKS contains non-public key material")
        kid = oidc.identifier(key.get("kid"))
        if kid in seen:
            raise ValueError("JWKS has duplicate key IDs")
        seen.add(kid)
        if key.get("kty") != "RSA" or key.get("alg", "RS256") != "RS256" or key.get("use", "sig") != "sig":
            continue
        operations = key.get("key_ops", ["verify"])
        if not isinstance(operations, list) or not all(isinstance(item, str) for item in operations):
            raise ValueError("JWKS key operations invalid")
        if "verify" not in operations or "sign" in operations:
            continue
        # x5c/thumbprints and provider-specific public metadata are not trust
        # inputs. The pinned n/e still pass the unchanged strict validator.
        selected.append({field: key[field] for field in ("kty", "kid", "alg", "use", "n", "e") if field in key})
    if not 1 <= len(selected) <= 16:
        raise ValueError("JWKS contains no bounded RS256 signing key set")
    return oidc.json_bytes({"keys": selected})


def download_jwks(address):
    https_origin(address)
    opener = urllib.request.build_opener(NoRedirect())
    request = urllib.request.Request(address, headers={"Accept": "application/json"})
    with opener.open(request, timeout=8) as response:
        raw = response.read(65537)
        if response.status != 200 or not raw or len(raw) > 65536:
            raise ValueError("JWKS response invalid")
    return compatible_jwks(raw)


def selected_account(root, terminal, require_existing):
    binding_path = root / "oidc/binding.json"
    if binding_path.exists() or binding_path.is_symlink():
        binding = private_json(binding_path, 4096)
        if set(binding) != {"issuer", "subject", "account"}:
            raise ValueError("OIDC binding invalid")
        exact_uuid(binding["account"])
        oidc.identifier(binding["subject"])
        mode = (root / "oidc/binding-mode").read_text().strip()
        if mode not in {"bind", "bootstrap"}:
            raise ValueError("OIDC binding mode invalid")
        return binding["account"], binding
    owner = root / "owner.json"
    if owner.exists() or owner.is_symlink():
        account = exact_uuid(private_json(owner, 8192)["account_id"])
        print("已有服务器所有者账号：" + account, flush=True)
        if terminal.ask("使用已有服务器所有者账号登录？[y/N]：").lower() != "y":
            raise ValueError("existing account binding not confirmed")
        return account, None
    if require_existing or (root / "current").exists() or (root / "current").is_symlink():
        raise ValueError("existing installation requires a trusted account UUID; no new account selected")
    return "", None


@contextmanager
def staged_plan(root, plan, signer):
    if set(plan) != {"format", "config", "subject", "jwks", "account", "client_secret", "reset_endpoint", "reset_token", "signer"} or plan["format"] != 1:
        raise ValueError("pending setup invalid")
    if signer and plan["signer"] and signer != plan["signer"]:
        raise ValueError("pending APK signer differs")
    for key in ("subject", "jwks", "account", "client_secret", "reset_endpoint", "reset_token", "signer"):
        if not isinstance(plan[key], str):
            raise ValueError("pending setup field invalid")
    effective_signer = signer or plan["signer"]
    if effective_signer and not re.fullmatch(r"[0-9a-fA-F]{64}", effective_signer.replace(":", "")):
        raise ValueError("APK signer invalid")
    with tempfile.TemporaryDirectory(prefix=".console-input-", dir=root) as temporary:
        temporary = Path(temporary)
        config, jwks, subject = (temporary / name for name in ("android.json", "jwks.json", "subject"))
        config.write_bytes(oidc.json_bytes(plan["config"]))
        jwks.write_bytes(plan["jwks"].encode())
        subject.write_text(plan["subject"], encoding="utf-8")
        android = oidc.load_android_config(config)
        oidc.public_keys(jwks)
        oidc.identifier(plan["subject"])
        if plan["account"]:
            exact_uuid(plan["account"])
        if bool(plan["reset_endpoint"]) != bool(plan["reset_token"]):
            raise ValueError("password reset adapter incomplete")
        if plan["reset_endpoint"]:
            https_origin(plan["reset_endpoint"])
        # Validate encoding before any OIDC configuration becomes visible.
        for value in (plan["client_secret"], plan["reset_token"]):
            dotenv_quote(value)
        yield android, config, jwks, subject


def publish(root, plan, signer, require_existing=False):
    with staged_plan(root, plan, signer) as (android, config, jwks, subject):
        if (not plan["account"] and not (root / "oidc/binding.json").exists()
                and (require_existing or (root / "current").exists() or (root / "current").is_symlink()
                     or (root / "owner.json").exists() or (root / "owner.json").is_symlink())):
            raise ValueError("pending bootstrap cannot adopt an existing account")
        _, before = settings(root)
        keys = master_key(root, before)
        oidc.prepare(root, config, jwks, subject, signer or plan["signer"], plan["account"])
        updates = {**keys, "ZAPIME_CONSOLE_ORIGIN": android["sync_server"].rstrip("/"),
                   "ZAPIME_CONSOLE_AUTHORIZATION_ENDPOINT": android["authorization"],
                   "ZAPIME_CONSOLE_TOKEN_ENDPOINT": android["token"], "ZAPIME_CONSOLE_CLIENT_SECRET": plan["client_secret"],
                   "ZAPIME_CONSOLE_ADMINS": json.dumps([{"issuer": android["issuer"], "subject": plan["subject"]}], separators=(",", ":")),
                   "ZAPIME_CONSOLE_PASSWORD_RESET_ENDPOINT": plan["reset_endpoint"], "ZAPIME_CONSOLE_PASSWORD_RESET_TOKEN": plan["reset_token"]}
        lines, _ = settings(root)
        lines = [line for line in lines if line.split("=", 1)[0].strip() not in updates]
        lines.extend(name + "=" + dotenv_quote(value) for name, value in updates.items())
        oidc.atomic_write(root / "config.env", ("\n".join(lines) + "\n").encode())
    (root / PENDING).unlink(missing_ok=True)
    sync_directory(root)


def installation(root):
    if root.is_symlink() or not root.is_dir():
        raise ValueError("installation root invalid")
    root = root.absolute()
    root_info = root.stat()
    config_info = (root / "config.env").lstat()
    if (not stat.S_ISREG(config_info.st_mode) or os.name == "posix" and
            (root_info.st_uid != 0 or root_info.st_mode & 0o022 or config_info.st_uid != 0 or config_info.st_mode & 0o077)):
        raise ValueError("private installation permissions invalid")
    _, values = settings(root)
    host = values.get("ZAPIME_HOST", "")
    origin = "https://" + host
    https_origin(origin)
    if not host or "/" in host:
        raise ValueError("installation host invalid")
    return root, origin, values


def configure(root, signer="", terminal=None, require_existing=False):
    terminal = terminal or Terminal()
    root, origin, values = installation(root)
    print("后台登录回跳地址：" + origin + "/console/auth/callback", flush=True)
    pending = root / PENDING
    if pending.exists() or pending.is_symlink():
        publish(root, private_json(pending), signer, require_existing)
        print("后台外部身份配置 [就绪]", flush=True)
        return
    # Missing keys never cause a new key to replace previously enabled custody.
    if (any(values.get(key) for key in ("ZAPIME_CONSOLE_ORIGIN", "ZAPIME_CONSOLE_MASTER_KEY_FILE", "ZAPIME_CONSOLE_SECRET_DIR"))
            or (root / KEY_RECEIPT).exists() or (root / KEY_RECEIPT).is_symlink()):
        master_key(root, values)
    account, binding = selected_account(root, terminal, require_existing)
    android_path = root / "oidc/android.json"
    android = oidc.load_android_config(android_path) if android_path.exists() else None
    if android is not None and binding is not None:
        if android["issuer"] != binding["issuer"] or android["sync_server"].rstrip("/") != origin:
            raise ValueError("existing identity differs from server")
        jwks_path = Path(values.get("ZAPIME_OIDC_PUBLIC_JWKS", ""))
        public = oidc.public_keys(jwks_path)
        subject = binding["subject"]
        complete = (values.get("ZAPIME_CONSOLE_ORIGIN") == origin
                    and values.get("ZAPIME_CONSOLE_AUTHORIZATION_ENDPOINT") == android["authorization"]
                    and values.get("ZAPIME_CONSOLE_TOKEN_ENDPOINT") == android["token"]
                    and values.get("ZAPIME_OIDC_ISSUER") == android["issuer"]
                    and values.get("ZAPIME_OIDC_CLIENT_ID") == android["client_id"]
                    and values.get("ZAPIME_OIDC_AUDIENCE") == android["resource"]
                    and values.get("ZAPIME_OIDC_JWKS_FILE") == "/run/zapime-oidc.json")
        if complete:
            admins = json.loads(values.get("ZAPIME_CONSOLE_ADMINS", "[]"))
            if not isinstance(admins, list) or {"issuer": binding["issuer"], "subject": subject} not in admins:
                raise ValueError("existing administrator policy differs")
            for admin in admins:
                if not isinstance(admin, dict) or set(admin) != {"issuer", "subject"}:
                    raise ValueError("existing administrator policy invalid")
                https_origin(admin["issuer"])
                oidc.identifier(admin["subject"])
            if bool(values.get("ZAPIME_CONSOLE_PASSWORD_RESET_ENDPOINT")) != bool(values.get("ZAPIME_CONSOLE_PASSWORD_RESET_TOKEN")):
                raise ValueError("existing password reset adapter incomplete")
            if values.get("ZAPIME_CONSOLE_PASSWORD_RESET_ENDPOINT"):
                https_origin(values["ZAPIME_CONSOLE_PASSWORD_RESET_ENDPOINT"])
            if signer:
                with tempfile.TemporaryDirectory(prefix=".console-signer-", dir=root) as folder:
                    source = Path(folder) / "subject"
                    source.write_text(subject, encoding="utf-8")
                    oidc.prepare(root, android_path, jwks_path, source, signer, account)
            print("后台外部身份配置 [就绪]", flush=True)
            return
    else:
        print("身份服务须支持 RFC9068 RS256 访问令牌、zapime.device_enrollment 授权范围、最长 5 分钟有效期及浏览器 Code + PKCE S256。", flush=True)
        issuer = binding["issuer"] if binding is not None else terminal.ask("OIDC 签发方 HTTPS 地址：").strip()
        android = {"issuer": issuer,
                   "authorization": terminal.ask("OIDC 授权端点 HTTPS 地址：").strip(),
                   "token": terminal.ask("OIDC 令牌端点 HTTPS 地址：").strip(),
                   "resource": terminal.ask("OIDC 资源或受众 HTTPS 地址：").strip(),
                   "client_id": terminal.ask("OIDC 客户端 ID：").strip(),
                   "sync_server": origin, "callback": origin + "/account-login/callback"}
        public = download_jwks(terminal.ask("公开 JWKS HTTPS 地址：").strip())
        subject = binding["subject"] if binding is not None else terminal.ask("已核验管理员 subject：").strip()
    client_secret = terminal.ask("OIDC 客户端密钥（公开 PKCE 客户端直接回车）：", secret=True)
    reset_endpoint = reset_token = ""
    if terminal.ask("配置密码重置适配器？[y/N]：").lower() == "y":
        reset_endpoint = terminal.ask("密码重置适配器 HTTPS 地址：").strip()
        reset_token = terminal.ask("密码重置适配器访问令牌：", secret=True)
    plan = {"format": 1, "config": android, "subject": subject, "jwks": public.decode(), "account": account,
            "client_secret": client_secret, "reset_endpoint": reset_endpoint, "reset_token": reset_token, "signer": signer}
    with staged_plan(root, plan, signer):
        pass
    create_only(pending, oidc.json_bytes(plan), 0o600)
    publish(root, plan, signer, require_existing)
    print("后台外部身份配置 [就绪]", flush=True)


def builtin_configure(root, signer=""):
    root, origin, values = installation(root)
    if values.get("ZAPIME_CONSOLE_ORIGIN") and values["ZAPIME_CONSOLE_ORIGIN"] != origin:
        raise ValueError("existing console origin differs from the deployment")
    updates = master_key(root, values)
    updates["ZAPIME_CONSOLE_ORIGIN"] = origin
    state = root / "builtin"
    state.mkdir(mode=0o700, exist_ok=True)
    info = state.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o077:
        raise ValueError("local account state permissions invalid")
    issuer = origin + "/account"
    authorization = origin + "/console/auth/authorize"
    token = origin + "/console/auth/token"
    android = {"issuer": issuer, "authorization": authorization, "token": token,
               "resource": origin, "client_id": "zapime-native", "sync_server": origin,
               "callback": origin + "/account-login/callback"}
    windows = {"issuer": issuer, "authorization_endpoint": authorization, "token_endpoint": token,
               "audience": origin, "client_id": "zapime-native", "server": origin,
               "user_center": origin + "/console/"}
    for name, value in (("android.json", android), ("windows.json", windows)):
        path = state / name
        if path.exists() or path.is_symlink():
            if private_json(path, 8192) != value:
                raise ValueError("existing local account client configuration differs")
        else:
            create_only(path, oidc.json_bytes(value), 0o600)
    if signer:
        compact = signer.replace(":", "").upper()
        if not re.fullmatch(r"[0-9A-F]{64}", compact):
            raise ValueError("APK signer invalid")
        fingerprint = ":".join(compact[i:i + 2] for i in range(0, 64, 2))
        asset_data = oidc.json_bytes([{"relation": [oidc.RELATION], "target": {
            "namespace": "android_app", "package_name": "org.zapime.android",
            "sha256_cert_fingerprints": [fingerprint]}, "relation_extensions": {oidc.RELATION: {
                "dynamic_app_link_components": [{"/": "/account-login/callback"}, {"/": "*", "exclude": True}]}}}])
        asset_path = state / ("assetlinks-" + hashlib.sha256(asset_data).hexdigest() + ".json")
        previous = values.get("ZAPIME_ASSETLINKS")
        if previous and Path(previous).is_file() and oidc.read_limited(Path(previous), 8192) == asset_data:
            asset_path = Path(previous)
        else:
            oidc.atomic_write(asset_path, asset_data, 0o444)
        # The public association is mounted directly from its exact path.
        updates["ZAPIME_ASSETLINKS"] = str(asset_path)
    lines, _ = settings(root)
    if (all(values.get(name) == value for name, value in updates.items())
            and values.get("ZAPIME_BUILTIN_ACCOUNTS") == "1" and values.get("ZAPIME_OIDC_AUTO_ENROLL") == "1"):
        return
    names = set(updates) | {"ZAPIME_BUILTIN_ACCOUNTS", "ZAPIME_OIDC_AUTO_ENROLL"}
    lines = [line for line in lines if line.split("=", 1)[0].strip() not in names]
    lines.extend(name + "=" + dotenv_quote(value) for name, value in updates.items())
    lines += ["ZAPIME_BUILTIN_ACCOUNTS=1", "ZAPIME_OIDC_AUTO_ENROLL=1"]
    oidc.atomic_write(root / "config.env", ("\n".join(lines) + "\n").encode())


def account_cli(root, compose_file, command, data=None):
    # Credentials are streamed to the trusted local container, not passed in
    # arguments, environment variables, terminal output or a file.
    argv = ["docker", "compose", "--env-file", str(root / "config.env"), "-f", str(compose_file),
            "run", "--rm", "--no-deps", "-T", "sync", command]
    result = subprocess.run(argv, input=None if data is None else oidc.json_bytes(data),
                            stdin=subprocess.DEVNULL if data is None else None,
                            capture_output=True, timeout=120)
    if result.returncode or len(result.stdout) > 8192:
        raise ValueError("account service command rejected")
    return result.stdout


def provision_cli(root, compose_file, command, data=None):
    identity = json.loads(account_cli(root, compose_file, command, data))
    if not isinstance(identity, dict) or type(identity.get("ready")) is not bool:
        raise ValueError("local administrator response invalid")
    if identity["ready"]:
        exact_uuid(identity.get("account_id"))
    elif identity.get("account_id"):
        raise ValueError("local administrator response inconsistent")
    return identity


def optional_external(root, signer, terminal, external=None):
    marker = root / EXTERNAL_CHOICE
    configured = root / "oidc/binding.json"
    pending = root / PENDING
    # Existing provider bindings and interrupted external setup retain their
    # original account/key checks, without silently binding by email.
    if any(path.exists() or path.is_symlink() for path in (configured, pending)):
        configure(root, signer, terminal=terminal)
        enabled = True
    elif marker.exists() or marker.is_symlink():
        if private_json(marker, 1024) != {"enabled": False}:
            raise ValueError("selected external identity configuration missing")
        return False
    else:
        if external is None:
            # Preserve the explicit library setup flow for legacy callers.
            answer = terminal.ask("启用外部登录（OIDC）？[y/N]：").lower()
            if answer not in {"", "n", "y"}:
                raise ValueError("select y or n")
            enabled = answer == "y"
        else:
            enabled = external
        if enabled:
            configure(root, signer, terminal=terminal)
    selection = {"enabled": enabled}
    if marker.exists() or marker.is_symlink():
        previous = private_json(marker, 1024)
        if previous != selection:
            # The operator explicitly provided an external binding after a
            # local-only setup. It was validated above; retain the new choice.
            if previous != {"enabled": False} or not enabled:
                raise ValueError("external sign-in selection changed unexpectedly")
            oidc.atomic_write(marker, oidc.json_bytes(selection))
    else:
        create_only(marker, oidc.json_bytes(selection), 0o600)
    return enabled


def bind_external_before_local(root, compose_file):
    """Bind the verified external identity before the first local account.

    Legacy bootstrap-oidc-account requires an empty database unless the exact
    binding already exists. Retrying the persisted binding is idempotent.
    """
    state = root / "oidc"
    binding = private_json(state / "binding.json", 4096)
    if set(binding) != {"issuer", "subject", "account"}:
        raise ValueError("OIDC binding invalid")
    exact_uuid(binding["account"])
    oidc.identifier(binding["subject"])
    https_origin(binding["issuer"])
    mode = oidc.read_limited(state / "binding-mode", 16).decode("ascii").strip()
    commands = {"bootstrap": "bootstrap-oidc-account", "bind": "bind-oidc-account"}
    if mode not in commands:
        raise ValueError("OIDC binding mode invalid")
    if account_cli(root, compose_file, commands[mode], binding).strip():
        raise ValueError("external binding response invalid")
    print("外部身份绑定 [就绪]", flush=True)


def reissue_admin(root, compose_file, terminal=None):
    terminal = terminal or Terminal()
    root, origin, _ = installation(root)
    status = provision_cli(root, compose_file, "local-admin-status")
    if not status.get("initial_password"):
        print("未找到待首次改密的管理员，未修改任何账号。", flush=True)
        return False
    account = status["account_id"]
    if private_json(root / ADMIN_RECEIPT, 1024) != {"account_id": account}:
        raise ValueError("administrator receipt differs")
    if terminal.ask("重发会立即停用旧初始密码。输入「确认重发」继续：") != "确认重发":
        print("已取消，原密码保持有效。", flush=True)
        return False
    password = secrets.token_urlsafe(24)
    updated = provision_cli(root, compose_file, "reissue-local-admin", {
        "account_id": account, "credential_epoch": status["credential_epoch"], "password": password})
    if not (updated.get("initial_password") and updated["account_id"] == account
            and updated["username"] == status["username"]
            and updated["credential_epoch"] == status["credential_epoch"] + 1):
        raise ValueError("administrator reissue not confirmed")
    terminal.show_initial(origin, updated["username"], password)
    return True


def bootstrap_builtin(root, compose_file, signer="", terminal=None, *, external=None, prompt_signer=True):
    terminal = terminal or Terminal()
    root, origin, values = installation(root)
    if values.get("ZAPIME_BUILTIN_ACCOUNTS") != "1":
        raise ValueError("local account configuration is incomplete")
    status = provision_cli(root, compose_file, "local-admin-status")
    receipt = root / ADMIN_RECEIPT
    previous = private_json(receipt, 1024) if receipt.exists() or receipt.is_symlink() else None
    if previous is not None and (not status["ready"] or previous != {"account_id": status.get("account_id")}):
        raise ValueError("original local administrator is missing or differs; restore the original database")
    if status["ready"]:
        # A successful bootstrap follows the external choice. Subsequent
        # installations leave the administrator, password and settings intact.
        if any(path.exists() or path.is_symlink() for path in (root / "oidc/binding.json", root / PENDING, root / EXTERNAL_CHOICE)):
            if optional_external(root, signer, terminal, external):
                bind_external_before_local(root, compose_file)
        if previous is None:
            create_only(receipt, oidc.json_bytes({"account_id": status["account_id"]}), 0o600)
        if status.get("initial_password"):
            print("已保留初始账号。若遗失密码，请在管理后台就绪后按 q 退出，再执行 sudo zapime reissue-admin。", flush=True)
        print("本地管理员 [就绪]", flush=True)
        return status
    while True:
        answer = terminal.ask("开放用户注册？[y/N]：").strip().lower()
        if answer == "q":
            raise SystemExit(2)
        if answer in {"", "n", "y"}:
            break
        print("请输入 y 或 n，直接回车关闭注册，输入 q 暂停安装。", flush=True)
    username = "admin_" + secrets.token_hex(5)
    password = secrets.token_urlsafe(24)
    enabled = optional_external(root, signer, terminal, external)
    if prompt_signer and not signer and not settings(root)[1].get("ZAPIME_ASSETLINKS"):
        signer = terminal.ask("Android APK 证书 SHA-256（未签名直接回车）：").strip()
        if signer:
            builtin_configure(root, signer)
    if enabled:
        bind_external_before_local(root, compose_file)
    status = provision_cli(root, compose_file, "bootstrap-local-admin", {
        "username": username, "password": password, "registration_open": answer == "y",
        "oidc_enabled": enabled, "initial_password": True})
    if not status["ready"] or status.get("created") is not True:
        raise ValueError("administrator bootstrap did not complete")
    verified = provision_cli(root, compose_file, "local-admin-status")
    if (verified.get("account_id") != status["account_id"] or verified.get("username") != username
            or verified.get("initial_password") is not True):
        raise ValueError("administrator bootstrap could not be verified")
    create_only(receipt, oidc.json_bytes({"account_id": status["account_id"]}), 0o600)
    terminal.show_initial(origin, username, password)
    print("本地管理员 [就绪]", flush=True)
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--android-signer", default="")
    parser.add_argument("--external-oidc", action="store_true")
    parser.add_argument("--require-existing-account", action="store_true")
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--builtin-prepare", action="store_true")
    action.add_argument("--bootstrap-admin", type=Path, metavar="COMPOSE_FILE")
    action.add_argument("--reissue-admin", type=Path, metavar="COMPOSE_FILE")
    args = parser.parse_args()
    try:
        if sys.platform != "linux" or os.geteuid() != 0:
            raise ValueError("root Linux installer required")
        if args.builtin_prepare:
            builtin_configure(args.root, args.android_signer)
        elif args.reissue_admin:
            if not reissue_admin(args.root, args.reissue_admin):
                return 2
        elif args.bootstrap_admin:
            bootstrap_builtin(args.root, args.bootstrap_admin, args.android_signer,
                              external=args.external_oidc, prompt_signer=False)
        else:
            configure(args.root, args.android_signer, require_existing=args.require_existing_account)
    except (OSError, ValueError, TypeError, KeyError, EOFError, KeyboardInterrupt, getpass.GetPassWarning, subprocess.TimeoutExpired) as failure:
        print("后台配置未通过（" + type(failure).__name__ + "）。已保留原密钥及配置。请核对输入或恢复原密钥后重试。", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
