#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Publish exactly one verified pair of signed server archives."""
from hashlib import file_digest
import json
import os
from pathlib import Path
import re
import subprocess
import sys


REPO = "ForceMind/ZapIME"
ASSETS = {"install.sh", "server.json", "server.sig", "release-public.pem",
          "zapime-server-amd64.tar.gz", "zapime-server-arm64.tar.gz"}


def check(condition, message):
    if not condition:
        raise SystemExit(message)


def api(path, method="GET", **payload):
    command = ["gh", "api", "--method", method, f"repos/{REPO}/{path}"]
    if payload:
        command.extend(["--input", "-"])
    return json.loads(subprocess.check_output(command, input=json.dumps(payload).encode() if payload else None))


def digest(file):
    with file.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def verify_assets(release, expected, tag, draft):
    check(release["tag_name"] == tag and release["draft"] is draft and not release["prerelease"],
          "Unexpected release or publication state")
    assets = release["assets"]
    actual = {item["name"]: (item["size"], item["digest"]) for item in assets if item["state"] == "uploaded"}
    check(len(assets) == len(expected) and actual == expected, "GitHub release asset verification failed")


def publish(directory):
    env = os.environ
    source, version = env["GITHUB_SHA"], env["RELEASE_VERSION"]
    pin = env["RELEASE_PIN"]
    check(env.get("GITHUB_ACTIONS") == "true" and env["GITHUB_REPOSITORY"] == REPO
          and env["GITHUB_REF"] == "refs/heads/server-releases"
          and env["GITHUB_EVENT_NAME"] == "workflow_dispatch"
          and version == f"0.1.0-server.{env['GITHUB_RUN_ID']}.{env['GITHUB_RUN_ATTEMPT']}"
          and re.fullmatch(r"0\.1\.0-server\.[1-9]\d*\.[1-9]\d*", version)
          and re.fullmatch(r"[0-9a-f]{40}", source), "Not an approved manual release context")
    tag = "server-v" + version
    check({item.name for item in directory.iterdir()} == ASSETS, "Unexpected release assets")
    check(all((directory / name).is_file() and not (directory / name).is_symlink() for name in ASSETS),
          "Invalid output type")
    expected = {name: ((directory / name).stat().st_size, "sha256:" + digest(directory / name)) for name in ASSETS}
    check(expected["release-public.pem"][1] == "sha256:" + pin, "Incorrect signing key")
    subprocess.run(["openssl", "dgst", "-sha256", "-verify", "release-public.pem",
                    "-signature", "server.sig", "server.json"], cwd=directory, check=True)
    manifest = json.loads((directory / "server.json").read_bytes())
    check(manifest["source"] == source and manifest["version"] == version and manifest["format"] == 1,
          "Wrong source or version")
    for arch in ("amd64", "arm64"):
        info = manifest["archives"][arch]
        check(expected[f"zapime-server-{arch}.tar.gz"] == (info["size"], "sha256:" + info["sha256"]),
              "Signed archive does not match the build")
    script = subprocess.check_output(["git", "show", f"{source}:deploy/release.sh"])
    check(script.replace(b"@SERVER_VERSION@", version.encode()).replace(b"@SERVER_KEY_SHA256@", pin.encode())
          == (directory / "install.sh").read_bytes(), "Installer differs from the tested template")
    check(api("branches/server-releases")["commit"]["sha"] == source, "Release branch changed")
    check(not api("git/matching-refs/tags/" + tag), "This release tag is already in use")
    check(all(r["tag_name"] != tag for r in api("releases?per_page=100")), "Release already exists")
    api("git/refs", "POST", ref="refs/tags/" + tag, sha=source)
    url = f"https://github.com/{REPO}/releases/download/{tag}/install.sh"
    notes = f"""Linux amd64 / arm64 · 服务端、PostgreSQL 和 Caddy 预编译镜像

在服务器的交互式 Bash 中安装，默认通过 gh-proxy.com 下载已签名资产，失败回源。需要直连时在末尾追加 --direct。

```bash
bash <(curl -fsSL {url})
```

已安装此系列正式版后使用 `sudo zapime update`。请单独保管配置、控制台主密钥和成套备份。

- 发布公钥 SHA-256 `{pin}`
- 安装入口 SHA-256 `{expected["install.sh"][1][7:]}`
- [对应源码与构建脚本](https://github.com/{REPO}/tree/{source})
- [双架构构建与空机验收](https://github.com/{REPO}/actions/runs/{env["GITHUB_RUN_ID"]})
"""
    release = api("releases", "POST", tag_name=tag, target_commitish=source, draft=True,
                  prerelease=False, name="ZapIME Server " + version, body=notes)
    path = f"releases/{int(release['id'])}"
    check(release["draft"] and release["tag_name"] == tag, "Could not create draft")
    subprocess.run(["gh", "release", "upload", tag, "--repo", REPO,
                    *(str(directory / name) for name in sorted(ASSETS))], check=True)
    verify_assets(api(path), expected, tag, True)
    check(api("git/ref/tags/" + tag)["object"]["sha"] == source, "Tag moved")
    api(path, "PATCH", draft=False, make_latest="false")
    final = api(path)
    verify_assets(final, expected, tag, False)
    print("Published and verified", final["html_url"])


if __name__ == "__main__":
    publish(Path(sys.argv[1]).resolve(strict=True))
