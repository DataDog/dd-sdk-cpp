# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Statistics for comparing baseline and instrumented runs.
"""
import random
import statistics
from typing import Optional

BOOTSTRAP_RESAMPLES = 2000


def median_difference_ci(
    baseline: list[float], instrumented: list[float], confidence: float = 0.95, seed: int = 0
) -> tuple[float, Optional[float], Optional[float]]:
    """
    Returns the difference between the medians of `instrumented` and `baseline`, with a
    bootstrap confidence interval for it: each side is resampled with replacement, and
    the interval spans the middle `confidence` fraction of the resampled differences.
    The interval is (None, None) if either side has fewer than two samples. The seed is
    fixed, so the same samples always give the same interval.
    """
    delta = statistics.median(instrumented) - statistics.median(baseline)
    if len(baseline) < 2 or len(instrumented) < 2:
        return delta, None, None

    rng = random.Random(seed)
    differences = sorted(
        statistics.median(rng.choices(instrumented, k=len(instrumented)))
        - statistics.median(rng.choices(baseline, k=len(baseline)))
        for _ in range(BOOTSTRAP_RESAMPLES)
    )
    tail = (1.0 - confidence) / 2.0
    low = differences[int(tail * (BOOTSTRAP_RESAMPLES - 1))]
    high = differences[int((1.0 - tail) * (BOOTSTRAP_RESAMPLES - 1))]
    return delta, low, high
