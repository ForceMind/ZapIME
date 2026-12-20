#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Private synthetic PTY/HTTPS fixture, callable only by installer acceptance.

Runs only in the protected empty Linux CI runner. HTTPS uses an isolated CA
and a private Docker-gateway reverse proxy. The default wizard uses real
PostgreSQL without object storage credentials or a storage adapter.
"""
from contextlib import contextmanager, nullcontext
from hashlib import sha256
from http.cookiejar import CookieJar
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import http.client
import json
import ipaddress
import os
from pathlib import Path
import re
import select
import signal
import shlex
import shutil
import socket
import ssl
import stat
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from zipfile import ZipFile


def require_ci(install):
    if (sys.platform != 'linux' or os.environ.get('GITHUB_ACTIONS') != 'true'
            or os.geteuid() != 0 or install != Path('/opt/zapime')):
        raise RuntimeError('wizard fixture requires the protected root Linux CI')


def read_local_config(install):
    """Read protected values in-process; never print their contents."""
    path = install / 'config.env'
    assert path.is_file() and not path.is_symlink() and path.stat().st_mode & 0o077 == 0
    pairs = [line.split('=', 1) for line in path.read_text().splitlines() if '=' in line]
    values = dict(pairs)
    assert len(pairs) == len(values)
    assert values.get('ZAPIME_OBJECT_BACKEND') == 'postgres'
    assert not any(value for name, value in values.items() if name.startswith('ZAPIME_S3_'))
    assert re.fullmatch(r'[0-9a-f]{32}', values['ZAPIME_INSTALLATION_ID'])
    assert re.fullmatch(r'[0-9a-f]{64}', values['POSTGRES_PASSWORD'])
    return values


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


def browser(cert):
    context = ssl.create_default_context(cafile=str(cert))

    class LocalConnection(http.client.HTTPSConnection):
        def connect(self):
            raw = socket.create_connection(('127.0.0.1', 443), timeout=self.timeout)
            self.sock = context.wrap_socket(raw, server_hostname=self.host)

    class LocalHTTPS(urllib.request.HTTPSHandler):
        def https_open(self, request):
            return self.do_open(LocalConnection, request, context=context)

    return urllib.request.build_opener(urllib.request.ProxyHandler({}),
                                      urllib.request.HTTPCookieProcessor(CookieJar()), LocalHTTPS(), NoRedirect())


def browser_request(opener, url, data=None, headers=None):
    request = urllib.request.Request(url, data=data, headers=headers or {})
    try:
        reply = opener.open(request, timeout=15)
    except urllib.error.HTTPError as failure:
        reply = failure
    with reply:
        body = reply.read(128 * 1024 + 1)
        assert len(body) <= 128 * 1024
        return reply.status, reply.headers, body


def admin_login(cert, issuer, origin, expected_account, expected_accounts):
    opener = browser(cert)
    url = origin + '/console/auth/login?return_to=admin'
    authorization = token_callback = False
    events = []
    known_paths = {'/console/auth/login': 'console_login', '/auth': 'oidc_authorize',
                   '/console/auth/callback': 'console_callback', '/console/admin/': 'admin_page'}
    for _ in range(24):
        status, headers, body = browser_request(opener, url)
        route = urllib.parse.urlsplit(url).path
        phase = 'oidc_interaction' if route.startswith('/fixture-login/') else known_paths.get(route, 'other')
        events.append((phase, status))
        if status in (302, 303):
            target = urllib.parse.urljoin(url, headers['Location'])
            parts = urllib.parse.urlsplit(target)
            assert parts.scheme == 'https' and parts.netloc in (
                urllib.parse.urlsplit(issuer).netloc, urllib.parse.urlsplit(origin).netloc)
            if target.startswith(issuer + '/auth?'):
                values = urllib.parse.parse_qs(parts.query)
                assert values['code_challenge_method'] == ['S256'] and len(values['code_challenge'][0]) == 43
                assert values['redirect_uri'] == [origin + '/console/auth/callback']
                authorization = True
            if target.startswith(origin + '/console/auth/callback?'):
                values = urllib.parse.parse_qs(parts.query)
                assert values.get('code') and values.get('state')
                token_callback = True
            url = target
            continue
        if status == 200 and url.startswith(issuer + '/fixture-login/'):
            match = re.search(rb'name="challenge" value="([A-Za-z0-9_-]+)"', body)
            assert match
            status, headers, _ = browser_request(opener, url,
                urllib.parse.urlencode({'challenge': match[1].decode()}).encode(),
                {'Content-Type': 'application/x-www-form-urlencoded'})
            events.append(('oidc_interaction_post', status))
            assert status in (302, 303), f'authorization steps {events}'
            url = urllib.parse.urljoin(url, headers['Location'])
            continue
        assert status == 200 and url == origin + '/console/admin/', f'authorization steps {events}'
        break
    else:
        raise AssertionError(f'bounded OAuth redirect chain did not finish: {events}')
    assert authorization and token_callback
    status, _, body = browser_request(opener, origin + '/console/api/session')
    session = json.loads(body)
    assert status == 200 and session['account_id'] == expected_account and session['admin'] is True
    status, _, body = browser_request(opener, origin + '/console/api/admin/accounts',
        headers={'X-Console-Account-ID': expected_account})
    accounts = json.loads(body)
    assert status == 200 and {account['account_id'] for account in accounts['accounts']} == expected_accounts
    return opener


LOCAL_USERNAME = 'synthetic-admin'
LOCAL_PASSWORD = 'WizardSynthetic-Password123!'
APK_SIGNER = '12' * 32


def complete_generated_admin(cert, origin, credentials):
    """Exercise the first login without ever exposing the generated credentials."""
    username, password = credentials
    assert re.fullmatch(r'admin_[0-9a-f]{10}', username)
    assert re.fullmatch(r'[A-Za-z0-9_-]{32}', password)
    opener = browser(cert)
    headers = {'Origin': origin, 'Content-Type': 'application/json'}
    initial = {'login': username, 'password': password}
    status, response_headers, body = browser_request(
        opener, origin + '/console/api/local/login', json.dumps(initial).encode(), headers)
    response = json.loads(body)
    assert status == 200 and response.get('ok') is True and response.get('initial_password') is True
    assert response.get('username') == username and not response_headers.get_all('Set-Cookie')
    assert browser_request(opener, origin + '/console/api/session')[0] == 401
    assert browser_request(opener, origin + '/console/api/admin/accounts')[0] in (400, 401, 403)
    status, _, body = browser_request(
        opener, origin + '/console/api/local/native-login', json.dumps(initial).encode(), headers)
    assert status in (400, 401, 403, 409), 'initial password must not grant native identity'
    changed = dict(initial, username=LOCAL_USERNAME, new_password=LOCAL_PASSWORD)
    status, _, body = browser_request(
        opener, origin + '/console/api/local/complete-initial', json.dumps(changed).encode(), headers)
    assert status == 200 and json.loads(body).get('ok') is True
    assert browser_request(opener, origin + '/console/api/session')[0] == 401
    # The first login and the setup response may not confer a reusable identity.
    status, _, _ = browser_request(
        opener, origin + '/console/api/local/login', json.dumps(initial).encode(), headers)
    assert status in (400, 401, 403, 409)


def local_admin_login(cert, origin, expected_account, expected_accounts, external):
    opener = browser(cert)
    status, _, _ = browser_request(opener, origin + '/console/')
    assert status == 200
    status, _, body = browser_request(opener, origin + '/console/api/local/config')
    config = json.loads(body)
    assert status == 200 and config['enabled'] and config['registration_open']
    assert config['oidc_available'] is external and config['oidc_enabled'] is external
    status, headers, body = browser_request(opener, origin + '/console/api/local/login',
        json.dumps({'login': LOCAL_USERNAME, 'password': LOCAL_PASSWORD}).encode(),
        {'Origin': origin, 'Content-Type': 'application/json'})
    assert status == 200 and json.loads(body)['ok'] is True
    assert any('HttpOnly' in cookie and 'Secure' in cookie for cookie in headers.get_all('Set-Cookie', []))
    status, _, body = browser_request(opener, origin + '/console/api/session')
    session = json.loads(body)
    assert status == 200 and session['account_id'] == expected_account and session['admin'] is True
    status, _, body = browser_request(opener, origin + '/console/api/admin/accounts',
        headers={'X-Console-Account-ID': expected_account})
    accounts = json.loads(body)
    assert status == 200 and {account['account_id'] for account in accounts['accounts']} == expected_accounts
    return opener


def copy_private_state(source, destination):
    """Copy only the installer's config/key/identity state for synthetic restore."""
    def copy_item(path, target):
        info = path.lstat()
        if stat.S_ISDIR(info.st_mode):
            target.mkdir(mode=info.st_mode & 0o777)
            for child in path.iterdir():
                copy_item(child, target/child.name)
        elif stat.S_ISREG(info.st_mode):
            shutil.copy2(path, target)
        else:
            raise AssertionError('unexpected private installation state type')
        os.chown(target, info.st_uid, info.st_gid)
        os.chmod(target, info.st_mode & 0o777)
    destination.mkdir(mode=0o700)
    for name in ('installation-v1', 'config.env', 'console-key.json', 'console-secrets', 'builtin', 'external-login.choice'):
        copy_item(source/name, destination/name)


