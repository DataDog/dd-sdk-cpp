# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Runs the Google Benchmark microbenchmarks in the `micro` binary, either natively, for
timings and allocation counts, or under Callgrind, for instruction counts.
"""
import concurrent.futures
import json
import os
import re
import statistics
import subprocess
import tempfile
from typing import Any, Optional

from lib.callgrind import callgrind_command, read_dumps, require_valgrind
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


def _add_repeated_result(
    name: str, repetitions: list[dict[str, float]], iterations: int, results: Results
):
    """
    Records one benchmark's result. With more than one repetition, each metric is the
    median of its repetitions, which are kept in `samples`, as for a scenario's result.
    """
    if len(repetitions) == 1:
        results.add_result('micro', name, repetitions[0], iterations=iterations)
        return

    samples: dict[str, list[float]] = {}
    for metrics in repetitions:
        for metric, value in metrics.items():
            samples.setdefault(metric, []).append(value)
    medians = {metric: statistics.median(values) for metric, values in samples.items()}
    results.add_result('micro', name, medians, iterations=iterations, samples=samples)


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

        # With --benchmark_repetitions, each benchmark has an entry per repetition; record
        # one result per benchmark, so that no repetition hides the others
        by_name: dict[str, list[dict[str, float]]] = {}
        iterations: dict[str, int] = {}
        for entry in entries:
            metrics = _parse_benchmark_entry(entry, results)
            if metrics is not None:
                by_name.setdefault(entry['name'], []).append(metrics)
                iterations.setdefault(entry['name'], int(entry['iterations']))
        for name, repetitions in by_name.items():
            _add_repeated_result(name, repetitions, iterations[name], results)


def list_benchmarks(micro: str, filter_regex: Optional[str]) -> list[str]:
    cmd = [micro, '--benchmark_list_tests']
    if filter_regex:
        cmd.append(f'--benchmark_filter={filter_regex}')
    output = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
    return [line.strip() for line in output.splitlines() if line.strip()]


# CallgrindProfilerManager labels each benchmark's dump "<name> iterations=<n>"
_MICRO_DUMP_LABEL = re.compile(r'^(?P<name>.+?) iterations=(?P<iterations>\d+)$')


def _run_one_under_callgrind(micro: str, name: str, iterations: int) -> tuple[Optional[dict[str, float]], Results]:
    """
    Runs one benchmark, alone in its process, under Callgrind. Returns its instruction
    count per iteration (or None) and a Results holding any failures. Valgrind distorts
    timings and memory use, and allocation counts duplicate the native run's, so
    instructions are the only metric recorded.
    """
    results = Results(env={})
    with tempfile.TemporaryDirectory(prefix='dd-benchmark-callgrind-') as tmp:
        out_path = os.path.join(tmp, 'micro.json')
        cmd = [
            *callgrind_command(tmp), '--instr-atstart=no',
            micro,
            f'--benchmark_filter=^{re.escape(name)}$',
            f'--benchmark_min_time={iterations}x',
            f'--benchmark_out={out_path}', '--benchmark_out_format=json',
        ]
        process = subprocess.run(cmd, capture_output=True, text=True)
        if process.returncode != 0 or not os.path.isfile(out_path):
            stderr_tail = '\n'.join(process.stderr.splitlines()[-20:])
            results.add_failure('micro', name, f'exited with status {process.returncode} under Callgrind:\n{stderr_tail}')
            return None, results

        try:
            entries = _read_benchmark_json(out_path)
        except (OSError, json.JSONDecodeError) as e:
            results.add_failure('micro', name, f'produced an unreadable result under Callgrind: {e}')
            return None, results
        if len(entries) != 1:
            results.add_failure('micro', name, f'expected one result under Callgrind, got {len(entries)}')
            return None, results
        if entries[0].get('error_occurred'):
            results.add_failure('micro', name, entries[0].get('error_message') or 'benchmark reported an error')
            return None, results

        dumps = [(match, total) for label, total in read_dumps(tmp) if (match := _MICRO_DUMP_LABEL.match(label))]
        if len(dumps) != 1:
            results.add_failure('micro', name, f'expected one labelled Callgrind dump, found {len(dumps)} (was micro built with the Valgrind headers available?)')
            return None, results
        match, instructions = dumps[0]
        return {'instructions': instructions / int(match['iterations'])}, results


def run_callgrind(micro: str, filter_regex: Optional[str], iterations: int, jobs: int, results: Results):
    """
    Runs each benchmark in its own process under Callgrind, `jobs` at a time, for a fixed
    `iterations` count. A process per benchmark isolates failures, and keeps one
    benchmark's allocator state from affecting another's counts.
    """
    require_valgrind()
    names = list_benchmarks(micro, filter_regex)

    # With nothing to run, there would be no results, and no failure to report
    if not names:
        results.add_failure('micro', '*', 'no microbenchmarks to run (does the filter match any?)')
        return
    print(f'Running {len(names)} microbenchmark(s) under Callgrind, {jobs} at a time', flush=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = {name: pool.submit(_run_one_under_callgrind, micro, name, iterations) for name in names}
        for name in names:
            metrics, partial = futures[name].result()
            results.merge(partial)
            if metrics is not None:
                results.add_result('micro', name, metrics, iterations=iterations)
            print(f'  {name}: {"done" if metrics is not None else "FAILED"}', flush=True)
