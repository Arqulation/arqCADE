#!/usr/bin/env python3
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later
"""run.py HOST [NAME=VALUE ...]: the check of real sets (realsets.py) as an arqlab job on one of its machines, and
the report brought back beside this file, in report-HOST.

  SETS=/path      the folder of sets there (without it, the job looks below the usual roms folders)
  MAME=/path      MAME there (without it, the job looks for one, and runs only arqCADE if there is none)
  CORES=4         how many cores to take, with a set on each
  ONLY=a,b        only these sets
  LOOK=1          only says which folders of sets and which MAME are there

Ctrl-C stops the watching, not the job: arqlab goes on with it, and the same command picks it up."""
import os, re, shutil, subprocess, sys, time

here = os.path.dirname(os.path.abspath(__file__))
hosts = [a for a in sys.argv[1:] if "=" not in a]
env = dict(a.split("=", 1) for a in sys.argv[1:] if "=" in a)
if len(hosts) != 1 or hosts[0].startswith("-") or set(env) - {"SETS", "MAME", "CORES", "ONLY", "LOOK"}:
    sys.exit(__doc__)
host, cores = hosts[0], int(env.pop("CORES", 4))
places = [os.environ.get("ARQLAB", ""), shutil.which("arqlab") or ""] + [os.path.expanduser(p + "/arqlab") for p in (
    "~/.local/bin", "~/bin", "~/Arqulators/tools/arqlab", "~/arqSAT/arqulators/tools/arqlab")]
lab = next((p for p in places if p and os.access(p, os.X_OK) and os.path.isfile(p)), "") or sys.exit("no arqlab found: name it with ARQLAB=/path before the command")


def ask(*what):
    done = subprocess.run([lab, *what], capture_output=True, text=True, errors="replace", env=dict(os.environ, ARQLAB_OWNER="arqCADE"))
    return done.returncode, (done.stdout + done.stderr).strip()


def about(job):
    code, text = ask("show", job)
    return dict(re.findall(r"^(\w+) +(.*)$", text, re.M)) if code == 0 else {}


mark = "%s/.job-%s%s" % (here, host, "-look" if "LOOK" in env else "")
job = open(mark).read().strip() if os.path.exists(mark) else ""
if not about(job).get("state") if job else True:
    parts = ["arcrun-x86_64", "arcrun-aarch64", "realsets.py", "apart.py", "mameframes.lua", "names.txt", "job.sh"]
    command = ["submit", "--host", host, "-n", "arqCADE, CPS1 sets", "-c", str(1 if "LOOK" in env else cores), "--mem", "%dG" % (1 + cores // 2), "-t", "3h",
               "--fetch", "report/*", "--env", "JOBS=%d" % cores]
    for part in parts:
        command += ["--put", "%s/%s" % (here, part)]
    for name, value in env.items():
        command += ["--env", "%s=%s" % (name, value)]
    code, text = ask(*command, "--", "sh", "job.sh")
    number = re.search(r"(\d+)\s*$", text)
    if code or not number:
        sys.exit("arqlab didn't take the job:\n" + text)
    job = number.group(1)
    with open(mark, "w") as f:
        f.write(job)
print("arqlab job %s on %s" % (job, host), flush=True)
seen, lost = 0, 0
while True:
    now = about(job)
    state = now.get("state", "")
    lost = 0 if state else lost + 1
    if lost > 30:
        sys.exit("arqlab says nothing about job %s any more" % job)
    if state and state != "queued":
        lines = [line for line in ask("log", job)[1].splitlines() if not line.startswith("#")]
        for line in lines[seen:]:
            print("  " + line, flush=True)
        seen = max(seen, len(lines))
        if state != "running":
            break
    time.sleep(5)
os.remove(mark)
results = os.path.join(now.get("results") or os.path.expanduser("~/.local/share/arqlab/jobs/" + job), "report")
if os.path.exists(results + "/report.md"):
    shutil.copytree(results, "%s/report-%s" % (here, host), dirs_exist_ok=True)
    print("%s: the report is %s/report-%s/report.md" % (state, here, host))
else:
    print("%s, with no report. %s" % (state, now.get("note", "")))
