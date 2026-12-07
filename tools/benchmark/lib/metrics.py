# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
The metrics that benchmark results contain. Each result belongs to a suite: 'micro'
(Google Benchmark microbenchmarks), 'scenario' (scenarios binary), or 'size' (the
binary size that the SDK adds).

A scenario metric named `phase.metric`, such as `usage.cpu_time`, is the amount of
`metric` used during one phase of the run: 'startup', 'usage', or 'shutdown'. Readings
taken at a point in the run, such as `rss_after_usage`, are named for that point
instead, since they don't measure a phase.
"""
from dataclasses import dataclass
from typing import Optional


@dataclass(frozen=True)
class MetricInfo:
    unit: str
    description: str

    # Whether the metric is stable enough across runs on the same machine to gate on by
    # default: instruction and allocation counts and binary size, but not timings or
    # other measurements that depend on scheduling
    deterministic: bool = False


METRICS: dict[str, MetricInfo] = {
    # micro
    'real_time': MetricInfo('ns', 'Wall time per iteration'),
    'instructions': MetricInfo('count', 'Instructions executed on every thread, counted by Callgrind; per iteration for micro, per process or phase for scenarios', True),
    'allocs': MetricInfo('count', 'operator new calls per iteration, on every thread', True),
    'allocated_bytes': MetricInfo('bytes', 'Bytes requested from operator new per iteration', True),
    'peak_heap': MetricInfo('bytes', 'Peak bytes allocated through operator new and not yet freed'),
    # scenario
    'wall_time': MetricInfo('ns', 'Wall time of the whole scenario'),
    'cpu_time': MetricInfo('ns', 'CPU time (user plus system); per iteration for micro, per process or phase for scenarios'),
    'peak_rss': MetricInfo('bytes', 'Peak resident set size of the process'),
    'peak_rss_after_startup': MetricInfo('bytes', 'Peak resident set size by the end of the startup phase'),
    'rss_after_startup': MetricInfo('bytes', 'Resident set size at the end of the startup phase'),
    'rss_after_usage': MetricInfo('bytes', 'Resident set size at the end of the usage phase'),
    'thread_count': MetricInfo('count', 'Threads in the process once the scenario has finished its work'),
    'create_time': MetricInfo('ns', 'Time Core::Create() and feature registration block the caller'),
    'start_time': MetricInfo('ns', 'Time Core::Start() blocks the caller'),
    'stop_time': MetricInfo('ns', 'Time Core::Stop() blocks the caller'),
    # size
    'binary_size': MetricInfo('bytes', 'Stripped size that the SDK, with some set of features, adds to an executable', True),
}


def split_metric(name: str) -> tuple[Optional[str], str]:
    """Splits a metric name into its phase (or None) and the metric itself."""
    phase, dot, metric = name.partition('.')
    return (phase, metric) if dot else (None, name)

DEFAULT_GATED_METRICS = sorted(name for name, info in METRICS.items() if info.deterministic)


def is_gated(name: str, gated_metrics: set[str]) -> bool:
    """Returns true if `name`, with or without a phase, is one of `gated_metrics`."""
    return name in gated_metrics or split_metric(name)[1] in gated_metrics


def datadog_metric_name(suite: str, metric: str) -> str:
    """
    Returns the name under which a metric is uploaded to Datadog. `metric` must not
    include a phase (see upload.py).
    """
    if suite == 'size':
        return f'cpp.perf.{metric}'
    return f'cpp.perf.{suite}.{metric}'


def format_value(metric: str, value: float) -> str:
    metric = split_metric(metric)[1]
    unit = METRICS[metric].unit if metric in METRICS else ''
    if unit == 'ns':
        for scale, suffix in ((1e9, 's'), (1e6, 'ms'), (1e3, 'us')):
            if abs(value) >= scale:
                return f'{value / scale:.3f} {suffix}'
        return f'{value:.1f} ns'
    if unit == 'bytes':
        for scale, suffix in ((1 << 20, 'MiB'), (1 << 10, 'KiB')):
            if abs(value) >= scale:
                return f'{value / scale:.2f} {suffix}'
        return f'{value:.0f} B'
    if float(value).is_integer():
        return f'{int(value)}'
    return f'{value:.2f}'