def stage_local_restore(install, work, command, query, opener, origin):
    require_ci(install)
    status, _, body = browser_request(opener, origin+'/console/api/session')
    actor = json.loads(body)
    assert status == 200 and actor['admin'] is True
    headers = {'Origin': origin, 'Content-Type': 'application/json', 'X-Console-Account-ID': actor['account_id'],
               'X-CSRF-Token': actor['csrf_token']}
    status, _, _ = browser_request(opener, origin+'/console/api/material/enable',
        json.dumps({'consent': True}).encode(), headers)
    assert status == 200
    entry = {'record_id': str(uuid.uuid4()), 'operation_id': str(uuid.uuid4()), 'base_revision': 0, 'deleted': False,
             'content': {'type': 'dictionary', 'scheme': 'pinyin', 'code': 'ceshi',
                         'text': '合成首装备份词条', 'weight': 1}}
    status, _, body = browser_request(opener, origin+'/console/api/records', json.dumps(entry).encode(), headers)
    assert status == 200 and json.loads(body)['server_revision'] == 1
    assert query("SELECT count(*) FROM zapime_operations WHERE change->>'storage_version'='2'") == '0'
    assert query("SELECT count(*) FROM zapime_operations WHERE change::text LIKE '%合成首装备份词条%'") == '0'
    status, _, body = browser_request(opener, origin+'/console/api/local/create',
        json.dumps({'username': 'synthetic-pending', 'password': LOCAL_PASSWORD}).encode(),
        {'Origin': origin, 'Content-Type': 'application/json', 'X-Console-Account-ID': actor['account_id'],
         'X-CSRF-Token': actor['csrf_token']})
    result = json.loads(body)
    prefix = origin+'/console/#reset='
    assert status == 200 and result.get('reset_url', '').startswith(prefix)
    token = result['reset_url'][len(prefix):]
    assert re.fullmatch(r'[A-Za-z0-9_-]{43}', token)
    pending = query("SELECT account_id FROM zapime_local_accounts WHERE username='synthetic-pending'")
    assert re.fullmatch(r'[0-9a-f-]{36}', pending)
    assert query('SELECT count(*) FROM zapime_local_tokens') == '1'
    password_digest = query("SELECT md5(password_hash) FROM zapime_local_accounts WHERE username='synthetic-admin'")
    assert re.fullmatch('[0-9a-f]{32}', password_digest)
    backup = work/'local-account.dump'
    command('/usr/local/bin/zapime', 'backup', str(backup))
    assert backup.is_file() and backup.with_suffix('.dump.objects.tar').is_file()
    state = work/'restore-state'
    copy_private_state(install, state)
    return backup, state, actor['account_id'], pending, password_digest, token, entry


