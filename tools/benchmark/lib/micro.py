# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Runs the Google Benchmark microbenchmarks in the `micro` binary, for timings and
allocation counts.
"""
import json
import os
import subprocess
import tempfile
from typing import Any, Optional

from lib.results import Results

# Google Benchmark measures allocations in a run of its own, of this many iterations, or
# fewer if the timed run had fewer. The count isn't in its output, but bytes per
# iteration have to be derived from it. See benchmark_runner.cc in Google Benchmark.
MEMORY_RUN_MAX_ITERATIONS = 16

_TIME_UNIT_NS = {'ns': 1.0, 'us': 1e3, 'ms': 1e6, 's': 1e9}


def _parse_benchmark_entry(entry: dict[str, Any], results: Results) -> Optional[dict[str, float]]:
    """
    Converts one entry of Google Benchmark's JSON output into our metrics, or records a
    failure and returns None if the benchmark reported an error.
    """
    name = entry['name']
    if entry.get('error_occurred'):
        results.add_failure('micro', name, entry.get('error_message') or 'benchmark reported an error')
        return None

    scale = _TIME_UNIT_NS[entry.get('time_unit', 'ns')]
    metrics: dict[str, float] = {
        'real_time': entry['real_time'] * scale,
        'cpu_time': entry['cpu_time'] * scale,
    }

    # Present only when a memory manager is registered, which micro always does
    if 'allocs_per_iter' in entry:
        memory_iterations = min(MEMORY_RUN_MAX_ITERATIONS, int(entry['iterations']))
        metrics['allocs'] = float(entry['allocs_per_iter'])
        metrics['allocated_bytes'] = float(entry['total_allocated_bytes']) / memory_iterations
        # Google Benchmark reports 0 when nothing measured the peak
        if entry.get('max_bytes_used', 0) > 0:
            metrics['peak_heap'] = float(entry['max_bytes_used'])
    return metrics


def _read_benchmark_json(path: str) -> list[dict[str, Any]]:
    with open(path, encoding='utf-8') as f:
        data = json.load(f)
    # Skip aggregates (mean, median, ...) that --benchmark_repetitions adds
    return [b for b in data.get('benchmarks', []) if b.get('run_type', 'iteration') == 'iteration']


def run_native(micro: str, filter_regex: Optional[str], extra_args: list[str], results: Results):
    # --benchmark_out truncates its file, so give every invocation its own
    with tempfile.TemporaryDirectory(prefix='dd-benchmark-micro-') as tmp:
        out_path = os.path.join(tmp, 'micro.json')
        cmd = [micro, f'--benchmark_out={out_path}', '--benchmark_out_format=json']
        if filter_regex:
            cmd.append(f'--benchmark_filter={filter_regex}')
        cmd += extra_args

        print(f'Running {" ".join(cmd)}', flush=True)
        process = subprocess.run(cmd)
        if process.returncode != 0 or not os.path.isfile(out_path):
            results.add_failure('micro', '*', f'micro exited with status {process.returncode}')
            return

        # Google Benchmark exits with 0 even when nothing ran, e.g. when no benchmark
        # matches the filter, leaving the output file empty
        if os.path.getsize(out_path) == 0:
            results.add_failure('micro', '*', 'micro ran no benchmarks (does the filter match any?)')
            return
        try:
            entries = _read_benchmark_json(out_path)
        except (OSError, json.JSONDecodeError) as e:
            results.add_failure('micro', '*', f'micro produced an unreadable result: {e}')
            return

        # Every entry was an aggregate, e.g. with --benchmark_report_aggregates_only
        if not entries:
            results.add_failure('micro', '*', 'micro produced no iteration results')
            return

        for entry in entries:
            metrics = _parse_benchmark_entry(entry, results)
            if metrics is not None:
                results.add_result('micro', entry['name'], metrics, iterations=int(entry['iterations']))
