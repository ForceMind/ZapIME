#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Destructive only to this job's ephemeral synthetic /opt/zapime and Compose project.
No Cloudflare credentials, real domain, user host, or production storage are used.
"""
import argparse
import importlib.util
import json
from contextlib import contextmanager
from hashlib import file_digest, sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import platform
import re
import shutil
import secrets
import ssl
import subprocess
import sys
import tempfile
import threading
import urllib.error
import urllib.parse
import urllib.request
import uuid
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
INSTALL = Path('/opt/zapime')


def save_preview(delivery, metadata, output):
    output.mkdir(mode=0o755)
    platform_archive = output / f'zapime-server-preview-{metadata["architecture"]}.tar.gz'
    # Only transfer the already-tested package. The enclosing directory also
    # contains private keys, TLS material and synthetic user data.
    subprocess.run(['tar', '-C', str(delivery), '-czf', str(platform_archive),
                    'bootstrap.sh', 'INSTALL.txt', 'UPGRADE.txt', 'images.tar', 'runtime/release-public.pem',
                    'runtime/zapime-runtime.zip', 'runtime/zapime-runtime.sig'], check=True)
    with platform_archive.open('rb') as archive:
        metadata['delivery_sha256'] = file_digest(archive, 'sha256').hexdigest()
    metadata['delivery_bytes'] = platform_archive.stat().st_size
    (output / 'preview.json').write_text(json.dumps(metadata, indent=2, sort_keys=True) + '\n')
    (output / 'README.txt').write_text(
        'ZapIME temporary server preview. Use a fresh disposable Linux instance.\n'
        'This per-job signing key is temporary. Install future production releases on a fresh instance.\n'
        'Verify the delivery SHA-256 against the independently published value before extracting.\n'
        'Extract the tar.gz, enter its directory, and run the command in INSTALL.txt for first-time account setup.\n'
        'UPGRADE.txt is the signature-checked upgrade path for an existing installation with the matching release trust.\n'
    )
    output.chmod(0o755)
    for name in (platform_archive.name, 'preview.json', 'README.txt'):
        (output / name).chmod(0o644)
    print(f'PASS retained preview: {metadata["architecture"]} {metadata["version"]} {metadata["delivery_sha256"]}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--save-preview', action='store_true')
    args = parser.parse_args()
    if os.environ.get('GITHUB_ACTIONS') != 'true' or os.geteuid() != 0:
        raise SystemExit('Dedicated root CI runner required; refuses local installs/data deletion')
    sha = os.environ.get('GITHUB_SHA', '')
    if len(sha) != 40 or any(c not in '0123456789abcdef' for c in sha):
        raise SystemExit('Exact CI commit required')
    if INSTALL.exists() or Path('/usr/local/bin/zapime').exists():
        raise SystemExit('Installer acceptance requires a fresh dedicated runner')
    architecture = {'x86_64': 'amd64', 'aarch64': 'arm64'}.get(platform.machine())
    if architecture is None:
        raise SystemExit('Native amd64 or arm64 runner required')
    formal_release = os.environ.get('ZAPIME_RELEASE_BUILD') == '1'
    if formal_release and not args.save_preview:
        raise SystemExit('Formal release requires --save-preview')
    version = '0.1.0-runtime.1'
    preview_output = None
    if args.save_preview:
        run_id, attempt = (os.environ.get(name, '') for name in ('GITHUB_RUN_ID', 'GITHUB_RUN_ATTEMPT'))
        runner_temp = Path(os.environ.get('RUNNER_TEMP', ''))
        if (os.environ.get('RUNNER_ENVIRONMENT') != 'github-hosted' or not runner_temp.is_absolute()
                or not all(re.fullmatch(r'[1-9][0-9]*', value) for value in (run_id, attempt))):
            raise SystemExit('Preview output requires a dedicated GitHub-hosted run and attempt')
        prefix = '0.1.0-server' if formal_release else '0.1.0-server-preview'
        version = f'{prefix}.{run_id}.{attempt}'
        preview_output = runner_temp / 'zapime-server-preview'
    env = dict(os.environ, COMPOSE_PROJECT_NAME='zapime')
    def command(*args, capture=False, check=True, cwd=ROOT):
        result = subprocess.run(args, cwd=cwd, env=env, check=check,
                                stdout=subprocess.PIPE if capture else None, text=True)
        return result.stdout if capture else result
    def compose(*args):
        return command('docker', 'compose', '--env-file', str(INSTALL/'config.env'),
                       '-f', str(INSTALL/'current/services/sync/compose.yml'), *args)
    def setup(bucket, host='zapime-ci.invalid'):
        INSTALL.mkdir(mode=0o700)
        (INSTALL/'installation-v1').write_text('zapime-installer-v1\n')
        config = ('ZAPIME_INSTALLATION_ID='+secrets.token_hex(16)+'\n'
                  'POSTGRES_PASSWORD=zapime-ci-only-password\n'
                  f'ZAPIME_HOST={host}\nZAPIME_HTTPS_MODE=existing\n'
                  'ZAPIME_OBJECT_BACKEND=s3\nZAPIME_S3_ENDPOINT=http://zapime-object-test:9000\n'
                  f'ZAPIME_S3_BUCKET={bucket}\nZAPIME_S3_ACCESS_KEY_ID=zapime-ci-key\n'
                  'ZAPIME_S3_SECRET_ACCESS_KEY=zapime-ci-synthetic-secret\n'
                  'ZAPIME_S3_REGION=us-east-1\nZAPIME_S3_ALLOW_HTTP=1\n')
        (INSTALL/'config.env').write_text(config)
        (INSTALL/'config.env').chmod(0o600)
        # Connect the test object server to the installer's private project network.
        command('docker', 'network', 'create', '--label', 'com.docker.compose.project=zapime',
                '--label', 'com.docker.compose.network=default', 'zapime_default')
        command('docker', 'network', 'connect', 'zapime_default', 'zapime-object-test')
    def install(restore=None, ref=sha):
        args=['bash',str(ROOT/'deploy/install.sh'),'--ref',ref,'--existing-proxy']
        if restore is not None: args += ['--restore',str(restore)]
        command(*args)
    def api(method, path, token, body=None):
        request=urllib.request.Request('http://127.0.0.1:8787'+path,
            data=json.dumps(body).encode() if body is not None else None,
            headers={'Authorization':'Bearer '+token,'Content-Type':'application/json'},method=method)
        with urllib.request.urlopen(request,timeout=15) as response:
            return json.load(response)
    def rejected_api(method, path, token, body, status, error):
        try:
            api(method, path, token, body)
        except urllib.error.HTTPError as failure:
            assert failure.code == status and json.load(failure) == {'error': error}
        else:
            raise AssertionError('Expected explicit descriptor rejection')
    def cleanup():
        command('systemctl','disable','--now','zapime-backup.timer',check=False)
        command('systemctl','stop','zapime-backup.service',check=False)
        for name in ('zapime-backup.timer','zapime-backup.service'):
            Path('/etc/systemd/system',name).unlink(missing_ok=True)
        command('systemctl','daemon-reload',check=False)
        active = INSTALL/'current/services/sync/compose.yml'
        if not active.is_file():
            candidates = sorted(INSTALL.glob('releases/*/services/sync/compose.yml'))
            active = candidates[-1] if candidates else active
        if active.is_file():
            # Disconnect the separate test object server before removing this network.
            command('docker','network','disconnect','zapime_default','zapime-object-test',check=False)
            command('docker', 'compose', '--env-file', str(INSTALL/'config.env'), '-f', str(active),
                    '--profile', 'https', 'down', '--volumes')
        if INSTALL.exists():shutil.rmtree(INSTALL)
        Path('/usr/local/bin/zapime').unlink(missing_ok=True)
    def signed_runtime_test():
        from sync_service_smoke import oidc_restore_probe

        @contextmanager
        def local_proxy(cert, key, release_files=None):
            upstream = urllib.request.build_opener(urllib.request.ProxyHandler({}))

            class Handler(BaseHTTPRequestHandler):
                def log_message(self, *args):
                    pass

                def do_GET(self):
                    if release_files and self.path in release_files:
                        data = release_files[self.path]
                        self.send_response(200)
                        self.send_header('Content-Length', str(len(data)))
                        self.end_headers()
                        self.wfile.write(data)
                        return
                    if self.path == '/.well-known/assetlinks.json':
                        path = INSTALL / 'oidc/assetlinks.json'
                        if not path.is_file():
                            self.send_error(404)
                            return
                        self.send_response(200)
                        self.send_header('Content-Type', 'application/json')
                        data = path.read_bytes()
                        self.send_header('Content-Length', str(len(data)))
                        self.end_headers()
                        self.wfile.write(data)
                        return
                    if self.path == '/healthz' or self.path.startswith('/.well-known/zapime-deploy/'):
                        try:
                            with upstream.open('http://127.0.0.1:8787' + self.path, timeout=4) as reply:
                                data = reply.read(8192)
                                self.send_response(reply.status)
                                if reply.status != 204:
                                    self.send_header('Content-Length', str(len(data)))
                                self.end_headers()
                                self.wfile.write(data)
                            return
                        except OSError:
                            self.send_error(502)
                            return
                    self.send_error(404)

            with ThreadingHTTPServer(('127.0.0.1', 443), Handler) as proxy:
                tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                tls.load_cert_chain(cert, key)
                proxy.socket = tls.wrap_socket(proxy.socket, server_side=True)
                worker = threading.Thread(target=proxy.serve_forever, daemon=True)
                worker.start()
                fixture_env = {'CURL_CA_BUNDLE': str(cert), 'NO_PROXY': '127.0.0.1', 'no_proxy': '127.0.0.1'}
                previous = {name: env.get(name) for name in fixture_env}
                env.update(fixture_env)
                try:
                    yield
                finally:
                    for name, value in previous.items():
                        if value is None:
                            env.pop(name, None)
                        else:
                            env[name] = value
                    proxy.shutdown()
                    worker.join(timeout=5)

        with tempfile.TemporaryDirectory(prefix='zapime-signed-install-') as path:
            work = Path(path)
            transport = 'loopback-https'
            oidc = oidc_restore_probe('prepare', work, transport=transport)
            host = urllib.parse.urlsplit(oidc['audience']).hostname
            setup('zapime-ci-signed-runtime', host)
            config = work / 'android.json'
            subject = work / 'subject.txt'
            config.write_text(json.dumps({
                'issuer': oidc['issuer'], 'authorization': oidc['issuer'] + '/auth', 'token': oidc['issuer'] + '/token',
                'resource': oidc['audience'], 'client_id': oidc['client_id'], 'sync_server': 'https://' + host,
                'callback': 'https://' + host + '/callback',
            }))
            subject.write_text(oidc['subject'])
            key = work / 'release-private.pem'
            subprocess.run(['openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:2048', '-out', str(key)],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            tls_cert, tls_key = work / 'proxy-cert.pem', work / 'proxy-key.pem'
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                            '-subj', '/CN=ZapIME synthetic loopback', '-addext', 'subjectAltName=IP:127.0.0.1',
                            '-keyout', str(tls_key), '-out', str(tls_cert)], check=True, capture_output=True)
            delivery = work / 'delivery'
            command(sys.executable, str(ROOT / 'deploy/prepare_runtime_release.py'), '--version', version,
                    '--architecture', architecture, '--output', str(delivery), '--private-key', str(key))
            archive, bundle, launcher = (delivery / name for name in ('images.tar', 'runtime', 'bootstrap.sh'))
            with ZipFile(bundle / 'zapime-runtime.zip') as package:
                manifest = json.loads(package.read('manifest.json'))
            assert manifest['source'] == sha and manifest['architecture'] == architecture
            images = {name: image['reference'] for name, image in manifest['images'].items()}
            image_args = [argument for name, reference in images.items() for argument in ('--' + name, reference)]
            pin = sha256((bundle / 'release-public.pem').read_bytes()).hexdigest()
            install_line = (delivery / 'INSTALL.txt').read_text()
            upgrade_line = (delivery / 'UPGRADE.txt').read_text()
            for line in (install_line, upgrade_line):
                assert pin in line and sha256(launcher.read_bytes()).hexdigest() in line
            assert '--wizard' in install_line and '--wizard' not in upgrade_line
            altered = work / 'altered launcher'
            altered.mkdir()
            (altered / 'bootstrap.sh').write_text('touch launcher-ran\n')
            assert command('bash', '-c', install_line, cwd=altered, check=False).returncode != 0
            assert not (altered / 'launcher-ran').exists() and not (INSTALL / 'current').exists()
            # Drop the release aliases to prove the offline archive supplied them.
            for image in images.values():
                command('docker', 'image', 'rm', image)
            release_files = {
                f'/releases/{version}/{architecture}/{name}': (bundle / name).read_bytes()
                for name in ('release-public.pem', 'zapime-runtime.sig', 'zapime-runtime.zip')
            }
            args = ['bash', str(launcher), '--install', '--source', 'https://127.0.0.1/releases',
                    '--version', version, '--key-sha256', pin, '--', '--existing-proxy', '--image-archive', str(archive),
                    '--oidc-config', str(config), '--oidc-jwks', str(work / 'jwks.json'), '--oidc-subject-file', str(subject),
                    '--android-signer', 'ab' * 32]
            with local_proxy(tls_cert, tls_key, release_files):
                installed = command(*args, capture=True)
                print(installed.rstrip(), flush=True)
                assert 'HTTPS [PASS]' in installed and 'App Link [PASS]' in installed
                assert '安卓应用链接 [通过]' in command('/usr/local/bin/zapime', 'doctor', capture=True)
            current = INSTALL / 'current'
            assert (current / 'manifest.json').is_file() and not (INSTALL / 'owner.json').exists()
            binding_path = INSTALL / 'oidc/binding.json'
            original = binding_path.read_bytes()
            account = json.loads(original)['account']
            assert oidc_restore_probe('automatic', work, {'account_id': account}, transport)['automatic_member']
            assert json.loads((INSTALL / 'oidc/android.json').read_text()) == json.loads(config.read_text())
            assets = json.loads((INSTALL / 'oidc/assetlinks.json').read_text())
            assert assets[0]['target']['sha256_cert_fingerprints'] == [':'.join(['AB'] * 32)]
            assert (binding_path.stat().st_mode & 0o077) == 0
            with local_proxy(tls_cert, tls_key, release_files):
                command(*args)
            assert binding_path.read_bytes() == original
            assert oidc_restore_probe('automatic', work, {'account_id': account, 'save_credential': True}, transport)['automatic_member']
            report = command('docker', 'compose', '--env-file', str(INSTALL/'config.env'), '-f',
                             str(current/'services/sync/compose.yml'), 'exec', '-T', 'db',
                             'psql', '-U', 'zapime', '-Atc', 'SELECT count(*) FROM zapime_accounts', capture=True)
            assert report.strip() == '1'
            print('PASS signed runtime: HTTPS release download, offline verified images, real S3, repeat OIDC bootstrap, container public JWKS, automatic enrollment and Android configuration', flush=True)
            print('PASS signed runtime HTTPS: local-scope CA, existing reverse proxy routes to verified instance, exact public Android association', flush=True)
            device = json.loads((work / 'automatic-device.json').read_text())
            fixture, packet, identity, page = [work / name for name in ('e2ee.json', 'packet.json', 'key.json', 'page.json')]
            probe = ROOT / 'target/debug/examples/sync_fixture'
            command(str(probe), 'seal', account, str(fixture), str(packet))
            command(str(probe), 'descriptor', account, str(fixture), str(identity))
            api('PUT', '/v1/key-descriptor/initialize', device['token'], json.loads(identity.read_text()))
            first = api('POST', '/v1/changes', device['token'], json.loads(packet.read_text()))
            assert first['revision'] == 1
            later = work / 'later-version'
            later_version = (f'0.1.0-server.{run_id}.{int(attempt) + 1}'
                             if formal_release else f'{version}.upgrade')
            later_pin = command(sys.executable, str(ROOT / 'deploy/build_runtime_bundle.py'), '--version', later_version,
                                '--architecture', architecture, '--output', str(later), '--private-key', str(key),
                                '--archive', str(archive), *image_args, capture=True).strip()
            assert pin == later_pin
            original_release = current.resolve()
            public = INSTALL / 'public-https.verified'
            assert public.is_file()
            update = ['/usr/local/bin/zapime', 'update', str(later), later_version, str(archive)]
            assert command(*update, check=False).returncode != 0
            pending = INSTALL / 'upgrade.pending'
            frozen = INSTALL / 'deployment-state/frozen'
            assert current.resolve() == original_release and pending.is_file() and frozen.is_file()
            before = pending.read_text().splitlines()
            assert before[3] == 'backup_complete' and Path(before[2]).is_file() and Path(before[2] + '.objects.tar').is_file()
            rejected_api('POST', '/v1/changes', device['token'], json.loads(packet.read_text()), 503, 'maintenance')
            assert '升级待完成' in command('/usr/local/bin/zapime', 'status', capture=True)
            assert command('/usr/local/bin/zapime', 'start', check=False).returncode != 0
            with local_proxy(tls_cert, tls_key):
                command(*update)
                assert '安卓应用链接 [通过]' in command('/usr/local/bin/zapime', 'doctor', capture=True)
            assert current.resolve() != original_release and not pending.exists() and not frozen.exists()
            assert (INSTALL / 'upgrade.last').read_text().splitlines()[2] == before[2]
            restored = api('GET', '/v1/changes?after=0', device['token'])
            assert restored['changes'] == [first]
            page.write_text(json.dumps(first))
            command(str(probe), 'verify', str(fixture), str(page))
            assert oidc_restore_probe('automatic', work, {'account_id': account}, transport)['automatic_member']
            print('PASS signed upgrade: isolated migration, stopped writer backup, failed public check freezes data, same-bundle resume, original ciphertext and OIDC', flush=True)
            cleanup()

            # A fresh terminal-driven install must exercise the real account
            # login, rather than merely finding a browser session row in SQL.
            # Its private fixture retains every pre-existing acceptance gate.
            wizard_spec = importlib.util.spec_from_file_location(
                'zapime_install_wizard_fixture', ROOT / 'scripts/fixtures/install_wizard_fixture.py')
            wizard_fixture = importlib.util.module_from_spec(wizard_spec)
            wizard_spec.loader.exec_module(wizard_fixture)
            wizard_fixture.exercise(ROOT, INSTALL, work, env, command, cleanup, delivery)

            # The previous draft's actual production binary used schema 4.
            # Start it with a separate DB and bucket before upgrading.
            setup('zapime-ci-schema4-upgrade')
            install(ref='f0f62964a80ce7027782efd171a3f8886a1c8498')
            legacy = current.resolve()
            assert command('docker', 'compose', '--env-file', str(INSTALL/'config.env'), '-f',
                           str(legacy/'services/sync/compose.yml'), 'exec', '-T', 'db',
                           'psql', '-U', 'zapime', '-Atc', 'SELECT version FROM zapime_schema', capture=True).strip() == '4'
            legacy_owner = json.loads((INSTALL / 'owner.json').read_text())
            legacy_key, legacy_packet, legacy_descriptor = [work / name for name in ('legacy-key.json', 'legacy-packet.json', 'legacy-descriptor.json')]
            command(str(probe), 'seal', legacy_owner['account_id'], str(legacy_key), str(legacy_packet))
            command(str(probe), 'descriptor', legacy_owner['account_id'], str(legacy_key), str(legacy_descriptor))
            api('PUT', '/v1/key-descriptor', legacy_owner['token'], json.loads(legacy_descriptor.read_text()))
            legacy_first = api('POST', '/v1/changes', legacy_owner['token'], json.loads(legacy_packet.read_text()))
            command('bash', '-c', upgrade_line, cwd=delivery)
            assert '数据库版本：10' in command('/usr/local/bin/zapime', 'status', capture=True)
            migrated = api('GET', '/v1/changes?after=0', legacy_owner['token'])
            assert migrated['changes'] == [legacy_first]
            page.write_text(json.dumps(legacy_first))
            command(str(probe), 'verify', str(legacy_key), str(page))
            old_command = ['docker', 'compose', '--env-file', str(INSTALL/'config.env'), '-f',
                           str(legacy/'services/sync/compose.yml'), 'run', '--rm', '--no-deps', '-T',
                           'sync', 'verify-objects']
            assert command(*old_command, check=False).returncode != 0
            assert api('GET', '/v1/changes?after=0', legacy_owner['token'])['head'] == 1
            print('PASS packaged one-line upgrade: launcher digest enforced; schema4 to schema10 migrated original encrypted record; downgrade rejected', flush=True)
            if preview_output is not None:
                cleanup()
                metadata = {
                    'version': version, 'architecture': architecture, 'source': sha,
                    'run_id': run_id, 'run_attempt': attempt, 'trust': 'temporary-ci-preview',
                    'bootstrap_sha256': sha256(launcher.read_bytes()).hexdigest(),
                    'public_key_sha256': pin, 'images_tar_sha256': manifest['archive_sha256'],
                }
                save_preview(delivery, dict(metadata), preview_output)
                if formal_release:
                    # The release job will sign these exact tested runtime
                    # bytes. Exercise the production signer and public entry
                    # using a separate synthetic stable key and two versions.
                    with tempfile.TemporaryDirectory(prefix='release-online-', dir=work) as directory:
                        online = Path(directory)
                        later_delivery = online / 'later-delivery'
                        later_delivery.mkdir(mode=0o700)
                        for name in ('images.tar', 'bootstrap.sh'):
                            os.link(delivery / name, later_delivery / name)
                        shutil.copytree(later, later_delivery / 'runtime')
                        for name in ('INSTALL.txt', 'UPGRADE.txt'):
                            (later_delivery / name).write_text(
                                (delivery / name).read_text().replace(version, later_version))
                        current_input = online / 'current-input'
                        later_input = online / 'later-input'
                        current_arch = current_input / architecture
                        current_arch.mkdir(parents=True)
                        for name in (f'zapime-server-preview-{architecture}.tar.gz', 'preview.json'):
                            try:
                                os.link(preview_output / name, current_arch / name)
                            except OSError:
                                shutil.copy2(preview_output / name, current_arch / name)
                        later_input.mkdir()
                        save_preview(later_delivery, dict(metadata, version=later_version,
                                                         run_attempt=str(int(attempt) + 1)),
                                     later_input / architecture)
                        test_key = online / 'test-key.pem'
                        command('openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt',
                                'rsa_keygen_bits:2048', '-out', str(test_key))
                        public = subprocess.check_output(['openssl', 'pkey', '-in', str(test_key), '-pubout'])
                        test_pin = sha256(public).hexdigest()
                        releases = {}
                        for selected_version, source_dir in ((version, current_input), (later_version, later_input)):
                            out = online / selected_version
                            command(sys.executable, '-I', str(ROOT / 'scripts/sign_server_release.py'),
                                    '--input', str(source_dir), '--output', str(out), '--version', selected_version,
                                    '--source', sha, '--key', str(test_key), '--pin', test_pin,
                                    '--test-arch', architecture)
                            releases[selected_version] = out
                        # Re-signing must preserve every byte of the original
                        # validated runtime.zip. The signer itself performs
                        # the source, image, archive and old signature checks.
                        for image in images.values():
                            command('docker', 'image', 'rm', image)
                        online_spec = importlib.util.spec_from_file_location(
                            'zapime_official_release_fixture', ROOT / 'scripts/fixtures/official_release_fixture.py')
                        online_fixture = importlib.util.module_from_spec(online_spec)
                        online_spec.loader.exec_module(online_fixture)
                        online_fixture.exercise(wizard_fixture, INSTALL, online, env, command, cleanup, architecture,
                                                version, later_version, releases, test_pin, manifest['images'])
    try:
        command(sys.executable, '-m', 'unittest', 'discover', '-s', 'scripts',
                '-p', 'test_console_setup.py', '-v')
        setup('zapime-ci-install')
        install()
        owner=json.loads((INSTALL/'owner.json').read_text())
        assert (INSTALL/'owner.json').stat().st_mode & 0o077 == 0
        assert (INSTALL/'config.env').stat().st_mode & 0o077 == 0
        command('/usr/local/bin/zapime','status')
        command('/usr/local/bin/zapime','check-storage')
        with tempfile.TemporaryDirectory(prefix='zapime-installer-recovery-') as directory:
            directory=Path(directory)
            fixture,packet,change_file,descriptor_file=[directory/name for name in ('private.json','ciphertext.json','change.json','public-key-descriptor.json')]
            probe=ROOT/'target/debug/examples/sync_fixture'
            command(str(probe),'seal',owner['account_id'],str(fixture),str(packet))
            command(str(probe),'descriptor',owner['account_id'],str(fixture),str(descriptor_file))
            operation=json.loads(packet.read_text())
            descriptor=json.loads(descriptor_file.read_text())
            assert descriptor['key_id']==operation['key_id']
            assert api('GET','/v1/key-descriptor',owner['token'])['state']=='empty'
            registered=api('PUT','/v1/key-descriptor',owner['token'],descriptor)
            assert registered['account_id']==owner['account_id'] and registered['state']=='registered' and registered['descriptor']==descriptor
            assert registered['registered_by']==owner['device_id']
            assert api('PUT','/v1/key-descriptor',owner['token'],descriptor)==registered
            changed_descriptor=dict(descriptor,key_id=str(uuid.uuid4()))
            rejected_api('PUT','/v1/key-descriptor',owner['token'],changed_descriptor,409,'key_descriptor_conflict')
            first=api('POST','/v1/changes',owner['token'],operation)
            assert first['revision']==1
            assert api('GET','/v1/changes',owner['token'])['changes']==[first]
            change_file.write_text(json.dumps(first))
            command(str(probe),'verify',str(fixture),str(change_file))
            install()  # same command: preserves credentials, records and configuration
            assert json.loads((INSTALL/'owner.json').read_text())==owner
            assert api('GET','/v1/changes',owner['token'])['changes']==[first]
            assert api('GET','/v1/key-descriptor',owner['token'])==registered
            backup=directory/'server.dump'
            command('/usr/local/bin/zapime','backup',str(backup))
            assert backup.is_file() and Path(str(backup)+'.objects.tar').is_file()
            cleanup()  # Destroy the first server's synthetic DB/config; retain client keys and backup.
            setup('zapime-ci-install-restored')  # A DIFFERENT empty object bucket.
            install(backup)
            assert not (INSTALL/'owner.json').exists()  # no spurious new account on restore
            restored=api('GET','/v1/changes',owner['token'])
            assert restored['changes']==[first]
            assert api('GET','/v1/key-descriptor',owner['token'])==registered
            assert api('PUT','/v1/key-descriptor',owner['token'],descriptor)==registered
            rejected_api('PUT','/v1/key-descriptor',owner['token'],changed_descriptor,409,'key_descriptor_conflict')
            changed_operation=dict(operation,operation_id=str(uuid.uuid4()),record_id=str(uuid.uuid4()),key_id=str(uuid.uuid4()))
            rejected_api('POST','/v1/changes',owner['token'],changed_operation,409,'key_descriptor_mismatch')
            assert api('GET','/v1/changes',owner['token'])['head']==1
            change_file.write_text(json.dumps(restored['changes'][0]))
            command(str(probe),'verify',str(fixture),str(change_file))
            command('/usr/local/bin/zapime','verify-objects')
        print('PASS installer: one entry command, repeat install preserves data/key descriptor, private credentials, fresh DB + alternate bucket descriptor restore, real client AEAD recovery; HTTPS/Cloudflare live credentials not tested',flush=True)
        cleanup()
        signed_runtime_test()
    finally:
        cleanup()


if __name__=='__main__':main()
