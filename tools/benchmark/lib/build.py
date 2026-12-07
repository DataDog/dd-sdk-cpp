# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Locates the benchmark binaries in a CMake build directory, using the manifest that
benchmarks/CMakeLists.txt generates, and describes the environment that results are
tagged with.
"""
import datetime
import glob
import json
import os
import platform
import subprocess
from dataclasses import dataclass
from typing import Any, Optional


@dataclass
class Build:
    manifest: dict[str, Any]

    def binary(self, key: str) -> Optional[str]:
        path = self.manifest.get(key)
        if path is None:
            return None
        if not os.path.isfile(path):
            raise RuntimeError(f'{key} has not been built: {path} does not exist (build the benchmarks first)')
        return path

    def size_probes(self) -> dict[str, str]:
        """
        Returns the path of each size probe, by name. The probe named 'baseline' doesn't
        use the SDK.
        """
        probes = self.manifest['size_probes']
        for name, path in probes.items():
            if not os.path.isfile(path):
                raise RuntimeError(f'size probe {name} has not been built: {path} does not exist (build the benchmarks first)')
        return probes


def load_build(build_dir: str, config: Optional[str]) -> Build:
    """
    Loads the manifest for `config` from `build_dir`. If `config` is None, the build
    directory must contain exactly one manifest, as a single-config build does.
    """
    manifest_dir = os.path.join(build_dir, 'benchmarks')
    if config:
        paths = [os.path.join(manifest_dir, f'manifest-{config}.json')]
    else:
        paths = sorted(glob.glob(os.path.join(manifest_dir, 'manifest-*.json')))

    if not paths or not os.path.isfile(paths[0]):
        raise RuntimeError(f'No benchmark manifest in {manifest_dir}: configure {build_dir} with -DDD_BUILD_BENCHMARKS=ON')
    if len(paths) > 1:
        configs = ', '.join(os.path.basename(p)[len('manifest-'):-len('.json')] for p in paths)
        raise RuntimeError(f'{build_dir} has several configurations ({configs}): choose one with --config')

    with open(paths[0], encoding='utf-8') as f:
        return Build(json.load(f))


def _normalize_platform(system: str) -> str:
    return {'Darwin': 'macos', 'Linux': 'linux', 'Windows': 'windows'}.get(system, system.lower())


def _normalize_arch(processor: str) -> str:
    processor = processor.lower()
    if processor in ('aarch64', 'arm64'):
        return 'arm64'
    if processor in ('x86_64', 'amd64', 'x64'):
        return 'x86_64'
    return processor


def _git(source_dir: str, *args: str) -> Optional[str]:
    try:
        result = subprocess.run(['git', '-C', source_dir, *args], capture_output=True, text=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    return result.stdout.strip() or None


def describe_environment(build: Build, branch: Optional[str], callgrind: bool) -> dict[str, Any]:
    """
    Returns the details of the machine and build that results are tagged with. `branch`
    overrides the branch that the source directory has checked out; CI checkouts are
    often detached, so CI passes the branch explicitly. `callgrind` records whether the
    benchmarks run under Callgrind, which changes the metrics that results hold.
    """
    m = build.manifest
    source_dir = m['source_dir']
    return {
        'platform': _normalize_platform(m['system']),
        'arch': _normalize_arch(m['processor'] or platform.machine()),
        'mode': 'callgrind' if callgrind else 'native',
        'build_config': m['build_config'],
        'sdk_version': m['sdk_version'],
        'compiler': m['compiler'],
        'git_branch': branch or _git(source_dir, 'rev-parse', '--abbrev-ref', 'HEAD') or 'unknown',
        'git_commit': _git(source_dir, 'rev-parse', 'HEAD') or 'unknown',
        'num_cores': os.cpu_count() or 0,
        'timestamp': datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds'),
    }
