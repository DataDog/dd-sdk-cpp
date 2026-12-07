# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Measures the size that the SDK adds to an executable, by comparing the stripped size of
each size probe that benchmarks/CMakeLists.txt builds (Core alone, each feature, and the
typical features) with that of the baseline probe, which doesn't use the SDK.
"""
import os
import shutil
import subprocess
import tempfile
from typing import Optional

from lib.build import Build
from lib.results import Results


def _stripped_size(path: str, strip: Optional[str], tmp: str) -> int:
    """Returns the size of `path` after stripping a copy of it."""
    # Without a strip tool (as on Windows, where debug info is in separate PDB files),
    # the file is measured as is
    if not strip:
        return os.path.getsize(path)

    copy = os.path.join(tmp, os.path.basename(path))
    shutil.copyfile(path, copy)
    subprocess.run([strip, copy], check=True, capture_output=True)
    return os.path.getsize(copy)


def measure_size(build: Build, results: Results):
    strip = build.manifest.get('strip') or None
    probes = build.size_probes()

    with tempfile.TemporaryDirectory(prefix='dd-benchmark-size-') as tmp:
        try:
            sizes = {name: _stripped_size(path, strip, tmp) for name, path in probes.items()}
        except subprocess.CalledProcessError as e:
            results.add_failure('size', 'sdk', f'{e.cmd[0]} failed: {e.stderr.decode(errors="replace").strip()}')
            return

    baseline_size = sizes.pop('baseline')
    for name, size in sizes.items():
        results.add_result(
            'size', name,
            {'binary_size': float(size - baseline_size)},
            details={'baseline_executable': baseline_size, 'executable': size},
        )
