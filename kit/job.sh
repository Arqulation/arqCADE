#!/bin/sh
# Copyright (c) 2026 Magnominus
#
# SPDX-License-Identifier: GPL-2.0-or-later

# What run.py has arqlab run, in the job's own folder. It reads the sets where they are and writes nothing beside them.
export HOME=/nonexistent TMPDIR="$PWD/tmp"
ulimit -c 0
mkdir -p tmp report
chmod +x arcrun-*
command -v python3 > /dev/null || { echo "STOP: no Python 3 on this machine"; exit 4; }
[ -n "$LOOK" ] && ONLY=none
exec python3 -u realsets.py ${SETS:+"$SETS"} ${MAME:+--mame "$MAME"} ${ONLY:+--only "$ONLY"} --jobs "${JOBS:-2}" --out report
