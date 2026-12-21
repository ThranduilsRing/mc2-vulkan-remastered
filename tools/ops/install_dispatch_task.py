#!/usr/bin/env python3
"""Idempotent: (re)create the on-demand per-user scheduled task `mc2-dispatch` (owner 12-13 10:12).
  py -3 tools/ops/install_dispatch_task.py [--cmd once --mode launch]   default args: once --mode launch; `--cmd status` proves the plumbing
Runs as the current interactive user, only while logged on (no stored password), NO trigger (started by `schtasks /Run /TN mc2-dispatch`, which
dispatch.py does when the ClaudeWatch service has no CLI login), windowless (pyw), cwd A:/Games/mc2-maintools, output appended to D:/mc2-tmp/dispatch-task.log."""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from xml.sax.saxutils import escape

TASK = "mc2-dispatch"
ROOT = "A:/Games/mc2-maintools"  # drive-path: ok
LOG = "D:/mc2-tmp/dispatch-task.log"  # drive-path: ok


def task_xml(args: list[str], user: str, pyw: str) -> str:
    argline = f"-3 {ROOT}/tools/ops/dispatch.py --log {LOG} " + " ".join(args)
    return f"""<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.4" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo><Description>MC2 dispatcher: start queued lanes as the logged-in user (on demand only; ClaudeWatch triggers it).</Description></RegistrationInfo>
  <Triggers/>
  <Principals><Principal id="Author"><UserId>{escape(user)}</UserId><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <AllowHardTerminate>true</AllowHardTerminate><StartWhenAvailable>false</StartWhenAvailable><AllowStartOnDemand>true</AllowStartOnDemand>
    <Enabled>true</Enabled><Hidden>true</Hidden><ExecutionTimeLimit>PT30M</ExecutionTimeLimit><Priority>7</Priority>
  </Settings>
  <Actions Context="Author"><Exec><Command>{escape(pyw)}</Command><Arguments>{escape(argline)}</Arguments><WorkingDirectory>{escape(ROOT)}</WorkingDirectory></Exec></Actions>
</Task>
"""


def install(args: list[str], run=subprocess.run) -> int:
    user = os.environ.get("USERDOMAIN", "") + "\\" + os.environ.get("USERNAME", "")
    pyw = shutil.which("pyw") or str(Path(sys.executable).with_name("pythonw.exe"))
    Path(LOG).parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile("w", suffix=".xml", delete=False, encoding="utf-16") as f:
        f.write(task_xml(args, user, pyw))
    try:
        r = run(["schtasks", "/Create", "/F", "/TN", TASK, "/XML", f.name], capture_output=True, text=True)
        print((r.stdout + r.stderr).strip())
        return r.returncode
    finally:
        os.unlink(f.name)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cmd", nargs=argparse.REMAINDER, default=["once", "--mode", "launch"])
    sys.exit(install(ap.parse_args().cmd))
