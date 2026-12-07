# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Submits results to Datadog as gauge metrics, named cpp.perf.<suite>.<metric> (or
cpp.perf.binary_size), with the API key and site from the DD_API_KEY and DD_SITE
environment variables.

For scenarios, only the overhead is submitted: the difference between the medians of
the instrumented and baseline runs. Both sides, with every sample and the overhead's
confidence interval, stay in the results file. A scenario metric's value for one phase
of the run, such as `usage.cpu_time`, is submitted as cpp.perf.scenario.phase_<metric>,
tagged with `phase:<phase>`. The whole-run value keeps the plain name, so that a query
for either never aggregates the whole run with its parts. Each scenario metric is also
tagged with the scenario's parameters, as `param_<name>:<value>`.

Instruction counts come from a separate results file, written by a Callgrind run of the
same build, and are submitted with the native results' tags.
"""
import os
import sys
import time
from typing import Any, Optional

from lib.metrics import datadog_metric_name, split_metric
from lib.results import Results, check_same_build

# Details of the environment that become tags on every metric. The commit is left out to
# keep tag cardinality bounded; results files record it instead.
ENV_TAGS = ('platform', 'arch', 'build_config', 'sdk_version', 'git_branch', 'num_cores')
ENV_TAG_NAMES = {'sdk_version': 'version'}


def _scenario_series(entry: dict[str, Any], env_tags: list[str]) -> list[dict[str, Any]]:
    """Returns one series per metric of a scenario's overhead entry."""
    tags = env_tags + [f'scenario:{entry["name"]}']
    series = []
    for name, overhead in sorted(entry['metrics'].items()):
        phase, metric = split_metric(name)
        if phase:
            metric_name = datadog_metric_name('scenario', f'phase_{metric}')
            metric_tags = tags + [f'phase:{phase}']
        else:
            metric_name = datadog_metric_name('scenario', metric)
            metric_tags = tags
        series.append({'metric': metric_name, 'value': overhead['delta'], 'tags': metric_tags})
    return series


def build_series(results: Results, env: dict[str, Any]) -> list[dict[str, Any]]:
    """
    Returns one series per metric of each result, as plain dictionaries: the overhead for
    scenarios, and the result itself for every other suite. Every series is tagged with
    the details in `env`.
    """
    env_tags = [f'{ENV_TAG_NAMES.get(key, key)}:{env[key]}' for key in ENV_TAGS if key in env]
    series = []
    for result in results.results:
        # A scenario's baseline and instrumented results are submitted as their overhead
        if result['suite'] == 'scenario':
            continue

        if result['suite'] == 'size':
            tags = env_tags + [f'size_probe:{result["name"]}']
        else:
            tags = env_tags + [f'benchmark:{result["name"]}']
        for name, value in sorted(result['metrics'].items()):
            series.append({'metric': datadog_metric_name(result['suite'], name), 'value': value, 'tags': tags})

    # A scenario's parameters set how much work it does, so tag its series with them:
    # results with other parameters, from a --param override or a changed default, then
    # land in separate series rather than in one that seems to change for no reason
    params = {r['name']: r.get('params', {}) for r in results.results if r['suite'] == 'scenario'}
    for entry in results.overhead:
        if entry['suite'] == 'scenario':
            param_tags = [f'param_{key}:{value}' for key, value in sorted(params.get(entry['name'], {}).items())]
            series.extend(_scenario_series(entry, env_tags + param_tags))
    return series


def upload(results: Results, callgrind: Optional[Results], dry_run: bool):
    """
    Submits `results`, from a native run, and `callgrind`, if given, from a Callgrind run
    of the same build. Raises RuntimeError if either records a failed run, if either comes
    from the wrong mode, or if they don't come from the same build.
    """
    # A scenario's overhead is computed from whichever runs succeeded, so with failures,
    # it could leave out the slowest runs. Submitting it would make an incomplete result
    # look like an ordinary one, so refuse, as compare does.
    for name, input_results in (('RESULTS', results), ('--callgrind', callgrind)):
        if input_results is not None and input_results.failures:
            failed = ', '.join(sorted({f'{f["suite"]}/{f["name"]}' for f in input_results.failures}))
            raise RuntimeError(f'{name} records {len(input_results.failures)} failed run(s) ({failed}); not uploading')

    if callgrind is None:
        if results.env.get('mode') != 'native':
            raise RuntimeError('the results to upload must come from a native run; pass Callgrind results with --callgrind')
        series = build_series(results, results.env)
    else:
        check_same_build(results, callgrind, 'RESULTS', '--callgrind')
        series = build_series(results, results.env) + build_series(callgrind, results.env)
    if dry_run:
        for s in series:
            print(f'  {s["metric"]} = {s["value"]:g}  {",".join(s["tags"])}')
        print(f'Dry run: would submit {len(series)} series')
        return

    if not os.environ.get('DD_API_KEY'):
        sys.exit('error: set DD_API_KEY (and DD_SITE, if not datadoghq.com) to upload metrics')

    # datadog-api-client is only needed for uploading, so the other subcommands work
    # with a stock Python
    try:
        from datadog_api_client.v2 import ApiClient, Configuration
        from datadog_api_client.v2.api.metrics_api import MetricsApi
        from datadog_api_client.v2.model.metric_intake_type import MetricIntakeType
        from datadog_api_client.v2.model.metric_payload import MetricPayload
        from datadog_api_client.v2.model.metric_point import MetricPoint
        from datadog_api_client.v2.model.metric_series import MetricSeries
    except ImportError:
        sys.exit("error: datadog-api-client is not installed: pip install -e '.[benchmark]'")

    timestamp = int(time.time())
    payload = MetricPayload(series=[
        MetricSeries(
            metric=s['metric'],
            type=MetricIntakeType.GAUGE,
            points=[MetricPoint(timestamp=timestamp, value=s['value'])],
            tags=s['tags'],
        )
        for s in series
    ])

    # Configuration reads DD_API_KEY and DD_SITE from the environment
    with ApiClient(Configuration()) as api_client:
        response = MetricsApi(api_client).submit_metrics(body=payload)
    errors = getattr(response, 'errors', None)
    if errors:
        sys.exit(f'error: Datadog rejected the metrics: {errors}')
    print(f'Submitted {len(series)} series')
