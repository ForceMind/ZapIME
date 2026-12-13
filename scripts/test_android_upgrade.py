# SPDX-License-Identifier: GPL-3.0-only
import unittest
from android_upgrade import identity, version


class UpgradeTests(unittest.TestCase):
    pin = 'd'*64
    signature = 'Verified using v3 scheme (APK Signature Scheme v3): true\nSigner #1 certificate SHA-256 digest: '+pin
    manifest = "package: name='org.zapime.android' versionCode='12' versionName='0.2.0-alpha.1'"

    def test_identity(self):
        self.assertEqual(identity(self.manifest,self.signature,self.pin),(12,'0.2.0-alpha.1'))
        for bad in [self.manifest.replace('android','fake'),self.manifest+'\napplication-debuggable','']:
            with self.assertRaises(ValueError): identity(bad,self.signature,self.pin)

    def test_signer(self):
        for bad in [self.signature.replace('true','false'),self.signature.replace(self.pin,'a'*64),
                    self.signature+'\nSigner #2 certificate SHA-256 digest: '+self.pin,'']:
            with self.assertRaises(ValueError): identity(self.manifest,bad,self.pin)

    def test_versions(self):
        version(13,'0.2.0-beta.1',12)
        for bad in [0,11,12,2100000001]:
            with self.assertRaises(ValueError): version(bad,'0.2.0',12)
        for bad in ['0.1.0-dev','0.1.0-alpha','1/2','']:
            with self.assertRaises(ValueError): version(13,bad,12)
