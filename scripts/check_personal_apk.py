#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A personal APK may add only the exact pinned X-ASR bundle including notices."""
import hashlib
from pathlib import Path
import sys
import zipfile
from prepare_android_voice import model_config


def entries(archive):
    names = archive.namelist()
    if len(set(names)) != len(names):
        raise ValueError("duplicate members")
    return set(names)


def sha(archive, name):
    with archive.open(name) as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def verify(base, personal):
    asset = "assets/zapime-xasr.zip"
    with zipfile.ZipFile(base) as original, zipfile.ZipFile(personal) as apk:
        def payload(archive):
            return {n for n in entries(archive) if not n.startswith("META-INF/")}
        expected = payload(original)
        if asset in expected or payload(apk) != expected | {asset}:
            raise ValueError("unexpected APK payload")
        for name in expected:
            if sha(original, name) != sha(apk, name):
                raise ValueError("base payload changed: " + name)
        if apk.getinfo(asset).compress_type != zipfile.ZIP_STORED:
            raise ValueError("bundle must be streamable")
        with apk.open(asset) as stream, zipfile.ZipFile(stream) as bundle:
            files = model_config()["files"]
            if entries(bundle) != set(files):
                raise ValueError("unexpected bundle member")
            for name, spec in files.items():
                if bundle.getinfo(name).file_size != spec["size"] or sha(bundle, name) != spec["sha256"]:
                    raise ValueError("model integrity: " + name)
    print("PASS unchanged base, exact X-ASR weights, LICENSE and NOTICE")


if __name__ == "__main__":
    verify(Path(sys.argv[1]), Path(sys.argv[2]))
