#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Re-sign the exact dual-architecture server packages accepted in CI.

The signing job treats its build artifacts as data. It verifies their metadata,
temporary signature, committed runtime files and offline image archive before
applying the production signature. It never launches an artifact or loads its
container images.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tarfile
import tempfile
from zipfile import BadZipFile, ZipFile

ROOT = Path(__file__).resolve().parents[1]
# -I excludes the script directory. Import only the trusted checkout's builder
# definitions, never a Python module from the downloaded preview.
sys.path.insert(0, str(ROOT / "deploy"))
from build_runtime_bundle import RUNTIME_FILES, SERVICES

ARCHITECTURES = ("amd64", "arm64")
VERSION = re.compile(r"0\.1\.0-server\.([1-9][0-9]{0,19})\.([1-9][0-9]{0,9})")
SHA256 = re.compile(r"[0-9a-f]{64}")
SOURCE = re.compile(r"[0-9a-f]{40}")
MAX_ARCHIVE = 2 * 1024**3
PREVIEW_FILES = {
    "bootstrap.sh": 262144,
    "INSTALL.txt": 8192,
    "UPGRADE.txt": 8192,
    "images.tar": MAX_ARCHIVE,
    "runtime/release-public.pem": 16384,
    "runtime/zapime-runtime.zip": 1048576,
    "runtime/zapime-runtime.sig": 16384,
}
# The instructions containing the temporary key pin are intentionally omitted
# from the release. The signed release has its own pinned entry script.
DELIVERY_FILES = (
    "bootstrap.sh", "images.tar", "runtime/release-public.pem",
    "runtime/zapime-runtime.zip", "runtime/zapime-runtime.sig",
)
METADATA_FIELDS = {
    "version", "architecture", "source", "run_id", "run_attempt", "trust",
    "bootstrap_sha256", "public_key_sha256", "images_tar_sha256",
    "delivery_sha256", "delivery_bytes",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest_stream(stream):
    digest = hashlib.sha256()
    for data in iter(lambda: stream.read(1024 * 1024), b""):
        digest.update(data)
    return digest.hexdigest()


def digest_file(path):
    with path.open("rb") as stream:
        return digest_stream(stream)


def git_blob(source, path):
    return subprocess.check_output(["git", "show", f"{source}:{path}"], cwd=ROOT)


def canonical_json(value):
    return (json.dumps(value, sort_keys=True) + "\n").encode()


def strict_json(raw):
    def unique_fields(pairs):
        result = {}
        for key, value in pairs:
            require(key not in result, "duplicate JSON key")
            result[key] = value
        return result

    return json.loads(raw, object_pairs_hook=unique_fields)


def read_preview_metadata(path, version, source, architecture, run_id, attempt):
    require(path.is_file() and not path.is_symlink(), "missing preview metadata")
    require(0 < path.stat().st_size <= 16384, "invalid preview metadata size")
    metadata = strict_json(path.read_bytes())
    require(isinstance(metadata, dict) and set(metadata) == METADATA_FIELDS,
            "invalid preview metadata fields")
    require(
        metadata["version"] == version and metadata["source"] == source
        and metadata["architecture"] == architecture
        and metadata["run_id"] == run_id and metadata["run_attempt"] == attempt
        and metadata["trust"] == "temporary-ci-preview",
        "preview metadata does not identify the requested CI build",
    )
    for field in ("bootstrap_sha256", "public_key_sha256", "images_tar_sha256", "delivery_sha256"):
        require(isinstance(metadata[field], str) and SHA256.fullmatch(metadata[field]),
                f"invalid metadata digest: {field}")
    size = metadata["delivery_bytes"]
    require(type(size) is int and 0 < size < MAX_ARCHIVE, "invalid preview archive size")
    return metadata


def extract_preview(path, output, metadata):
    require(path.is_file() and not path.is_symlink(), "missing preview archive")
    require(path.stat().st_size == metadata["delivery_bytes"], "preview archive size differs")
    output.mkdir(mode=0o700)
    with path.open("rb") as stream:
        require(digest_stream(stream) == metadata["delivery_sha256"],
                "preview archive digest differs")
        stream.seek(0)
        with tarfile.open(fileobj=stream, mode="r:gz") as archive:
            seen = set()
            for entry in archive:
                name = entry.name
                require(name in PREVIEW_FILES and name not in seen
                        and entry.isfile() and not entry.issparse()
                        and 0 < entry.size <= PREVIEW_FILES[name],
                        "unexpected or invalid preview archive member")
                seen.add(name)
                target = output / name
                target.parent.mkdir(mode=0o700, exist_ok=True)
                # Each member uses a known literal path. Do not restore owners,
                # timestamps, links or permissions supplied by the archive.
                with archive.extractfile(entry) as data, target.open("xb") as dest:
                    remaining = entry.size
                    while remaining:
                        chunk = data.read(min(remaining, 1024 * 1024))
                        require(chunk, "truncated preview archive member")
                        dest.write(chunk)
                        remaining -= len(chunk)
            require(seen == set(PREVIEW_FILES), "incomplete preview archive")


def verify_signature(public, signature, data):
    result = subprocess.run(
        ["openssl", "dgst", "-sha256", "-verify", str(public),
         "-signature", str(signature), str(data)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    require(result.returncode == 0, "signature verification failed")


def check_runtime_manifest(manifest, metadata, version, source, architecture, test):
    fields = {"format", "purpose", "version", "architecture", "source", "images", "archive_sha256"}
    require(isinstance(manifest, dict) and set(manifest) == fields,
            "invalid runtime manifest fields")
    require(type(manifest["format"]) is int and manifest["format"] == 1
            and manifest["purpose"] == "zapime-runtime"
            and manifest["version"] == version
            and manifest["architecture"] == architecture and manifest["source"] == source
            and manifest["archive_sha256"] == metadata["images_tar_sha256"],
            "runtime manifest differs from preview metadata")
    images = manifest["images"]
    require(isinstance(images, dict) and set(images) == set(SERVICES),
            "runtime manifest must identify three distinct services")
    for role, image in images.items():
        require(isinstance(image, dict) and set(image) == {"reference", "id"},
                "invalid runtime image fields")
        image_id = image["id"]
        reference = image["reference"]
        require(isinstance(image_id, str) and image_id.startswith("sha256:")
                and SHA256.fullmatch(image_id[7:]), "invalid runtime image ID")
        # The upgrade fixture may re-sign the same tested images under a new
        # synthetic version. Production requires the exact release's image tag.
        tag_version = VERSION.pattern if test else re.escape(version)
        expected = rf"zapime-release/{role}:{tag_version}-{architecture}-{source[:12]}"
        require(isinstance(reference, str) and re.fullmatch(expected, reference),
                "runtime image reference does not identify the requested build")
    require(len({item["id"] for item in images.values()}) == len(SERVICES),
            "runtime image IDs must be distinct")


def expected_payload(source, images):
    payload = {name: git_blob(source, name) for name in RUNTIME_FILES}
    compose = payload["services/sync/compose.yml"].decode()
    for role, selector in SERVICES.items():
        require(compose.count("    " + selector + "\n") == 1,
                "unexpected committed Compose image declaration")
        compose = compose.replace(
            f"    {selector}\n", f"    image: {images[role]['reference']}\n    pull_policy: never\n"
        )
    payload["services/sync/compose.yml"] = compose.encode()
    return payload


def verify_runtime(directory, metadata, version, source, architecture, test):
    public = directory / "runtime/release-public.pem"
    runtime = directory / "runtime/zapime-runtime.zip"
    signature = directory / "runtime/zapime-runtime.sig"
    bootstrap = directory / "bootstrap.sh"
    require(digest_file(public) == metadata["public_key_sha256"], "preview public key differs")
    verify_signature(public, signature, runtime)
    require(digest_file(bootstrap) == metadata["bootstrap_sha256"]
            and bootstrap.read_bytes() == git_blob(source, "deploy/bootstrap.sh"),
            "preview bootstrap differs from committed bootstrap")
    with ZipFile(runtime) as package:
        expected_names = set(RUNTIME_FILES) | {"manifest.json"}
        entries = package.infolist()
        require(len(entries) == len(expected_names)
                and {entry.filename for entry in entries} == expected_names,
                "runtime files differ from the committed builder inventory")
        for entry in entries:
            mode = stat.S_IFMT(entry.external_attr >> 16)
            size_limit = 4096 if entry.filename == "manifest.json" else 262144
            require(mode in (0, stat.S_IFREG) and 0 < entry.file_size <= size_limit,
                    "unexpected runtime archive member")
        raw = package.read("manifest.json")
        manifest = strict_json(raw)
        require(raw == canonical_json(manifest), "runtime manifest is not the builder's canonical JSON")
        check_runtime_manifest(manifest, metadata, version, source, architecture, test)
        for name, expected in expected_payload(source, manifest["images"]).items():
            require(package.read(name) == expected, f"runtime file differs from committed source: {name}")
    archive = directory / "images.tar"
    require(digest_file(archive) == manifest["archive_sha256"], "offline image archive digest differs")
    verify_image_inventory(archive, manifest["images"])


def verify_image_inventory(archive, images):
    expected = {item["reference"] for item in images.values()}
    with tarfile.open(archive, "r:") as saved:
        inventories = [member for member in saved if member.name == "manifest.json"]
        require(len(inventories) == 1, "missing or duplicate offline image inventory")
        member = inventories[0]
        require(member.isfile() and not member.issparse() and 0 < member.size <= 65536,
                "invalid offline image inventory")
        inventory = strict_json(saved.extractfile(member).read())
    require(isinstance(inventory, list), "invalid offline image inventory rows")
    observed = set()
    for row in inventory:
        require(isinstance(row, dict), "invalid offline image inventory row")
        tags = row.get("RepoTags") or []
        require(isinstance(tags, list), "invalid offline image tags")
        for tag in tags:
            require(isinstance(tag, str), "invalid offline image tag")
            tag = tag.removeprefix("docker.io/")
            require(tag not in observed, "duplicate offline image tag")
            observed.add(tag)
    require(observed == expected, "offline image tags differ from the signed runtime manifest")


def sign(key, data, signature):
    subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(key),
                    "-out", str(signature), str(data)], check=True)


def package_release(directory, output, public, key, architecture):
    runtime = directory / "runtime/zapime-runtime.zip"
    original_digest = digest_file(runtime)
    pinned_public = directory / "runtime/release-public.pem"
    signature = directory / "runtime/zapime-runtime.sig"
    pinned_public.write_bytes(public.read_bytes())
    sign(key, runtime, signature)
    verify_signature(pinned_public, signature, runtime)
    require(digest_file(runtime) == original_digest, "re-signing changed the accepted runtime bytes")
    target = output / f"zapime-server-{architecture}.tar.gz"
    with tarfile.open(target, "w:gz", compresslevel=6) as archive:
        for name in DELIVERY_FILES:
            path = directory / name
            entry = tarfile.TarInfo(name=name)
            entry.mode = 0o644
            entry.size = path.stat().st_size
            with path.open("rb") as stream:
                archive.addfile(entry, stream)
    size = target.stat().st_size
    require(0 < size < MAX_ARCHIVE, "release archive exceeds the supported asset size")
    return {"sha256": digest_file(target), "size": size}


def build(args):
    version = VERSION.fullmatch(args.version)
    require(version, "use a fixed server release version")
    require(SOURCE.fullmatch(args.source) and SHA256.fullmatch(args.pin),
            "invalid source commit or public key pin")
    head = subprocess.check_output(["git", "rev-parse", "--verify", "HEAD^{commit}"],
                                   cwd=ROOT, text=True).strip()
    require(head == args.source, "signing checkout does not match the requested source")
    run_id, attempt = version.groups()
    # Production mode is tied to this workflow's build attempt. A synthetic
    # test may create an additional version to exercise the upgrade path.
    if not args.test_arch:
        require(os.environ.get("GITHUB_ACTIONS") == "true"
                and os.environ.get("GITHUB_RUN_ID") == run_id
                and os.environ.get("GITHUB_RUN_ATTEMPT") == attempt
                and os.environ.get("GITHUB_SHA") == args.source,
                "production signing requires the matching GitHub Actions build")
    selected = (args.test_arch,) if args.test_arch else ARCHITECTURES
    output = args.output.absolute()
    require(not output.exists() and not output.is_symlink(), "choose a new release output directory")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".server-sign-", dir=output.parent) as temporary:
        work = Path(temporary)
        # Complete all input validation before applying the release key.
        accepted = {}
        for architecture in selected:
            source_dir = args.input / architecture
            require(source_dir.is_dir() and not source_dir.is_symlink(), "missing preview architecture")
            metadata = read_preview_metadata(
                source_dir / "preview.json", args.version, args.source, architecture, run_id, attempt
            )
            directory = work / architecture
            extract_preview(source_dir / f"zapime-server-preview-{architecture}.tar.gz", directory, metadata)
            verify_runtime(directory, metadata, args.version, args.source, architecture, bool(args.test_arch))
            accepted[architecture] = directory
        delivery = work / "release"
        delivery.mkdir(mode=0o700)
        public = delivery / "release-public.pem"
        # Require an RSA signing key as used by the runtime bootstrap.
        subprocess.run(["openssl", "rsa", "-in", str(args.key), "-check", "-noout"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        subprocess.run(["openssl", "pkey", "-in", str(args.key), "-pubout", "-out", str(public)], check=True)
        require(digest_file(public) == args.pin, "release signing key does not match the pinned public key")
        archives = {}
        for architecture in ARCHITECTURES:
            if architecture not in accepted:
                # Test-only explicit placeholder. Production validated both
                # architectures before it reached this point.
                archives[architecture] = {"sha256": "0" * 64, "size": 1}
                continue
            archives[architecture] = package_release(
                accepted[architecture], delivery, public, args.key, architecture
            )
        manifest = delivery / "server.json"
        signature = delivery / "server.sig"
        manifest.write_bytes(canonical_json({
            "format": 1, "version": args.version, "source": args.source, "archives": archives,
        }))
        sign(args.key, manifest, signature)
        verify_signature(public, signature, manifest)
        template = git_blob(args.source, "deploy/release.sh")
        for token, replacement in (
            (b"@SERVER_VERSION@", args.version.encode()), (b"@SERVER_KEY_SHA256@", args.pin.encode())
        ):
            require(template.count(token) == 1, "installer template must contain each release placeholder once")
            template = template.replace(token, replacement)
        (delivery / "install.sh").write_bytes(template)
        require(not output.exists() and not output.is_symlink(), "release output appeared during signing")
        delivery.rename(output)
    print(f"Validated and signed server release {args.version} for {', '.join(selected)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--version", required=True)
    parser.add_argument("--source", required=True)
    parser.add_argument("--key", required=True, type=Path)
    parser.add_argument("--pin", required=True)
    parser.add_argument("--test-arch", choices=ARCHITECTURES)
    try:
        build(parser.parse_args())
    except (OSError, ValueError, EOFError, BadZipFile, subprocess.CalledProcessError, tarfile.TarError) as error:
        parser.exit(1, f"Server release signing failed: {error}\n")


if __name__ == "__main__":
    main()
