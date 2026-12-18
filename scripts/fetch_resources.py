#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""获取固定拼音与英文数据，可显式启用 Windows 专用排序资源。"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
WANTED = {"msime-pinyin.db", "msime-english.db", "msime-scowl_Copyright.txt", "msime-dictionary-manifest.json"}
NGRAMS = {"msime-bigram.bin", "msime-trigram.bin"}
NEURAL_MODELS = {
    "sentence-model.safetensors": "keyboard",
    "sentence-model-desktop.safetensors": "desktop",
}

def resource_entries(windows=False):
    upstream = ROOT / "vendor/msime/resources"
    lock = json.loads((upstream / "editions/pinyin.lock.json").read_text())
    dictionaries = {entry["name"]: entry for entry in lock["artifacts"]}
    entries = {Path(name): dictionaries[name] for name in sorted(WANTED) if name in dictionaries}
    if set(entries) != {Path(name) for name in WANTED}:
        raise ValueError("resource_lock_incomplete")
    if windows:
        if not NGRAMS <= dictionaries.keys():
            raise ValueError("ngram_lock_incomplete")
        neural_lock = json.loads((upstream / "neural-model.lock.json").read_text())
        models = {entry["file"]: entry for entry in neural_lock["models"]}
        if neural_lock["license"] != "Apache-2.0" or {
            name: entry["preset"] for name, entry in models.items()
        } != NEURAL_MODELS:
            raise ValueError("neural_model_lock_incomplete")
        keyboard = "sentence-model.safetensors"
        if keyboard not in dictionaries or any(
            dictionaries[keyboard][key] != models[keyboard][key] for key in ("size", "sha256", "url")
        ):
            raise ValueError("keyboard_model_lock_mismatch")
        entries.update({Path("Ranking") / name: dictionaries[name] for name in sorted(NGRAMS)})
        entries.update({Path("Ranking") / name: models[name] for name in NEURAL_MODELS})
    return entries


def valid(path, entry):
    if not path.is_file() or path.stat().st_size != entry["size"]:
        return False
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest() == entry["sha256"]


def fetch(out, windows=False):
    entries = resource_entries(windows)
    out.mkdir(parents=True, exist_ok=True)
    for name, entry in entries.items():
        target = out / name
        if valid(target, entry):
            continue
        if not entry["url"].startswith("https://"):
            raise ValueError("resource_https_required: " + str(name))
        target.parent.mkdir(parents=True, exist_ok=True)
        temp = target.with_name(target.name + ".incoming")
        try:
            with urllib.request.urlopen(entry["url"], timeout=120) as source, temp.open("wb") as dest:
                if not source.geturl().startswith("https://"):
                    raise ValueError("resource_https_required: " + str(name))
                shutil.copyfileobj(source, dest)
            if not valid(temp, entry):
                raise ValueError("resource_integrity_failed: " + str(name))
            os.replace(temp, target)
        finally:
            temp.unlink(missing_ok=True)
    manifest = json.loads((out / "msime-dictionary-manifest.json").read_text())
    if manifest["licensing"]["includes_unlicensed_inputs"] is not False:
        raise ValueError("unlicensed_dictionary_rejected")
    print("Verified pinned pinyin/English resources; unlicensed inputs excluded")
    if windows:
        print("Verified both n-gram tables and both pinned neural models")


def stage_windows(out, stage):
    entries = resource_entries(windows=True)
    existing = {path.relative_to(stage) for path in stage.rglob("*") if path.is_file()}
    extras = existing - entries.keys()
    if extras:
        raise ValueError("unexpected_staged_resources: " + ", ".join(sorted(map(str, extras))))
    for name, entry in entries.items():
        source = out / name
        target = stage / name
        target.parent.mkdir(parents=True, exist_ok=True)
        if not valid(source, entry):
            raise ValueError("resource_integrity_failed: " + str(name))
        if not valid(target, entry):
            shutil.copyfile(source, target)
        if not valid(target, entry):
            raise ValueError("staged_resource_integrity_failed: " + str(name))
    print("Staged exactly the locked Windows resources")

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--windows", action="store_true")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--stage", type=Path, help="stage the exact Windows resource set for packaging")
    args = parser.parse_args()
    if args.stage and not args.windows:
        parser.error("--stage requires --windows")
    out = args.out or ROOT / ("target/windows-resources" if args.windows else "target/resources")
    fetch(out, windows=args.windows)
    if args.stage:
        stage_windows(out, args.stage)
