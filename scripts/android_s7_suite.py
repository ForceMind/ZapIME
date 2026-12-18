# SPDX-License-Identifier: GPL-3.0-only
"""Share only the two public origins within one ephemeral emulator job."""
from contextlib import ExitStack
import json
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile

import android_a3_modern_oidc as modern
import android_builtin_login as builtin
import android_native_sites as native
from android_sync_https_smoke import Adb, Rejected, require


def main(api):
    report = {"cleanup": {}, "status": "FAIL", "api": api}
    try:
        require(api in (35, 36), "stock_modern_emulator_required")
        adb = Adb([str(shutil.which("adb")), "-s", "emulator-5554"])
        modern.guard(adb, api)
        with tempfile.TemporaryDirectory(prefix="s7-https-") as tmp, ExitStack() as stack:
            with socket.socket() as one, socket.socket() as two:
                one.bind(("127.0.0.1", 0))
                two.bind(("127.0.0.1", 0))
                ports = one.getsockname()[1], two.getsockname()[1]
            # Previously five independent hostnames with three attempts each.
            # Keep the same total ceiling and stop immediately on rate limiting.
            pair = []
            for port, role in zip(ports, ("login", "return")):
                remaining = 15 - sum(s["attempts"] for s in report.get("tunnel_setup", {}).values())
                origin = stack.enter_context(modern.tunnel(Path(tmp), port, role, report,
                                                           attempts=min(8, remaining)))
                require(all(origin != address for _, address in pair), "temporary_hosts_not_distinct")
                pair.append((port, origin))
            # Each case owns fresh signing material, backend, schema and app install.
            for label, test in (("oidc", modern.main), ("builtin", builtin.main), ("dual", native.main)):
                modern.guard(adb, api)
                report[label] = "PASS" if test(pair) == 0 else "FAIL"
        require(len(report["cleanup"]) == 4 and all(report["cleanup"].values()), "pair_cleanup")
        require(all(report[label] == "PASS" for label in ("oidc", "builtin", "dual")), "case_failure")
        report["status"] = "PASS"
    except Rejected as failure:
        report["failure"] = str(failure)
    except (OSError, ValueError, subprocess.TimeoutExpired) as failure:
        report["failure"] = type(failure).__name__
    finally:
        print(json.dumps(report))
        (modern.OUTPUT / "s7-suite.json").write_text(json.dumps(report))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main(int(sys.argv[1])))
