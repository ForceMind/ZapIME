#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the signed release entry and installed updater in protected CI.

Only the public release transport is substituted. The runtime archive,
installer, Docker images, PostgreSQL, public route checks and account
operations are real. The test key and both releases are synthetic.
"""
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import secrets
import socket
import shlex
import shutil
import ssl
import subprocess
import urllib.request
import uuid

CURL_SHIM = r'''#!/usr/bin/python3
import json
import os
from pathlib import Path
import shutil
import sys

settings = json.loads(Path(os.environ['ZAPIME_RELEASE_FIXTURE']).read_text())
original = sys.argv[1:]
urls = [arg for arg in original if arg.startswith('https://')]
api = 'https://api.github.com/repos/ForceMind/ZapIME/releases?per_page=100'
base = 'https://github.com/ForceMind/ZapIME/releases/download/server-v'
proxy = 'https://gh-proxy.com/'
matching = [url for url in urls if url == api or url.startswith((base, proxy + base))]
if not matching:
    os.execv(settings['curl'], [settings['curl'], *original])
assert len(matching) == 1
url = matching[0]
output = Path(original[original.index('--output') + 1])
with Path(settings['trace']).open('a') as trace:
    if url == api:
        trace.write('api\n')
        if settings['mode'] == 'pending':
            sys.exit(22)
        # Include a non-server alpha and a draft higher version to ensure
        # candidate discovery picks only published server releases.
        published = [
            {'tag_name': 'server-v' + version, 'draft': False, 'prerelease': False}
            for version in settings['published']
        ]
        published.extend([
            {'tag_name': 'v0.1.0-alpha.1', 'draft': False, 'prerelease': True},
            {'tag_name': 'server-v0.1.0-server.999999999999999999.1',
             'draft': True, 'prerelease': False},
        ])
        output.write_text(json.dumps(published))
        sys.exit(0)
    line = 'proxy' if url.startswith(proxy) else 'direct'
    if line == 'proxy':
        url = url[len(proxy):]
    version, name = url[len(base):].split('/')
    assert version in settings['releases']
    assert name in ('release-public.pem', 'server.json', 'server.sig', settings['archive'])
    trace.write(f'{line} {version} {name}\n')
    if line == 'proxy' and settings['mode'] == 'fallback':
        sys.exit(22)
    source = Path(settings['releases'][version]) / name
    if name == 'server.json' and settings['mode'] == 'bad-manifest':
        output.write_bytes(source.read_bytes() + b'\n')
    elif name == settings['archive'] and settings['mode'] == 'bad-archive':
        # Preserve the advertised length. The hash must catch a change.
        shutil.copyfile(source, output)
        with output.open('r+b') as handle:
            first = handle.read(1)
            handle.seek(0)
            handle.write(bytes([first[0] ^ 1]))
    else:
        shutil.copyfile(source, output)
'''


def exercise(wizard, install, work, env, command, cleanup, architecture,
             version, next_version, releases, pin, images):
    wizard.require_ci(install)
    assert os.environ.get('RUNNER_ENVIRONMENT') == 'github-hosted'
    assert os.environ.get('ZAPIME_RELEASE_BUILD') == '1'
    assert not install.exists() and not Path('/usr/local/bin/zapime').exists()
    folder = work / 'public-fixture'
    folder.mkdir(mode=0o700)
    trace = folder / 'trace'
    config = folder / 'transport.json'
    shim = folder / 'bin'
    shim.mkdir(mode=0o700)
    curl = shim / 'curl'
    curl.write_text(CURL_SHIM)
    curl.chmod(0o700)
    real_curl = shutil.which('curl')
    assert real_curl is not None
    archive = f'zapime-server-{architecture}.tar.gz'
    filenames = ('release-public.pem', 'server.json', 'server.sig', archive)

    def transport(mode, published):
        trace.write_text('')
        config.write_text(json.dumps({
            'curl': real_curl, 'trace': str(trace), 'mode': mode,
            'releases': {name: str(path) for name, path in releases.items()},
            'archive': archive, 'published': published,
        }))

    initial = releases[version]
    command_line = shlex.join(['bash', str(initial / 'install.sh')])
    cert, key, ca_bundle = [folder / name for name in ('proxy-cert.pem', 'proxy-key.pem', 'test-ca-bundle.pem')]
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                    '-subj', '/CN=ZapIME release loopback', '-addext', 'subjectAltName=IP:127.0.0.1',
                    '-keyout', str(key), '-out', str(cert)], check=True, capture_output=True)
    system_ca = ssl.get_default_verify_paths().cafile
    assert system_ca and Path(system_ca).is_file()
    ca_bundle.write_bytes(Path(system_ca).read_bytes() + b'\n' + cert.read_bytes())
    test_env = dict(env, PATH=str(shim) + os.pathsep + env.get('PATH', os.defpath),
                    ZAPIME_RELEASE_FIXTURE=str(config), CURL_CA_BUNDLE=str(ca_bundle),
                    SSL_CERT_FILE=str(ca_bundle), NO_PROXY='127.0.0.1', no_proxy='127.0.0.1')

    def expected_downloads(label, selected_version):
        return [f'{label} {selected_version} {name}' for name in filenames]

    def run_entry(prompts, ready=lambda: None, expected_exit=0, host_port=8787,
                  expect_generated=False):
        return wizard.run_pty(command_line, test_env, prompts, ready, expected_exit=expected_exit,
                              hidden_values=(wizard.LOCAL_PASSWORD,), host_port=host_port,
                              expect_generated=expect_generated)

    def update(check=True):
        # The runner is already root. This is the installed executable used
        # by sudo zapime update, with the curl transport substitution retained.
        return subprocess.run(['/usr/local/bin/zapime', 'update'], env=test_env, check=check,
                              timeout=600, stdin=subprocess.DEVNULL)

    def actual_release(selected_version):
        directories = [
            path.parent for path in (install / 'releases').glob('*/manifest.json')
            if json.loads(path.read_text())['version'] == selected_version
        ]
        assert len(directories) == 1
        return directories[0]

    def query(sql):
        compose = actual_release(version) / 'services/sync/compose.yml'
        return command('docker', 'compose', '--env-file', str(install / 'config.env'), '-f', str(compose),
                       'exec', '-T', 'db', 'psql', '-U', 'zapime', '-Atc', sql, capture=True).strip()

    @contextmanager
    def fixture_network():
        inspect = ['docker', 'network', 'inspect', 'zapime_default']
        assert subprocess.run(inspect, env=env, capture_output=True).returncode != 0
        command('docker', 'network', 'create', '--label', 'com.docker.compose.project=zapime',
                '--label', 'com.docker.compose.network=default', 'zapime_default')
        metadata, = json.loads(command(*inspect, capture=True))
        gateways = [item['Gateway'] for item in metadata['IPAM']['Config'] if item.get('Gateway')]
        assert len(gateways) == 1
        try:
            yield gateways[0]
        finally:
            cleanup()
            result = subprocess.run(inspect, env=env, capture_output=True)
            if result.returncode == 0:
                current, = json.loads(result.stdout)
                assert current['Id'] == metadata['Id'] and not current['Containers']
                command('docker', 'network', 'rm', 'zapime_default')
            assert subprocess.run(inspect, env=env, capture_output=True).returncode != 0

    origin = 'https://127.0.0.1'
    opener = wizard.browser(cert)

    def stopped_before_domain(markers):
        assert {'storage-ready', 'local-ready', 'local-address'} <= markers
        assert (install / 'deployment-state/installing').is_file()
        assert not (install / 'current').exists()
        assert wizard.read_local_config(install)['ZAPIME_HOST'] == ''
        assert query('SELECT count(*) FROM zapime_local_accounts') == '0'
        return 'q'

    def select_tunnel(answer):
        return [
            ('HTTPS 接入方式 [tunnel/caddy]（默认 tunnel）：', ''),
            ('隧道配置完成后按回车继续（输入 q 退出）：', answer),
        ]

    def assert_runtime():
        assert (install / 'release-trust.sha256').read_text().strip() == pin
        for role, image in images.items():
            actual = command('docker', 'image', 'inspect', '--format', '{{.Id}}', image['reference'], capture=True)
            assert actual.strip() == image['id'], role
        assert (actual_release(version) / 'deploy/release.sh').is_file()
        assert not (actual_release(version) / '.git').exists()
        assert not (actual_release(version) / 'services/sync/go.mod').exists()

    # Wrong outer signature and valid signature with a changed archive must
    # both fail before touching the host installation.
    transport('bad-manifest', [version])
    run_entry([], expected_exit=1)
    assert trace.read_text().splitlines() == expected_downloads('proxy', version)[:3]
    assert not install.exists()
    transport('bad-archive', [version])
    run_entry([], expected_exit=1)
    assert trace.read_text().splitlines() == expected_downloads('proxy', version)
    assert not install.exists() and not Path('/usr/local/bin/zapime').exists()

    # First invocation from a fresh system really loads packaged images and
    # reaches the tunnel handoff. The user may quit before entering a domain.
    transport('ok', [version])
    prompt = '服务端口（回车接受推荐，输入 q 退出）：'

    def check_mapping(port):
        assert wizard.read_local_config(install)['ZAPIME_HOST_PORT'] == str(port)
        mapped = command('docker', 'port', 'zapime-sync-1', '8787/tcp', capture=True)
        assert mapped.strip() == f'127.0.0.1:{port}'

    with socket.socket() as occupied, fixture_network() as gateway, wizard.proxy(
            cert, key, 'unused.example.test', None, {}, gateway, pending=True, host_port=8788):
        occupied.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        occupied.bind(('127.0.0.1', 8787))
        occupied.listen()
        quit_result = run_entry([(prompt, '')] + select_tunnel(stopped_before_domain),
                                expected_exit=2, host_port=8788)
        assert quit_result == {0, 1, 2}
        check_mapping(8788)
        print('PASS busy 8787: Enter selects 8788 with protected loopback mapping', flush=True)
        assert trace.read_text().splitlines() == expected_downloads('proxy', version)
        assert_runtime()
    assert not install.exists()

    # Simulate the persisted state of the old source installer that failed
    # before its first Docker build completed. Keep the protected SQL secret
    # and installation ID, then finish the public signed release.
    with socket.socket() as occupied, fixture_network() as gateway:
        occupied.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        occupied.bind(('0.0.0.0', 8787))
        occupied.listen()
        install.mkdir(mode=0o700)
        (install / 'installation-v1').write_text('zapime-installer-v1\n')
        (install / 'deployment-state').mkdir(mode=0o755)
        (install / 'deployment-state/installing').touch(mode=0o644)
        old_path = install / 'releases' / ('0' * 40)
        old_path.mkdir(parents=True, mode=0o700)
        (old_path / 'source-revision').write_text('synthetic-old-source\n')
        state = install / 'config.env'
        values = {'ZAPIME_INSTALLATION_ID': secrets.token_hex(16), 'POSTGRES_PASSWORD': secrets.token_hex(32),
                  'ZAPIME_HOST': '', 'ZAPIME_OBJECT_BACKEND': 'postgres', 'ZAPIME_HTTPS_MODE': 'existing',
                  'ZAPIME_DEPLOYMENT_STATE': str(install / 'deployment-state')}
        state.write_text(''.join(f'{name}={value}\n' for name, value in values.items()))
        state.chmod(0o600)
        with wizard.proxy(cert, key, 'unused.example.test', None, {}, gateway, pending=True, host_port=18787) as (connected, _):
            sessions = []

            def resume_tunnel(markers):
                assert {'storage-ready', 'local-ready', 'local-address'} <= markers
                assert query('SELECT count(*) FROM zapime_local_accounts') == '0'
                current = wizard.read_local_config(install)
                assert all(current[name] == value for name, value in values.items())
                assert not connected.is_set()
                assert (install / 'deployment-state/installing').is_file()
                path = '/.well-known/zapime-deploy/' + values['ZAPIME_INSTALLATION_ID']
                assert wizard.browser_request(opener, origin + path)[0] == 502
                connected.set()
                assert wizard.browser_request(opener, origin + path)[0] == 204
                assert wizard.browser_request(opener, origin + '/console/')[0] == 503
                return ''

            def ready(credentials):
                assert not (install / 'deployment-state/installing').exists()
                account = query('SELECT bootstrap_account FROM zapime_local_settings WHERE id=1')
                assert re.fullmatch(r'[0-9a-f-]{36}', account)
                assert query('SELECT count(*) FROM zapime_console_sessions') == '0'
                wizard.complete_generated_admin(cert, origin, credentials)
                assert query('SELECT bootstrap_account FROM zapime_local_settings WHERE id=1') == account
                sessions.append(wizard.local_admin_login(cert, origin, account, {account}, False))

            def stop_after_domain(markers):
                assert 'https' in markers and 'local-admin' not in markers
                assert query('SELECT count(*) FROM zapime_local_accounts') == '0'
                assert wizard.read_local_config(install)['ZAPIME_HOST'] == '127.0.0.1'
                return 'q'

            transport('fallback', [version])
            prompts = [(prompt, v) for v in ('0', '65536', '8787', '18787')]
            prompts += select_tunnel(resume_tunnel) + [
                ('请输入 HTTPS 访问域名（仅主机名）：', '127.0.0.1'),
                ('开放用户注册？[y/N]：', stop_after_domain),
            ]
            stopped = run_entry(prompts, expected_exit=2, host_port=18787)
            assert stopped == set(range(len(prompts)))
            assert trace.read_text().splitlines() == [
                f'{label} {version} {name}' for name in filenames for label in ('proxy', 'proxy', 'direct')
            ]
            assert (install / 'deployment-state/installing').is_file()
            assert not (install / 'current').exists()
            assert not (install / 'builtin/admin.json').exists()
            assert query('SELECT count(*) FROM zapime_local_accounts') == '0'
            prior_config = wizard.read_local_config(install)
            prior_key = sha256((install / 'console-secrets/master.key').read_bytes()).hexdigest()
            prior_volume = command('docker', 'volume', 'inspect', '--format',
                                   '{{.CreatedAt}}', 'zapime_zapime-db', capture=True).strip()
            check_mapping(18787)

            # The domain has already been verified. Restart at registration;
            # preserve the exact protected identity and existing database.
            transport('ok', [version])
            observed = run_entry([('开放用户注册？[y/N]：', 'y')], ready,
                                 host_port=18787, expect_generated=True)
            check_mapping(18787)
            assert 'ready' in observed and sessions
            assert trace.read_text().splitlines() == expected_downloads('proxy', version)
            assert sha256((install / 'console-secrets/master.key').read_bytes()).hexdigest() == prior_key
            assert command('docker', 'volume', 'inspect', '--format', '{{.CreatedAt}}',
                           'zapime_zapime-db', capture=True).strip() == prior_volume
            current = wizard.read_local_config(install)
            assert all(current[name] == prior_config[name] for name in
                       ('ZAPIME_INSTALLATION_ID', 'POSTGRES_PASSWORD', 'ZAPIME_HOST',
                        'ZAPIME_HOST_PORT', 'ZAPIME_HTTPS_MODE', 'ZAPIME_CONSOLE_ORIGIN'))
            assert current['POSTGRES_PASSWORD'] == values['POSTGRES_PASSWORD']
            assert current['ZAPIME_INSTALLATION_ID'] == values['ZAPIME_INSTALLATION_ID']
            assert (old_path / 'source-revision').read_text() == 'synthetic-old-source\n'
            assert (install / 'current').resolve() == actual_release(version)
            assert_runtime()
            print('PASS signed first-admin resume: verified domain, port, database and protected key retained; generated credentials changed through HTTPS without terminal confirmation', flush=True)
            print('PASS official release entry: verified proxy, rejects changed manifest and archive, empty host, existing unsigned installation state resumed using direct fallback', flush=True)

            session = sessions[0]
            status, _, body = wizard.browser_request(session, origin + '/console/api/session')
            actor = json.loads(body)
            assert status == 200 and actor['admin'] is True
            headers = {'Origin': origin, 'Content-Type': 'application/json',
                       'X-Console-Account-ID': actor['account_id'], 'X-CSRF-Token': actor['csrf_token']}
            status, _, _ = wizard.browser_request(session, origin + '/console/api/material/enable',
                                                  json.dumps({'consent': True}).encode(), headers)
            assert status == 200
            record = {'record_id': str(uuid.uuid4()), 'operation_id': str(uuid.uuid4()), 'base_revision': 0,
                      'content': {'type': 'dictionary', 'scheme': 'pinyin', 'code': 'gengxin',
                                  'text': '合成远程包升级词条', 'weight': 1}}
            status, _, body = wizard.browser_request(session, origin + '/console/api/records',
                                                      json.dumps(record).encode(), headers)
            assert status == 200 and json.loads(body)['server_revision'] == 1
            assert query("SELECT count(*) FROM zapime_operations WHERE change::text LIKE '%合成远程包升级词条%'") == '0'
            original = (install / 'current').resolve()
            original_config = state.read_bytes()
            original_key = sha256((install / 'console-secrets/master.key').read_bytes()).hexdigest()
            backups = set((install / 'backups').iterdir())

            transport('ok', [version])
            update()
            assert trace.read_text().splitlines() == ['api']
            assert original == (install / 'current').resolve()
            assert set((install / 'backups').iterdir()) == backups

            transport('ok', [version, next_version])
            connected.clear()
            failure = update(check=False)
            assert failure.returncode != 0
            assert trace.read_text().splitlines() == ['api', *expected_downloads('proxy', next_version)]
            pending = install / 'upgrade.pending'
            frozen = install / 'deployment-state/frozen'
            assert pending.is_file() and frozen.is_file()
            assert original == (install / 'current').resolve()
            journal = pending.read_text().splitlines()
            assert journal[3] == 'backup_complete'
            assert Path(journal[2]).is_file() and Path(journal[2] + '.objects.tar').is_file()
            assert wizard.browser_request(urllib.request.build_opener(
                urllib.request.ProxyHandler({}), wizard.NoRedirect()),
                'http://127.0.0.1:18787/v1/changes')[0] == 503

            # The second invocation continues even if the release API is
            # temporarily offline. The pending manifest fixes the target.
            transport('pending', [version])
            connected.set()
            update()
            assert trace.read_text().splitlines() == expected_downloads('proxy', next_version)
            assert (install / 'current').resolve() == actual_release(next_version)
            assert not pending.exists() and not frozen.exists()
            assert (install / 'upgrade.last').read_text().splitlines()[2] == journal[2]
            assert state.read_bytes() == original_config
            check_mapping(18787)
            status_output = command('/usr/local/bin/zapime', 'status', capture=True)
            assert 'http://127.0.0.1:18787' in status_output
            assert occupied.getsockopt(socket.SOL_SOCKET, socket.SO_ACCEPTCONN)
            print('PASS invalid/busy ports rejected, manual 18787 preserved through signed upgrade and recovery', flush=True)
            assert sha256((install / 'console-secrets/master.key').read_bytes()).hexdigest() == original_key
            status, _, body = wizard.browser_request(session, origin + '/console/api/records?kind=dictionary',
                                                      headers={'X-Console-Account-ID': actor['account_id']})
            assert status == 200
            records = json.loads(body)['records']
            assert len(records) == 1 and records[0]['server_revision'] == 1
            assert records[0]['record']['id'] == record['record_id']
            assert records[0]['record']['content'] == record['content']
            # An older release list must never move the current installation
            # backward, even if that release retains a valid signature.
            transport('ok', [version])
            update()
            assert trace.read_text().splitlines() == ['api']
            assert (install / 'current').resolve() == actual_release(next_version)
            print('PASS installed one-command updater: latest no-op, real signed next version, durable backup/freeze on HTTPS failure, pending recovery without discovery, original decrypted record and downgrade prevention', flush=True)