def restore_local_preview(install, work, delivery, command, cleanup, env, cert, key, ca_bundle, opener, staged):
    require_ci(install)
    backup, state, account, pending, password_digest, token, entry = staged
    cleanup()
    assert not install.exists() and not Path('/usr/local/bin/zapime').exists()
    assert subprocess.run(['docker','network','inspect','zapime_default'], env=env, capture_output=True).returncode != 0
    copy_private_state(state, install)
    # Restore into a fresh database volume with the original private identity.
    read_local_config(install)
    command('docker', 'network', 'create', '--label', 'com.docker.compose.project=zapime',
            '--label', 'com.docker.compose.network=default', 'zapime_default')
    network = json.loads(command('docker', 'network', 'inspect', 'zapime_default', capture=True))[0]
    gateways = [item['Gateway'] for item in network['IPAM']['Config'] if item.get('Gateway')]
    assert len(gateways) == 1
    with ZipFile(delivery/'runtime/zapime-runtime.zip') as package:
        manifest = json.loads(package.read('manifest.json'))
    pin = sha256((delivery/'runtime/release-public.pem').read_bytes()).hexdigest()
    args = ['bash', str(delivery/'bootstrap.sh'), '--install', '--bundle', str(delivery/'runtime'),
            '--version', manifest['version'], '--key-sha256', pin, '--', '--existing-proxy',
            '--image-archive', str(delivery/'images.tar'), '--restore', str(backup)]
    restore_env = dict(env, CURL_CA_BUNDLE=str(ca_bundle), SSL_CERT_FILE=str(ca_bundle),
                       NO_PROXY='127.0.0.1', no_proxy='127.0.0.1')
    origin = 'https://127.0.0.1'
    with proxy(cert, key, 'unused.example.test', None, {}, gateways[0]):
        installed = subprocess.run(args, env=restore_env, stdin=subprocess.DEVNULL, capture_output=True,
                                   check=True, timeout=600)
        assert b'HTTPS [PASS]' in installed.stdout
        assert not (install/'public-app-link.verified').exists()
        assert not (install/'owner.json').exists()
        assert (install/'builtin/admin.json').read_bytes() == (state/'builtin/admin.json').read_bytes()
        assert (install/'console-secrets/master.key').read_bytes() == (state/'console-secrets/master.key').read_bytes()
        def query(sql):
            return command('docker','compose','--env-file',str(install/'config.env'),'-f',
                           str(install/'current/services/sync/compose.yml'),'exec','-T','db','psql','-U','zapime','-Atc',sql,capture=True).strip()
        assert query('SELECT count(*) FROM zapime_console_sessions') == '0'
        assert query('SELECT count(*) FROM zapime_local_tokens') == '0'
        assert query('SELECT count(*) FROM zapime_devices WHERE revoked_at IS NOT NULL') == '1'
        assert query('SELECT bootstrap_account FROM zapime_local_settings WHERE id=1') == account
        assert query("SELECT md5(password_hash) FROM zapime_local_accounts WHERE username='synthetic-admin'") == password_digest
        status, _, _ = browser_request(opener, origin+'/console/api/session')
        assert status == 401
        status, _, _ = browser_request(browser(cert), origin+'/console/api/local/reset',
            json.dumps({'token': token, 'password': 'SyntheticReplacement-password123'}).encode(),
            {'Origin': origin, 'Content-Type': 'application/json'})
        assert status in (400, 401, 403, 409)
        restored_session = local_admin_login(cert, origin, account, {account, pending}, False)
        assert query('SELECT count(*) FROM zapime_console_sessions') == '1'
        status, _, body = browser_request(restored_session, origin+'/console/api/records?kind=dictionary',
                                          headers={'X-Console-Account-ID': account})
        assert status == 200
        records = json.loads(body)['records']
        assert len(records) == 1 and records[0]['server_revision'] == 1
        assert records[0]['record']['id'] == entry['record_id'] and records[0]['record']['content'] == entry['content']
        assert query("SELECT count(*) FROM zapime_operations WHERE change->>'storage_version'='2'") == '0'
    print('PASS signed local account backup/restore: fresh PostgreSQL volume, same account UUID/password/key and decrypted dictionary record, browser cookie revoked and pending reset token unusable', flush=True)


