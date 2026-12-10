# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Compares two results files, such as those from a pull request and its merge base, and
optionally the two Callgrind results files from the same builds.

A microbenchmark is gated on its result. A scenario is gated on its overhead, the
difference between its instrumented and baseline runs, which is the cost that the SDK
adds. A baseline run executes no SDK code, and an instrumented run includes the
baseline's work, so a scenario's raw results are printed for investigation but never
gated.
"""
from dataclasses import dataclass
from typing import Optional

from lib.metrics import format_value, is_gated
from lib.results import Results, check_same_build

# (suite, name, run, metric), where run is a scenario's "baseline" or "instrumented",
# OVERHEAD for a scenario's overhead, or None for other suites
Key = tuple[str, str, Optional[str], str]

OVERHEAD = 'overhead'


@dataclass
class Change:
    key: Key
    base: Optional[float]
    head: Optional[float]

    @property
    def relative(self) -> Optional[float]:
        if self.base is None or self.head is None:
            return None
        # A change from 0 is infinitely large, in the direction of the change: scenario
        # overhead can be negative, so a head below 0 is a decrease
        if self.base == 0:
            if self.head == 0:
                return 0.0
            return float('inf') if self.head > 0 else float('-inf')
        return (self.head - self.base) / abs(self.base)


def _flatten(results: Results) -> dict[Key, float]:
    flat: dict[Key, float] = {}
    for result in results.results:
        for metric, value in result['metrics'].items():
            flat[(result['suite'], result['name'], result.get('run'), metric)] = value
    for entry in results.overhead:
        for metric, overhead in entry['metrics'].items():
            flat[(entry['suite'], entry['name'], OVERHEAD, metric)] = overhead['delta']
    return flat


def _scenario_params(results: Results) -> dict[tuple[str, str], dict]:
    """Returns the parameters that each scenario ran with, by (suite, name)."""
    params: dict[tuple[str, str], dict] = {}
    for result in results.results:
        if 'params' in result:
            params[(result['suite'], result['name'])] = result['params']
    return params


def _is_gated_key(key: Key, gated_metrics: set[str]) -> bool:
    """
    Returns true if the value at `key` is gated: a gated metric of a microbenchmark's
    result or of a scenario's overhead, but not of a scenario's raw results.
    """
    _, _, run, metric = key
    return run in (None, OVERHEAD) and is_gated(metric, gated_metrics)


def _label(key: Key) -> str:
    suite, name, run, metric = key
    run_part = f' [{run}]' if run else ''
    return f'{suite}/{name}{run_part} {metric}'


def compare(base: Results, head: Results, threshold: float, gated_metrics: set[str]) -> bool:
    """
    Prints every metric's change from `base` to `head`. Returns False if either file
    records a failed benchmark run, since its results are then incomplete, or if a gated
    value (see _is_gated_key()) increased by more than `threshold` (a fraction): every
    gated metric is one where lower is better, so decreases never fail. A benchmark on
    only one side is reported as new or removed, and never fails by itself. A scenario
    that ran with different parameters on each side, such as a smaller workload, did
    different work, so its changes are reported but never gated. Raises
    RuntimeError if the files come from different modes (native or Callgrind), since
    they then hold different metrics.
    """
    base_mode = base.env.get('mode')
    head_mode = head.env.get('mode')
    if base_mode != head_mode:
        # Every metric would show up as removed or new, so nothing would be compared
        raise RuntimeError(f'can\'t compare {base_mode} results with {head_mode} results')

    base_params = _scenario_params(base)
    head_params = _scenario_params(head)
    changed_params = {
        scenario: (base_params[scenario], head_params[scenario])
        for scenario in sorted(base_params.keys() & head_params.keys())
        if base_params[scenario] != head_params[scenario]
    }

    base_flat = _flatten(base)
    head_flat = _flatten(head)
    changes = [Change(key, base_flat.get(key), head_flat.get(key)) for key in sorted(base_flat.keys() | head_flat.keys(), key=str)]

    regressions: list[Change] = []
    width = max((len(_label(c.key)) for c in changes), default=0)
    for change in changes:
        metric = change.key[3]
        label = _label(change.key).ljust(width)
        if change.base is None:
            print(f'  {label}  new: {format_value(metric, change.head)}')
            continue
        if change.head is None:
            print(f'  {label}  removed (was {format_value(metric, change.base)})')
            continue

        relative = change.relative
        gated = _is_gated_key(change.key, gated_metrics)
        params_differ = gated and change.key[:2] in changed_params
        gated = gated and not params_differ
        failed = gated and relative is not None and relative > threshold
        marker = 'REGRESSION' if failed else ('gated' if gated else ('params differ' if params_differ else ''))
        print(f'  {label}  {format_value(metric, change.base)} -> {format_value(metric, change.head)}  ({relative:+.2%})  {marker}'.rstrip())
        if failed:
            regressions.append(change)

    if changed_params:
        print(f'\n{len(changed_params)} scenario(s) not gated, since their parameters differ:')
        for (suite, name), (base_value, head_value) in changed_params.items():
            print(f'  {suite}/{name}: base {base_value}, head {head_value}')

    # A failed run leaves its benchmark out of the results, or with fewer samples, so
    # a regression in it could go unnoticed
    failures = [('base', f) for f in base.failures] + [('head', f) for f in head.failures]
    if failures:
        print(f'\n{len(failures)} benchmark run(s) failed:')
        for side, failure in failures:
            run = f' [{failure["run"]}]' if failure.get('run') else ''
            print(f'  {side}: {failure["suite"]}/{failure["name"]}{run}: {failure["error"]}')

    if regressions:
        print(f'\n{len(regressions)} gated metric(s) increased by more than {threshold:.1%}:')
        for change in regressions:
            print(f'  {_label(change.key)}: {change.relative:+.2%}')
    else:
        print(f'\nNo gated metric increased by more than {threshold:.1%} ({", ".join(sorted(gated_metrics))})')
    return not regressions and not failures


def compare_with_callgrind(
    base: Results,
    head: Results,
    callgrind_base: Results,
    callgrind_head: Results,
    threshold: float,
    gated_metrics: set[str],
) -> bool:
    """
    Compares the native results `base` and `head`, then the Callgrind results
    `callgrind_base` and `callgrind_head` from the same builds, as compare() does.
    Returns False if either comparison finds a regression. Raises RuntimeError, before
    printing anything, if a file comes from the wrong mode, or if a Callgrind file comes
    from a different build than its native counterpart.
    """
    check_same_build(base, callgrind_base, '--base', '--callgrind-base')
    check_same_build(head, callgrind_head, '--head', '--callgrind-head')

    print('Native results:')
    native_ok = compare(base, head, threshold, gated_metrics)
    print('\nCallgrind results:')
    callgrind_ok = compare(callgrind_base, callgrind_head, threshold, gated_metrics)
    return native_ok and callgrind_ok
