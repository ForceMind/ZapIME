#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Offline operator signing for built ZapIME Android artifacts. No key generation or upload."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = 'org.zapime.android'


def require(value, reason):
    if not value:
        raise ValueError(reason)


def identity(badging, signature, pin):
    match = re.search(r"^package: name='([^']+)' versionCode='([0-9]+)' versionName='([^']+)'", badging, re.M)
    require(match and match[1] == PACKAGE, 'wrong package')
    require('application-debuggable' not in badging, 'debuggable application')
    require(re.search(r'^Verified using v3 scheme .*: true$', signature, re.M), 'missing v3 signature')
    certs = re.findall(r'^Signer #\d+ certificate SHA-256 digest: (\w+)$', signature, re.M)
    require(re.fullmatch('[0-9a-f]{64}', pin) and certs == [pin], 'unexpected signer')
    return int(match[2]), match[3]


def version(code, name, previous):
    require(1 <= previous < code <= 2100000000, 'versionCode must increase')
    require(re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+(?:-(?:alpha|beta|rc)\.[0-9]+)?', name),
            'invalid versionName')


def run(args):
    sdk = Path(os.environ['ANDROID_SDK_ROOT']).resolve()
    tools = sdk / 'build-tools/35.0.0'
    build = ROOT / 'target' / ('android-' + args.abi)
    source = build / ('ZapIME-0.1.0-dev-' + args.abi + '.apk')
    key = args.keystore.resolve(strict=True)
    require(key.is_file() and not key.is_relative_to(ROOT) and not key.stat().st_mode & 0o077,
            'use a private off-tree keystore')
    require(re.fullmatch('[a-zA-Z0-9_.-]{1,80}', args.alias), 'invalid alias')
    require(re.fullmatch('[0-9a-f]{64}', args.cert), 'invalid certificate pin')

    def tool(name, *params):
        return subprocess.check_output([tools / name, *params], text=True, timeout=180)

    def inspect(apk):
        result = tool('apksigner', 'verify', '--verbose', '--print-certs', apk)
        return identity(tool('aapt2', 'dump', 'badging', apk), result, args.cert)

    previous = 1 if args.first else inspect(args.previous)[0]
    version(args.code, args.name, previous)
    output = args.output.resolve()
    require(not output.exists() and not args.output.is_symlink(), 'existing output')
    manifest = build / 'AndroidManifest.xml'
    if not manifest.exists():
        require(not (ROOT / 'scripts/android_account_login_config.py').exists(), 'missing configured manifest')
        manifest = ROOT / 'platforms/android/AndroidManifest.xml'
    # Sign only checked inputs in an isolated new directory. Never overwrite the dev package.
    with tempfile.TemporaryDirectory(dir=output.parent) as directory:
        work = Path(directory)
        base, aligned, signed = (work / n for n in ('base.apk','aligned.apk','signed.apk'))
        tool('aapt2', 'link', '-o', base, '--manifest', manifest, '-I', sdk / 'platforms/android-36/android.jar',
             '-A', build / 'assets', build / 'resources.zip', '--replace-version',
             '--version-code', str(args.code), '--version-name', args.name)
        tool('apksigner', 'verify', source)
        with ZipFile(source) as original, ZipFile(base, 'a') as target:
            copied = {'classes.dex'} | {n for n in original.namelist() if n.startswith('lib/'+args.abi+'/')}
            for name in sorted(copied):
                target.writestr(original.getinfo(name), original.read(name))
            expected = {n for n in original.namelist() if not n.startswith('META-INF/')}
            require(set(target.namelist()) == expected, 'resource set changed')
            for name in expected - copied - {'AndroidManifest.xml'}:
                require(target.read(name) == original.read(name), 'resource bytes changed')
        tool('zipalign', '-P', '16', '4', base, aligned)
        # apksigner prompts on the controlling terminal. No passwords in argv or repository.
        subprocess.run([tools / 'apksigner','sign','--ks',key,'--ks-key-alias',args.alias,
                        '--v3-signing-enabled','true','--v4-signing-enabled','false',
                        '--out',signed,aligned], check=True, timeout=240)
        require(inspect(signed) == (args.code,args.name), 'version mismatch')
        tool('zipalign','-c','-P','16','4',signed)
        subprocess.run([sys.executable,'-E',ROOT / 'scripts/check_apk.py',signed,tools / 'aapt2'],
                       check=True, timeout=180)
        with signed.open('rb') as stream:
            digest = hashlib.file_digest(stream,'sha256').hexdigest()
        os.link(signed,output)
        print('SHA256',digest,'versionCode',args.code,'certificate',args.cert)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--abi', choices=['arm64-v8a','x86_64'], default='arm64-v8a')
    for name, kind in [('keystore',Path),('alias',str),('cert',str),('code',int),('name',str),('output',Path)]:
        parser.add_argument('--'+name, type=kind, required=True)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--first', action='store_true')
    group.add_argument('--previous', type=Path)
    run(parser.parse_args())
