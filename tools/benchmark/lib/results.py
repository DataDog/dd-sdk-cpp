# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
The results file that every tools/benchmark subcommand writes, and that compare and
upload read:

    {
      "format": 1,
      "env": {"mode": "native", "platform": "linux", "arch": "x86_64", ...},
      "results": [
        {"suite": "micro", "name": "Core.StartStop", "run": null,
         "metrics": {"real_time": 351000.0, "allocs": 52.0, ...}},
        {"suite": "scenario", "name": "logging", "run": "baseline", "params": {...},
         "metrics": {"cpu_time": ..., "usage.cpu_time": ...},
         "samples": {"cpu_time": [...], ...}},
        {"suite": "size", "name": "logging", "run": null,
         "metrics": {"binary_size": 61440.0}, "details": {...}},
        ...
      ],
      "overhead": [
        {"suite": "scenario", "name": "logging",
         "metrics": {"cpu_time": {"delta": ..., "ci_low": ..., "ci_high": ...}}}
      ],
      "failures": [{"suite": "scenario", "name": "logging", "run": "baseline", "error": "..."}]
    }

`env.mode` is "native", or "callgrind" when the benchmarks ran under Callgrind, in which
case results hold only instruction counts. `run` is "baseline" or "instrumented" for
scenarios, and null for other suites. A
scenario's `metrics` hold the median of its `samples`, as do a microbenchmark's when it
ran more than once (with --benchmark_repetitions). Durations are in nanoseconds and
sizes in bytes.
"""
import json
import os
from dataclasses import dataclass, field
from typing import Any, Optional

FORMAT_VERSION = 1

# Details of the environment that a Callgrind results file must share with the native one
# it's used with, so that both describe the same build of the same revision. The machine
# may differ, since instruction counts don't depend on it.
SAME_BUILD_ENV = ('git_commit', 'build_config', 'sdk_version', 'compiler', 'platform', 'arch')


@dataclass
class Results:
    env: dict[str, Any]
    results: list[dict[str, Any]] = field(default_factory=list)
    overhead: list[dict[str, Any]] = field(default_factory=list)
    failures: list[dict[str, Any]] = field(default_factory=list)

    def add_result(self, suite: str, name: str, metrics: dict[str, float], run: Optional[str] = None, **extra: Any):
        self.results.append({'suite': suite, 'name': name, 'run': run, 'metrics': metrics, **extra})

    def add_failure(self, suite: str, name: str, error: str, run: Optional[str] = None):
        self.failures.append({'suite': suite, 'name': name, 'run': run, 'error': error})

    def merge(self, other: 'Results'):
        self.results.extend(other.results)
        self.overhead.extend(other.overhead)
        self.failures.extend(other.failures)

    def to_json(self) -> dict[str, Any]:
        return {
            'format': FORMAT_VERSION,
            'env': self.env,
            'results': self.results,
            'overhead': self.overhead,
            'failures': self.failures,
        }


def save_results(results: Results, path: str):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(results.to_json(), f, indent=2)
        f.write('\n')


def load_results(path: str) -> Results:
    with open(path, encoding='utf-8') as f:
        data = json.load(f)
    if data.get('format') != FORMAT_VERSION:
        raise RuntimeError(f'{path}: unsupported results format {data.get("format")!r}')
    return Results(data['env'], data['results'], data.get('overhead', []), data.get('failures', []))


def check_same_build(native: 'Results', callgrind: 'Results', native_name: str, callgrind_name: str):
    """
    Raises RuntimeError unless `native` comes from a native run and `callgrind` from a
    Callgrind run of the same build. `native_name` and `callgrind_name` identify the two
    files in the error, e.g. by the command-line arguments that named them.
    """
    if native.env.get('mode') != 'native':
        raise RuntimeError(f'{native_name} must come from a native run')
    if callgrind.env.get('mode') != 'callgrind':
        raise RuntimeError(f'{callgrind_name} must come from a Callgrind run')
    if native.env.get('git_commit', 'unknown') == 'unknown':
        raise RuntimeError(f'{native_name} has no commit, so it can\'t be matched with {callgrind_name}')

    mismatches = [key for key in SAME_BUILD_ENV if native.env.get(key) != callgrind.env.get(key)]
    if mismatches:
        details = ', '.join(f'{key} {native.env.get(key)!r} != {callgrind.env.get(key)!r}' for key in mismatches)
        raise RuntimeError(f'{callgrind_name} comes from a different build than {native_name}: {details}')
