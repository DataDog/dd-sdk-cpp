# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Runs the scenario benchmarks, alternating baseline and instrumented runs, and summarizes the
difference between them.
"""
import json
import os
import shutil
import statistics
import subprocess
import tempfile
from typing import Any

from lib.results import Results
from lib.stats import median_difference_ci
from lib.stub_server import StubIntake

RUNS = ('baseline', 'instrumented')


def list_scenarios(binary: str) -> list[str]:
    output = subprocess.run([binary, '--list'], capture_output=True, text=True, check=True).stdout
    return [line.strip() for line in output.splitlines() if line.strip()]


def _run_once(binary: str, scenario: str, run: str, params: list[str], endpoint: str, timeout: float) -> dict[str, Any]:
    """
    Runs one scenario once, with a fresh storage directory that's deleted afterwards.
    Returns the binary's result, with an `error` if the run failed.
    """
    tmp = tempfile.mkdtemp(prefix='dd-benchmark-scenario-')
    try:
        storage = os.path.join(tmp, 'storage')
        os.makedirs(storage)
        out_path = os.path.join(tmp, 'result.json')
        cmd = [binary, '--scenario', scenario, '--endpoint', endpoint, '--storage', storage, '--out', out_path]
        if run == 'baseline':
            cmd.append('--baseline')
        for param in params:
            cmd += ['--param', param]

        try:
            process = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            return {'error': f'timed out after {timeout:g} s'}

        if not os.path.isfile(out_path):
            return {'error': f'exited with status {process.returncode} without a result: {process.stderr.strip()}'}
        try:
            with open(out_path, encoding='utf-8') as f:
                result = json.load(f)
        except (OSError, json.JSONDecodeError) as e:
            # The binary failed to write its result, e.g. leaving it empty or truncated
            return {'error': f'exited with status {process.returncode} with an unreadable result ({e}): {process.stderr.strip()}'}
        if process.returncode != 0 and 'error' not in result:
            result['error'] = f'exited with status {process.returncode}'
        return result
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def run_scenarios(
    binary: str,
    scenarios: list[str],
    params: dict[str, list[str]],
    reps: int,
    timeout: float,
    results: Results,
):
    """
    Runs each scenario `reps` times on each side. Runs alternate in ABBA order (baseline
    then instrumented, then instrumented then baseline, ...), so that drift over the
    session, such as the machine warming up, affects both sides equally. Every run gets
    the same parameters, and the same stub intake serves the whole session.
    """
    with StubIntake() as intake:
        for scenario in scenarios:
            samples: dict[str, dict[str, list[float]]] = {run: {} for run in RUNS}
            effective_params: dict[str, Any] = {}
            failed = False

            for rep in range(reps):
                order = RUNS if rep % 2 == 0 else tuple(reversed(RUNS))
                for run in order:
                    result = _run_once(binary, scenario, run, params.get(scenario, []), intake.url, timeout)
                    if 'error' in result:
                        results.add_failure('scenario', scenario, result['error'], run=run)
                        failed = True
                        continue
                    effective_params = result.get('params', {})
                    for metric, value in result['metrics'].items():
                        if value is not None:
                            samples[run].setdefault(metric, []).append(float(value))
                print(f'  {scenario}: rep {rep + 1}/{reps}{" (with failures)" if failed else ""}', flush=True)

            # Without both sides, there's nothing to compare
            if not samples['baseline'] or not samples['instrumented']:
                continue

            for run in RUNS:
                medians = {metric: statistics.median(values) for metric, values in samples[run].items()}
                results.add_result('scenario', scenario, medians, run=run, params=effective_params, samples=samples[run])

            overhead: dict[str, dict[str, Any]] = {}
            for metric in sorted(samples['baseline'].keys() & samples['instrumented'].keys()):
                delta, low, high = median_difference_ci(samples['baseline'][metric], samples['instrumented'][metric])
                overhead[metric] = {'delta': delta, 'ci_low': low, 'ci_high': high}
            results.overhead.append({'suite': 'scenario', 'name': scenario, 'metrics': overhead})
