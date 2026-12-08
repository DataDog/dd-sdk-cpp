# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
The results file that every tools/benchmark subcommand writes:

    {
      "format": 1,
      "env": {"mode": "native", "platform": "linux", "arch": "x86_64", ...},
      "results": [
        {"suite": "micro", "name": "Core.StartStop", "run": null,
         "metrics": {"real_time": 351000.0, "allocs": 52.0, ...}},
        {"suite": "scenario", "name": "logging", "run": "baseline", "params": {...},
         "metrics": {"cpu_time": ..., "usage.cpu_time": ...},
         "samples": {"cpu_time": [...], ...}},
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
scenario's `metrics` hold the median of its `samples`. Durations are in nanoseconds and
sizes in bytes.
"""
import json
import os
from dataclasses import dataclass, field
from typing import Any, Optional

FORMAT_VERSION = 1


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
