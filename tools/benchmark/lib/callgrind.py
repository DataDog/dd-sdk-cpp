# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Reads the profile dumps that Callgrind, Valgrind's instruction-counting tool, writes
when a benchmark binary asks it to with CALLGRIND_DUMP_STATS_AT.
"""
import glob
import os
import re
import shutil

# A dump's header has several "desc:" lines, such as "desc: I1 cache:"; the one that
# records why the dump was written holds the label that the binary passed to
# CALLGRIND_DUMP_STATS_AT, as in "desc: Trigger: Client Request: phase=usage". The
# instructions counted since the previous dump are in the "totals:" line at the end of
# the dump. The "summary:" line in its header can be 0 when instrumentation starts
# later in the run (--instr-atstart=no), so it isn't used.
_DUMP_TRIGGER = re.compile(r'^desc: Trigger: (?:Client Request: )?(?P<label>.+?)\s*$')
_DUMP_TOTALS = re.compile(r'^totals: (?P<count>\d+)')


def require_valgrind():
    """Raises RuntimeError if valgrind isn't on the PATH."""
    if shutil.which('valgrind') is None:
        raise RuntimeError('valgrind is not installed or not on PATH')


def callgrind_command(out_dir: str) -> list[str]:
    """
    Returns the command-line prefix that runs a binary under Callgrind, writing its
    dumps to `out_dir` as callgrind.out.<n>.
    """
    return ['valgrind', '--tool=callgrind', f'--callgrind-out-file={os.path.join(out_dir, "callgrind.out")}']


def read_dumps(out_dir: str) -> list[tuple[str, int]]:
    """
    Returns the label and instruction count of every dump in `out_dir`. The dump that
    Callgrind writes at exit is labeled with its trigger, such as "Program termination",
    so callers match the labels they expect and ignore the rest.
    """
    dumps = []
    for path in sorted(glob.glob(os.path.join(out_dir, 'callgrind.out*'))):
        label = None
        total = None
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                if label is None and (match := _DUMP_TRIGGER.match(line)):
                    label = match['label']
                elif match := _DUMP_TOTALS.match(line):
                    total = int(match['count'])
        if label is not None and total is not None:
            dumps.append((label, total))
    return dumps
