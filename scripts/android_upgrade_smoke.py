#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise two signed APKs on a disposable runner. No APK or key retained."""
import hashlib
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile

if os.getenv('GITHUB_ACTIONS') != 'true' or not os.getenv('GITHUB_RUN_ID','').isdigit():
    raise SystemExit('isolated GitHub CI only')
with tempfile.TemporaryDirectory(dir=os.environ['RUNNER_TEMP']) as folder:
    root = Path(folder)
    key = root / 'isolated.p12'
    password = secrets.token_hex(24)
    env = dict(os.environ, TEMP_STORE=password)
    subprocess.run(['keytool','-genkeypair','-keystore',key,'-storetype','PKCS12','-alias','probe',
                    '-storepass:env','TEMP_STORE','-keypass:env','TEMP_STORE','-keyalg','RSA',
                    '-keysize','2048','-validity','2','-dname','CN=Temporary upgrade check'],env=env,check=True)
    key.chmod(0o600)
    certificate = subprocess.check_output(['keytool','-exportcert','-keystore',key,'-alias','probe',
                                           '-storepass:env','TEMP_STORE'], env=env)
    cmd = [sys.executable,'scripts/android_upgrade.py','--keystore',key,'--alias','probe',
           '--cert',hashlib.sha256(certificate).hexdigest()]
    first, second = root/'first.apk',root/'next.apk'
    for n, output, prior in [(2,first,['--first']), (3,second,['--previous',first])]:
        subprocess.run(cmd + ['--code',str(n),'--name','0.1.0-alpha.'+str(n),'--output',output] + prior,
                       input=(password+'\n').encode(),check=True,timeout=240)
    print('PASS two locally signed versioned packages. No device install or production certificate.')