def run_pty(command, env, prompts, ready, timeout=600, hidden_values=(), expected_exit=0, host_port=8787,
            expect_generated=False):
    """One controlling terminal; transcript stays bounded/private, never printed."""
    import errno
    import pty
    import termios
    pid, descriptor = pty.fork()
    if pid == 0:
        attributes = termios.tcgetattr(0)
        attributes[3] &= ~termios.ECHO
        termios.tcsetattr(0, termios.TCSANOW, attributes)
        os.execvpe('bash', ['bash', '-c', command], env)
    deadline = time.monotonic() + timeout
    buffer = b''
    observed = set()
    prompt_index = 0
    search_from = 0
    partial_line = b''
    credentials = {}
    handoff_seen = False
    credential_patterns = {
        'username': ('管理员用户名：'.encode(), re.compile(rb'admin_[0-9a-f]{10}')),
        'password': ('初始密码：'.encode(), re.compile(rb'[A-Za-z0-9_-]{32}')),
    }
    # Only fixed stage identifiers and numeric prompt indices leave the PTY.
    # Neither matched values, arbitrary installer output, nor file contents
    # are included in an error diagnostic.
    stage_markers = tuple((name, wire.encode()) for name, wire in (
        ('storage-ready', '本地存储检查 [通过]'),
        ('local-ready', f'本地服务已启动，服务端口：{host_port}'),
        ('local-address', f'本地地址：http://127.0.0.1:{host_port}'),
        ('domain-rejected', 'HTTPS 校验失败，请检查隧道、DNS 和证书，或重新填写域名。'),
        ('https', 'HTTPS [通过]'), ('admin-page', '管理后台 [就绪]'),
        ('oidc-configured', '后台外部身份配置 [就绪]'),
        ('oidc-bound', '外部身份绑定 [就绪]'), ('local-admin', '本地管理员 [就绪]'),
        ('config-rejected', '后台配置未通过'), ('install-stopped', '安装已停止'),
        ('admin-session', '安装成功，管理员登录 [通过]'),
    ))
    markers = set()
    def diagnosis(exit_code):
        failed_lines = re.findall('安装已停止（第 ([0-9]{1,5}) 行）'.encode(), buffer)
        line = failed_lines[-1].decode("ascii") if failed_lines else "unknown"
        return ('wizard process failed; transcript withheld; exit=%s; prompts=%s; phases=%s' % (
            exit_code, ','.join(str(index) for index in sorted(item for item in observed if isinstance(item, int))),
            ','.join(name for name, _ in stage_markers if name in markers))) + '; installer line=' + line
    def read_output(wait):
        nonlocal buffer, search_from, partial_line, handoff_seen
        if not select.select([descriptor], [], [], wait)[0]:
            return False
        try:
            chunk = os.read(descriptor, 8192)
        except OSError as exc:
            if exc.errno != errno.EIO:
                raise
            return False
        if not chunk:
            return False
        full = buffer + chunk
        dropped = max(0, len(full) - 128 * 1024)
        buffer = full[dropped:]
        search_from = max(0, search_from - dropped)
        assert all(value.encode() not in buffer for value in hidden_values), 'secret appeared in terminal transcript'
        assert not any(prompt in buffer for prompt in (
            b'Cloudflare Account ID (32 hex):', b'R2 bucket name:', b'HTTPS domain (hostname only):',
            b'R2 Access Key ID:', b'R2 Secret Access Key:', b'Administrator username:',
            '管理员密码：'.encode(), '再次输入管理员密码：'.encode(),
            '管理员登录后按回车继续（输入 q 退出）：'.encode(),
        )), 'obsolete or untranslated wizard prompt'
        # Track completed credential lines as they arrive. Do not retain an
        # unbounded transcript or include generated values in diagnostics.
        lines = (partial_line + chunk).split(b'\n')
        partial_line = lines.pop()[-128 * 1024:]
        for line in lines:
            if 'password' in credentials:
                assert credentials['password'].encode('ascii') not in line, 'initial password repeated'
            if '管理后台 [就绪]'.encode() in line:
                handoff_seen = True
            for field, (label, pattern) in credential_patterns.items():
                if line.startswith(label):
                    value = line[len(label):].rstrip(b'\r')
                    assert pattern.fullmatch(value), 'invalid generated credential format'
                    assert expect_generated and field not in credentials, 'unexpected repeated credential display'
                    assert not handoff_seen, 'credential display after login handoff'
                    credentials[field] = value.decode('ascii')
        if 'password' in credentials:
            assert buffer.count(credentials['password'].encode('ascii')) <= 1, 'initial password repeated'
        markers.update(name for name, wire in stage_markers if wire in buffer)
        return True

    exited = False
    try:
        while time.monotonic() < deadline:
            read_output(0.2)
            # Consume each occurrence exactly once, in order. A wrong-domain
            # retry must wait for a new prompt before supplying the valid host.
            while prompt_index < len(prompts):
                prompt, answer = prompts[prompt_index]
                position = buffer.find(prompt.encode(), search_from)
                if position < 0:
                    break
                search_from = position + len(prompt.encode())
                if callable(answer):
                    answer = answer(frozenset(markers))
                observed.add(prompt_index)
                prompt_index += 1
                os.write(descriptor, answer.encode() + b'\n')
            if 'admin-page' in markers and 'ready' not in observed:
                observed.add('ready')
                assert prompt_index == len(prompts), diagnosis('premature_admin')
                if expect_generated:
                    assert set(credentials) == {'username', 'password'}, 'missing generated credentials'
                    ready((credentials['username'], credentials['password']))
                else:
                    ready()
            finished, state = os.waitpid(pid, os.WNOHANG)
            if finished:
                exited = True
                # ready() may finish both logins while the child writes its
                # receipt and exits. waitpid does not drain the PTY buffer.
                while time.monotonic() < deadline and read_output(0):
                    pass
                exit_code = os.waitstatus_to_exitcode(state)
                assert exit_code == expected_exit, diagnosis(exit_code)
                assert prompt_index == len(prompts), diagnosis('missing_prompts')
                if expected_exit == 0:
                    assert 'admin-page' in markers and 'admin-session' in markers, diagnosis('missing_completion')
                    if expect_generated:
                        assert 'ready' in observed and set(credentials) == {'username', 'password'}, diagnosis('missing_credentials')
                    # A repeat of an already-authenticated install can emit
                    # both markers and exit during the final PTY drain.
                    if not prompts:
                        observed.add('ready')
                else:
                    assert 'admin-session' not in markers and 'admin-page' not in markers, diagnosis('premature_completion')
                return observed
        raise AssertionError(diagnosis('timeout'))
    finally:
        if not exited:
            # forkpty creates this child's own session/process group. Never
            # signal an inherited parent group or any unrelated job process.
            try:
                if os.getpgid(pid) != pid or os.getsid(pid) != pid:
                    raise RuntimeError('unexpected PTY process group')
                os.killpg(pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            stop_deadline = time.monotonic() + 5
            while time.monotonic() < stop_deadline:
                finished, _ = os.waitpid(pid, os.WNOHANG)
                if finished:
                    break
                time.sleep(0.05)
            else:
                try:
                    os.killpg(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                os.waitpid(pid, 0)
        os.close(descriptor)


@contextmanager
def proxy(cert, key, issuer_host, oidc_port, release_files, gateway, *, pending=False, host_port=8787):
    address = ipaddress.ip_address(gateway)
    private_ranges = ('10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16')
    if address.version != 4 or not any(address in ipaddress.ip_network(block) for block in private_ranges):
        raise RuntimeError('explicit Docker private IPv4 gateway required')
    upstream = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    connected = threading.Event()
    wrong_probe = threading.Event()
    if not pending:
        connected.set()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def handle_request(self):
            host = self.headers.get('Host', '')
            # A second TLS endpoint presents a valid certificate and healthy
            # protocol, but deliberately has no instance-specific route.
            if self.server.server_address[0] == '127.0.0.2':
                if self.command == 'GET' and host == '127.0.0.2' and self.path == '/healthz':
                    payload = b'{"status":"ready","protocol":1}'
                    self.send_response(200)
                    self.send_header('Content-Type', 'application/json')
                    self.send_header('Content-Length', str(len(payload)))
                    self.end_headers()
                    self.wfile.write(payload)
                else:
                    if self.path.startswith('/.well-known/zapime-deploy/'):
                        wrong_probe.set()
                    self.send_error(404)
                return
            if host not in ('127.0.0.1', issuer_host):
                self.send_error(404)
                return
            if host == '127.0.0.1' and self.path in release_files and self.command == 'GET':
                self.send_response(200)
                self.send_header('Content-Length', str(len(release_files[self.path])))
                self.end_headers()
                self.wfile.write(release_files[self.path])
                return
            if host == issuer_host and oidc_port:
                target = f'http://127.0.0.1:{oidc_port}'
            elif self.path.startswith(('/console/', '/.well-known/zapime-deploy/', '/v1/')) or self.path in ('/healthz','/.well-known/assetlinks.json'):
                if not connected.is_set():
                    self.send_error(502)
                    return
                target = f'http://127.0.0.1:{host_port}'
            else:
                self.send_error(404)
                return
            length = int(self.headers.get('Content-Length', '0'))
            if length < 0 or length > 65536:
                self.send_error(413)
                return
            data = self.rfile.read(length) if self.command == 'POST' else None
            headers = {name: value for name, value in self.headers.items()
                       if name.lower() not in ('connection', 'transfer-encoding', 'content-length')}
            headers.update({'X-Forwarded-Proto': 'https', 'X-Forwarded-Host': host})
            request = urllib.request.Request(target + self.path, data=data, headers=headers, method=self.command)
            try:
                response = upstream.open(request, timeout=15)
            except urllib.error.HTTPError as failure:
                response = failure
            except OSError:
                self.send_error(502)
                return
            with response:
                body = response.read(256 * 1024 + 1)
                assert len(body) <= 256 * 1024
                self.send_response(response.status)
                for name, value in response.headers.items():
                    if name.lower() not in ('connection', 'transfer-encoding', 'content-length'):
                        self.send_header(name, value)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        do_GET = do_POST = handle_request

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    servers, workers = [], []
    try:
        for bind_address in ('127.0.0.1', '127.0.0.2', gateway):
            server = ThreadingHTTPServer((bind_address, 443), Handler)
            try:
                server.socket = context.wrap_socket(server.socket, server_side=True)
                worker = threading.Thread(target=server.serve_forever, daemon=True)
                worker.start()
            except BaseException:
                server.server_close()
                raise
            servers.append(server)
            workers.append(worker)
        yield connected, wrong_probe
    finally:
        for server in servers:
            server.shutdown()
        for worker in workers:
            worker.join(timeout=5)
        for server in servers:
            server.server_close()


@contextmanager
def private_dns(install, hostname):
    require_ci(install)
    assert re.fullmatch(r'[a-z0-9-]+\.example\.test', hostname)
    hosts = Path('/etc/hosts')
    original = hosts.read_bytes()
    for line in original.decode().splitlines():
        assert hostname not in line.split('#', 1)[0].split()[1:]
    marker = b'\n127.0.0.1 ' + hostname.encode() + b' # zapime-isolated-wizard-fixture\n'
    with hosts.open('ab') as target:
        target.write(marker)
    try:
        yield
    finally:
        current = hosts.read_bytes()
        assert current.count(marker) == 1, 'dedicated test DNS cleanup cannot be verified'
        hosts.write_bytes(current.replace(marker, b'', 1))


DOCKER_SHIM = r'''#!/usr/bin/env python3
import json,os,pathlib,sys
settings=json.loads(pathlib.Path(__file__).with_name('settings.json').read_text())
if sys.platform!='linux' or os.environ.get('GITHUB_ACTIONS')!='true' or os.geteuid()!=0:
 raise SystemExit('isolated test Docker adapter requires root GitHub runner')
arguments=sys.argv[1:]
if arguments and arguments[0]=='compose' and '-f' in arguments:
 position=arguments.index('-f')+2
 arguments[position:position]=['-f',settings['override']]
os.execv(settings['docker'],[settings['docker'],*arguments])
'''


def verify_source_archive(root):
    import tarfile
    inputs = 'LICENSE services/sync deploy/bootstrap.sh deploy/release.sh deploy/manage.sh deploy/oidc_setup.py deploy/preflight.py deploy/upgrade.sh deploy/console_setup.py scripts/android_account_login_config.py'.split()
    tree = subprocess.check_output(['git', 'ls-tree', '-r', 'HEAD', '--', *inputs], cwd=root)
    expected = {line.split('\t')[1]: line.split()[2] for line in tree.decode().splitlines()}
    with tarfile.open(root / 'deploy/server-source.tar.gz', 'r:gz') as package:
        for item in package:
            if item.isdir():
                continue
            assert item.isfile() and item.name in expected
            data = package.extractfile(item).read()
            blob = subprocess.check_output(['git', 'hash-object', '--stdin'], cwd=root, input=data)
            assert blob.decode().strip() == expected.pop(item.name), item.name
    assert not expected, 'refresh the server source archive and its installer digest'


def download_failures(shim, env):
    # Only the first, isolated wizard scenario receives this PATH. Keep all
    # successful transfers real and inject failures only at the network calls.
    for name in ('git', 'curl'):
        path = shim / name
        path.write_text("""#!/usr/bin/env bash
set -eu
mode=$DOWNLOAD_CASE
if [[ ${0##*/} == git ]]; then
    if [[ " $* " == *" fetch "* ]]; then
        [[ " $* " == *" --filter=blob:none "* && " $* " == *" http.version=HTTP/1.1 "* ]]
        echo fetch >> "$TRACE"
        if [[ $mode == dumb || $mode == corrupt ]]; then
            echo 'fatal: dumb http transport does not support shallow capabilities' >&2
            exit 128
        fi
        if [[ $mode == exhausted || ! -f $TRACE.first ]]; then
            touch "$TRACE.first"
            echo 'error: RPC failed; curl 18' >&2
            exit 128
        fi
    fi
    exec "$REAL_GIT" "$@"
fi
if [[ " $* " == *"/deploy/server-source.tar.gz "* ]]; then
    if [[ $mode == cn && " $* " == *" https://gh-proxy.com/https://raw.githubusercontent.com/"* ]]; then
        echo proxy >> "$TRACE"
        exit 22
    fi
    echo archive >> "$TRACE"
    if [[ $mode == cn ]]; then exec "$REAL_CURL" "$@"; fi
    if [[ $mode == exhausted ]]; then exit 18; fi
    if [[ $mode == corrupt ]]; then echo damaged > "${!#}"; exit 0; fi
    if [[ ! -f $TRACE.partial ]]; then touch "$TRACE.partial"; exit 18; fi
fi
exec "$REAL_CURL" "$@"
""")
        path.chmod(0o700)
    return dict(env, REAL_GIT=shutil.which('git'), REAL_CURL=shutil.which('curl'))


def _exercise(root, install, parent_work, env, command, cleanup, external, delivery=None):
    require_ci(install)
    assert not install.exists() and not Path('/usr/local/bin/zapime').exists()
    from sync_service_smoke import oidc_restore_probe
    work = parent_work / ('wizard-signed' if delivery is not None else 'wizard-external' if external else 'wizard-builtin')
    work.mkdir(mode=0o700)
    origin = 'https://127.0.0.1'
    issuer_host = 'unused.example.test'
    if external:
        oidc = oidc_restore_probe('prepare', work, transport='loopback-https')
        issuer_host = urllib.parse.urlsplit(oidc['issuer']).hostname
        selected = dict(oidc, origin=origin)
        selected_file = work / 'selected.json'
        selected_file.write_text(json.dumps(selected))
        oidc_folder = work / 'provider'
        oidc_folder.mkdir()
        for name in ('package.json', 'package-lock.json', 'issuer.mjs', 'install-wizard-issuer.mjs'):
            shutil.copy2(root / 'scripts/fixtures/a3-oidc' / name, oidc_folder / name)
        subprocess.run(['npm', 'ci', '--prefix', str(oidc_folder), '--ignore-scripts', '--no-audit', '--no-fund'],
                       check=True, stdout=subprocess.DEVNULL)
    cert, key, ca_bundle = [work / name for name in ('proxy-cert.pem', 'proxy-key.pem', 'test-ca-bundle.pem')]
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                    '-subj', '/CN=ZapIME isolated wizard', '-addext',
                    f'subjectAltName=IP:127.0.0.1,IP:127.0.0.2,DNS:{issuer_host}',
                    '-keyout', str(key), '-out', str(cert)], check=True, capture_output=True)
    system_ca = ssl.get_default_verify_paths().cafile
    assert system_ca and Path(system_ca).is_file()
    ca_bundle.write_bytes(Path(system_ca).read_bytes() + b'\n' + cert.read_bytes())
    command('docker', 'network', 'create', '--label', 'com.docker.compose.project=zapime',
            '--label', 'com.docker.compose.network=default', 'zapime_default')
    network = json.loads(command('docker', 'network', 'inspect', 'zapime_default', capture=True))[0]
    gateways = [item['Gateway'] for item in network['IPAM']['Config'] if item.get('Gateway')]
    assert len(gateways) == 1
    gateway = gateways[0]
    override = work / 'compose-fixture.json'
    override.write_text(json.dumps({'services': {'sync': {
        'environment': {'SSL_CERT_FILE': '/run/zapime-isolated-test-ca.pem'},
        'extra_hosts': [f'{issuer_host}:{gateway}'],
        'volumes': [{'type': 'bind', 'source': str(cert), 'target': '/run/zapime-isolated-test-ca.pem',
                     'read_only': True, 'bind': {'create_host_path': False}}],
    }}}))
    shim = work / 'bin'
    shim.mkdir()
    (shim / 'settings.json').write_text(json.dumps({'docker': shutil.which('docker'), 'override': str(override)}))
    (shim / 'docker').write_text(DOCKER_SHIM)
    (shim / 'docker').chmod(0o700)
    test_env = dict(env, PATH=str(shim) + os.pathsep + env.get('PATH', os.defpath),
                    SSL_CERT_FILE=str(ca_bundle), CURL_CA_BUNDLE=str(ca_bundle),
                    NO_PROXY='127.0.0.1,127.0.0.2,' + issuer_host, no_proxy='127.0.0.1,127.0.0.2,' + issuer_host)
    checkout = os.environ['GITHUB_SHA']
    assert re.fullmatch(r'[0-9a-f]{40}', checkout)
    source = checkout
    # rev-list hides parents at a shallow boundary. Read the actual commit
    # header, then fetch only the public PR parent needed for the tree proof.
    commit_header = subprocess.check_output(['git', 'cat-file', '-p', checkout], cwd=root).split(b'\n\n', 1)[0]
    parents = re.findall(rb'^parent ([0-9a-f]{40})$', commit_header, re.MULTILINE)
    trees = re.findall(rb'^tree ([0-9a-f]{40})$', commit_header, re.MULTILINE)
    assert len(trees) == 1
    if len(parents) == 2:
        candidate = parents[1].decode('ascii')
        command('git', 'fetch', '--no-tags', '--depth=1', '--recurse-submodules=no', 'origin', candidate, capture=True)
        parent_header = subprocess.check_output(['git', 'cat-file', '-p', candidate], cwd=root).split(b'\n\n', 1)[0]
        parent_trees = re.findall(rb'^tree ([0-9a-f]{40})$', parent_header, re.MULTILINE)
        assert len(parent_trees) == 1
        checkout_tree, head_tree = trees[0], parent_trees[0]
        if checkout_tree == head_tree:
            source = candidate
    installer_blob = subprocess.check_output(['git', 'show', source + ':deploy/install.sh'], cwd=root)
    assert 0 < len(installer_blob) <= 256 * 1024
    bootstrap_sha = sha256(installer_blob).hexdigest()
    invocation = ['bash', '-c',
        'set -e; t=$(mktemp); trap \'rm -f "$t"\' EXIT; '
        'curl -fsSL --proto =https --proto-redir =https '
        '"https://raw.githubusercontent.com/ForceMind/ZapIME/$1/deploy/install.sh" -o "$t"; '
        'printf "%s  %s\\n" "$2" "$t" | sha256sum -c - >/dev/null; '
        'bash "$t" --wizard --ref "$1" "${@:3}"', 'zapime-ci-wizard', source, bootstrap_sha]
    if external:
        invocation.extend(('--external-oidc', '--android-signer', APK_SIGNER))
    one_line = shlex.join(invocation)
    if delivery is not None:
        with ZipFile(delivery / 'runtime/zapime-runtime.zip') as package:
            manifest = json.loads(package.read('manifest.json'))
        assert manifest['source'] == checkout and not external
        source = checkout
        one_line = 'cd -- ' + shlex.quote(str(delivery)) + ' && ' + (delivery / 'INSTALL.txt').read_text()
    admin_prompts = [('开放用户注册？[y/N]：', 'y')]
    if external:
        admin_prompts.extend([
        ('OIDC 签发方 HTTPS 地址：', oidc['issuer']),
        ('OIDC 授权端点 HTTPS 地址：', oidc['issuer'] + '/auth'),
        ('OIDC 令牌端点 HTTPS 地址：', oidc['issuer'] + '/token'),
        ('OIDC 资源或受众 HTTPS 地址：', oidc['audience']),
        ('OIDC 客户端 ID：', oidc['client_id']),
        ('公开 JWKS HTTPS 地址：', oidc['issuer'] + '/jwks'),
        ('已核验管理员 subject：', oidc['subject']),
        ('OIDC 客户端密钥（公开 PKCE 客户端直接回车）：', ''),
        ('配置密码重置适配器？[y/N]：', ''),
        ])
    provider = None
    try:
        provider_port = None
        if external:
            provider = subprocess.Popen(['node', str(oidc_folder / 'install-wizard-issuer.mjs'), str(work), str(selected_file)],
                                        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            deadline = time.monotonic() + 20
            while not (work / 'provider-status.json').exists():
                assert provider.poll() is None and time.monotonic() < deadline, 'synthetic provider startup failed'
                time.sleep(0.05)
            provider_port = json.loads((work / 'provider-status.json').read_text())['port']
        with (private_dns(install, issuer_host) if external else nullcontext()), proxy(
                cert, key, issuer_host, provider_port, {}, gateway, pending=True) as (connected, wrong_probe):
            opened = []
            saved_bootstrap = None
            installing = install/'deployment-state/installing'
            direct = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
            secure_direct = urllib.request.build_opener(urllib.request.ProxyHandler({}),
                urllib.request.HTTPSHandler(context=ssl.create_default_context(cafile=str(cert))), NoRedirect())

            def query(sql):
                compose_file = install / 'current/services/sync/compose.yml'
                if not compose_file.is_file():
                    candidates = list(install.glob('releases/*/services/sync/compose.yml'))
                    assert len(candidates) == 1
                    compose_file = candidates[0]
                return command('docker', 'compose', '--env-file', str(install / 'config.env'), '-f',
                    str(compose_file), 'exec', '-T', 'db', 'psql', '-U', 'zapime',
                    '-Atc', sql, capture=True).strip()

            def frozen_state(markers, quitting=False):
                nonlocal saved_bootstrap
                assert {'storage-ready', 'local-ready', 'local-address'} <= markers
                assert not {'https', 'admin-page', 'admin-session'} & markers
                values = read_local_config(install)
                assert values['ZAPIME_HOST'] == '' and values['ZAPIME_HTTPS_MODE'] == 'existing'
                assert not values.get('ZAPIME_CONSOLE_ORIGIN') and not (install/'builtin/admin.json').exists()
                assert installing.is_file() and not (install/'deployment-state/frozen').exists()
                assert query('SELECT count(*) FROM zapime_local_accounts') == '0'
                volume = command('docker', 'volume', 'inspect', '--format',
                                 '{{.CreatedAt}}', 'zapime_zapime-db', capture=True).strip()
                identity = (values['ZAPIME_INSTALLATION_ID'], values['POSTGRES_PASSWORD'], volume)
                if saved_bootstrap is None:
                    saved_bootstrap = identity
                else:
                    assert identity == saved_bootstrap, 'resume changed initial database identity'
                origin_local = 'http://127.0.0.1:8787'
                status, _, body = browser_request(direct, origin_local+'/healthz')
                assert status == 200 and json.loads(body)['protocol'] == 1 and json.loads(body)['status'] == 'ready'
                path = '/.well-known/zapime-deploy/' + values['ZAPIME_INSTALLATION_ID']
                assert browser_request(direct, origin_local+path)[0] == 204
                assert browser_request(secure_direct, origin+path)[0] == 502
                assert browser_request(secure_direct, 'https://127.0.0.2/healthz')[0] == 200
                if quitting:
                    return 'q'
                connected.set()
                assert browser_request(secure_direct, origin+path)[0] == 204
                for target in (origin_local, origin):
                    opener = direct if target == origin_local else secure_direct
                    for route, body in (('/console/', None), ('/v1/changes?after=0', None),
                        ('/console/api/local/native-login', b'{"username":"synthetic-admin","password":"test"}')):
                        status, _, result = browser_request(opener, target+route, body,
                                                            {'Content-Type': 'application/json', 'Origin': origin})
                        assert status == 503 and json.loads(result) == {'error': 'maintenance'}
                return ''

            def retry_domain(markers):
                assert 'domain-rejected' in markers and wrong_probe.is_set()
                assert 'https' not in markers and 'admin-page' not in markers
                values = read_local_config(install)
                assert values['ZAPIME_HOST'] == '' and installing.is_file()
                assert query('SELECT count(*) FROM zapime_local_accounts') == '0'
                return '127.0.0.1'

            def registration_after_domain(markers):
                assert 'https' in markers and installing.is_file()
                assert read_local_config(install)['ZAPIME_HOST'] == '127.0.0.1'
                assert query('SELECT count(*) FROM zapime_local_accounts') == '0'
                return 'y'

            def connection_prompts(tunnel_answer):
                config = install / 'config.env'
                saved = config.exists() and b'ZAPIME_HOST_PORT=' in config.read_bytes()
                return ([] if saved else [('服务端口（回车接受推荐，输入 q 退出）：', '')]) + [
                    ('HTTPS 接入方式 [tunnel/caddy]（默认 tunnel）：', ''),
                    ('隧道配置完成后按回车继续（输入 q 退出）：', tunnel_answer),
                ]

            if not external and delivery is None:
                # Exercise interruption on the exact raw entry. The next
                # invocation must resume this protected database and service.
                verify_source_archive(root)
                injected = download_failures(shim, test_env)
                def interrupted_download(mode, expected_exit, prompts, events):
                    trace = work / ('trace-' + mode)
                    invocation = one_line + (' --cn' if mode == 'cn' else '')
                    result = run_pty(invocation, dict(injected, DOWNLOAD_CASE=mode, TRACE=str(trace)),
                                     prompts, lambda: None, expected_exit=expected_exit,
                                     hidden_values=(LOCAL_PASSWORD,))
                    assert trace.read_text().splitlines() == events
                    assert not list((install/'releases').glob('incoming.*'))
                    assert installing.is_file() and not (install/'current').exists()
                    return result
                interrupted_download('exhausted', 1, [], ['fetch'] * 3 + ['archive'] * 3)
                initial_config = (install/'config.env').read_bytes()
                interrupted_download('corrupt', 1, [], ['fetch', 'archive'])
                assert (install/'config.env').read_bytes() == initial_config
                assert not list((install/'releases').iterdir())
                interrupted = interrupted_download('dumb', 2,
                    connection_prompts(lambda markers: frozen_state(markers, quitting=True)),
                    ['fetch', 'archive', 'archive'])
                initial_config += b'ZAPIME_HOST_PORT=8787\n'
                assert (install/'config.env').read_bytes() == initial_config
                assert (install/'releases'/source/'source-revision').read_text().strip() == source
                interrupted_download('cn', 2,
                    connection_prompts(lambda markers: frozen_state(markers, quitting=True)),
                    ['proxy', 'proxy', 'archive'])
                assert (install/'config.env').read_bytes() == initial_config
                print('PASS --cn skips Git, retries proxy, verifies direct archive and preserves identity', flush=True)
                # The following real checkout succeeds on retry. The installed
                # fallback directory remains immutable for the same source ID.
                retry_trace = work/'trace-retry'
                test_env = dict(injected, DOWNLOAD_CASE='retry', TRACE=str(retry_trace))
                print('PASS wizard fallback: bounded retries, corrupted archive rejected, dumb HTTP and partial transfer recovered', flush=True)
                assert interrupted == {0, 1, 2} and installing.is_file()
                assert browser_request(direct, 'http://127.0.0.1:8787/console/')[0] == 503
                print('PASS wizard interrupted after local port, existing protected database and service retained', flush=True)
            prompts = connection_prompts(frozen_state) + [
                ('请输入 HTTPS 访问域名（仅主机名）：', '127.0.0.2'),
                ('请输入 HTTPS 访问域名（仅主机名）：', retry_domain),
            ] + [('开放用户注册？[y/N]：', registration_after_domain)] + admin_prompts[1:]
            initial_passwords = []

            def ready(credentials):
                assert not installing.exists() and not (install/'deployment-state/frozen').exists()
                local = query('SELECT bootstrap_account FROM zapime_local_settings WHERE id=1')
                assert re.fullmatch(r'[0-9a-f-]{36}', local)
                accounts = {local}
                initial_passwords.append(credentials[1].encode('ascii'))
                assert query('SELECT count(*) FROM zapime_console_sessions') == '0'
                complete_generated_admin(cert, origin, credentials)
                assert query('SELECT bootstrap_account FROM zapime_local_settings WHERE id=1') == local
                if external:
                    binding = json.loads((install / 'oidc/binding.json').read_text())
                    assert binding['account'] != local
                    accounts.add(binding['account'])
                    opened.append(admin_login(cert, oidc['issuer'], origin, binding['account'], accounts))
                else:
                    assert not (install / 'oidc/binding.json').exists()
                opened.append(local_admin_login(cert, origin, local, accounts, external))
                status, _, body = browser_request(browser(cert), origin+'/.well-known/assetlinks.json')
                if external:
                    links = json.loads(body)
                    fingerprint = ':'.join(APK_SIGNER[i:i+2].upper() for i in range(0,64,2))
                    assert status == 200 and len(links) == 1 and links[0]['target']['package_name'] == 'org.zapime.android'
                    assert links[0]['target']['sha256_cert_fingerprints'] == [fingerprint]
                else:
                    assert status in (401, 404) and not (install/'public-app-link.verified').exists()
            observed = run_pty(one_line, test_env, prompts, ready, hidden_values=(LOCAL_PASSWORD,),
                               expect_generated=True)
            assert all(index in observed for index in range(len(prompts)))
            assert opened and not installing.exists()
            final_values = read_local_config(install)
            assert final_values['ZAPIME_HOST'] == '127.0.0.1'
            assert (final_values['ZAPIME_INSTALLATION_ID'], final_values['POSTGRES_PASSWORD']) == saved_bootstrap[:2]
            preserved = [install / name for name in ('config.env', 'builtin/android.json', 'builtin/windows.json', 'builtin/admin.json',
                                                    'console-key.json', 'external-login.choice')]
            if external:
                preserved += [install / name for name in ('oidc/binding.json', 'oidc/android.json')]
            assert json.loads((install/'external-login.choice').read_text()) == {'enabled': external}
            assert json.loads((install/'builtin/android.json').read_text())['authorization'] == origin+'/console/auth/authorize'
            assert json.loads((install/'builtin/windows.json').read_text())['token_endpoint'] == origin+'/console/auth/token'
            # The actual key filenames are taken from the generated protected
            # configuration below, never guessed or copied into the transcript.
            receipt = json.loads((install / 'console-key.json').read_text())
            secret_dir = Path(receipt['source'])
            assert secret_dir == install / 'console-secrets'
            preserved += sorted(path for path in secret_dir.iterdir() if path.is_file())
            assert len(preserved) >= 5
            master = secret_dir / Path(receipt['file']).name
            assert sha256(master.read_bytes()).hexdigest() == receipt['sha256']
            original = {str(path): sha256(path.read_bytes()).hexdigest() for path in preserved}
            assert all(LOCAL_PASSWORD.encode() not in path.read_bytes() for path in preserved)
            assert len(initial_passwords) == 1
            assert all(initial_passwords[0] not in path.read_bytes() for path in preserved)
            initial_passwords.clear()
            if delivery is not None:
                installed_source = json.loads((install/'current/manifest.json').read_text())['source']
            elif not external:
                assert retry_trace.read_text().splitlines() == ['fetch', 'fetch']
                installed_source = (install/'current/source-revision').read_text().strip()
                print('PASS wizard: interrupted partial fetch retried with protected state intact', flush=True)
            else:
                installed_source = command('git', '-C', str(install / 'current'), 'rev-parse', 'HEAD', capture=True).strip()
                assert command('git', '-C', str(install / 'current'), 'config', '--local',
                               'remote.origin.partialclonefilter', capture=True).strip() == 'blob:none'
            assert installed_source == source
            def database_identity():
                return query('SELECT (SELECT count(*) FROM zapime_accounts),'
                    '(SELECT count(*) FROM zapime_oidc_subjects),'
                    '(SELECT count(*) FROM zapime_console_sessions),'
                    '(SELECT count(*) FROM zapime_devices),'
                    '(SELECT count(*) FROM zapime_local_accounts),'
                    '(SELECT registration_enabled FROM zapime_local_settings WHERE id=1),'
                    '(SELECT oidc_enabled FROM zapime_local_settings WHERE id=1),'
                    "(SELECT md5(password_hash) FROM zapime_local_accounts WHERE username='synthetic-admin')")
            identities = database_identity()
            prefix = '2|2|2|2|1|t|t|' if external else '1|1|1|1|1|t|f|'
            assert identities.startswith(prefix) and re.fullmatch('[0-9a-f]{32}', identities[len(prefix):])
            assert query("SELECT count(*) FROM zapime_local_accounts WHERE password_hash LIKE '$argon2id$%' AND is_admin") == '1'
            repeated = run_pty(one_line, test_env, [], lambda: None)
            assert 'ready' in repeated and 'login' not in repeated
            assert all(sha256(Path(path).read_bytes()).hexdigest() == digest for path, digest in original.items())
            assert database_identity() == identities
            config_names = [line.split('=', 1)[0] for line in (install / 'config.env').read_text().splitlines() if '=' in line]
            assert len(config_names) == len(set(config_names))
            if external:
                status = json.loads((work / 'provider-status.json').read_text())
                assert not status['failed'] and all(status[name] >= 1 for name in ('authorization', 'login', 'consent', 'token'))
            print(f'PASS wizard source: {source}; installer SHA256 {bootstrap_sha}; checked-out source {checkout}', flush=True)
            if external:
                print('PASS wizard: optional external OAuth S256/code/token/callback/admin HTTP alongside independent local accounts', flush=True)
            elif delivery is not None:
                print('PASS signed package INSTALL.txt: default local PostgreSQL, local-password admin HTTPS, stable config/account/password on repeat, optional signer omitted', flush=True)
            else:
                print('PASS wizard: empty configuration, Chinese raw.githubusercontent.com digest-checked PTY, local-password admin HTTPS without configured OIDC, stable config/account/password on resume and repeat', flush=True)
            print('PASS wizard local-first: real service and protected routes before domain, wrong HTTPS instance rejected, administrator only after correct public route, PostgreSQL without R2 credentials', flush=True)
            print('SCOPE wizard fixture: isolated local CA and private Docker-gateway HTTPS; legacy S3 and signed upgrade are independently exercised by server_install_smoke.py', flush=True)
            if delivery is not None:
                staged = stage_local_restore(install, work, command, query, opened[-1], origin)
        if delivery is not None:
            restore_local_preview(install, work, delivery, command, cleanup, env, cert, key, ca_bundle, opened[-1], staged)
    finally:
        if provider:
            provider.terminate()
            try:
                provider.wait(timeout=5)
            except subprocess.TimeoutExpired:
                provider.kill()
                provider.wait(timeout=5)
        cleanup()


def exercise_one(root, install, parent_work, env, command, cleanup, external, delivery=None):
    require_ci(install)
    print('Wizard scenario: ' + ('signed-local' if delivery is not None else 'external' if external else 'builtin'), flush=True)
    inspect = ['docker', 'network', 'inspect', 'zapime_default']
    before = subprocess.run(inspect, env=env, capture_output=True)
    if before.returncode == 0:
        raise RuntimeError('wizard requires its own absent Compose network')
    failure = None
    try:
        return _exercise(root, install, parent_work, env, command, cleanup, external, delivery)
    except BaseException as problem:
        failure = problem
        raise
    finally:
        try:
            # Also cover errors before the installer creates a Compose file.
            # Only this invocation can own this formerly absent job network.
            cleanup()
            current = subprocess.run(inspect, env=env, capture_output=True)
            if current.returncode == 0:
                metadata, = json.loads(current.stdout)
                assert metadata['Labels'].get('com.docker.compose.project') == 'zapime'
                assert metadata['Labels'].get('com.docker.compose.network') == 'default'
                command('docker', 'network', 'disconnect', 'zapime_default', 'zapime-object-test', check=False)
                command('docker', 'network', 'rm', 'zapime_default')
                assert subprocess.run(inspect, env=env, capture_output=True).returncode != 0
        except Exception:
            if failure is None:
                raise
            failure.add_note('The isolated wizard resource cleanup also failed; original error retained.')


def exercise(root, install, parent_work, env, command, cleanup, delivery):
    exercise_one(root, install, parent_work, env, command, cleanup, external=False)
    exercise_one(root, install, parent_work, env, command, cleanup, external=True)
    exercise_one(root, install, parent_work, env, command, cleanup, external=False, delivery=delivery)
