#!/usr/bin/env python3
# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
benchmark
Usage: python3 tools/benchmark/main.py <subcommand> [options]

Runs dd-sdk-cpp's benchmarks from a build configured with -DDD_BUILD_BENCHMARKS=ON, and
compares and uploads their results. Subcommands:

  micro      Run the Google Benchmark microbenchmarks, natively or under Callgrind
  scenarios  Run the scenario benchmarks, with and without the SDK, against a stub intake
  size       Measure the binary size that the SDK adds to an executable
  run        Run micro, scenarios, and size, into one results file
  compare    Compare two results files, failing if a gated metric regressed
  upload     Submit results to Datadog as cpp.perf.* metrics

Run any subcommand with --help for its options. See "Running benchmarks" in
CONTRIBUTING.md.
"""
import argparse
import datetime
import os
import sys
from collections import defaultdict
from typing import Optional

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from lib.build import Build, describe_environment, load_build  # noqa: E402
from lib.compare import compare, compare_with_callgrind  # noqa: E402
from lib.metrics import DEFAULT_GATED_METRICS, format_value  # noqa: E402
from lib.micro import run_callgrind, run_native  # noqa: E402
from lib.results import Results, load_results, save_results  # noqa: E402
from lib.scenarios import list_scenarios, run_scenarios  # noqa: E402
from lib.size import measure_size  # noqa: E402
from lib.upload import upload  # noqa: E402


def _add_build_args(parser: argparse.ArgumentParser):
    parser.add_argument('--build', default='build-bench', help='CMake build directory (default: build-bench)')
    parser.add_argument('--config', help='configuration to use, for a multi-config build')
    parser.add_argument('--branch', help='branch to tag results with (default: the branch checked out)')
    parser.add_argument('--out', help='results file to write (default: <build>/benchmark-results/<subcommand>[-callgrind]-<time>.json)')
    parser.add_argument('--callgrind', action='store_true', help='count instructions under Callgrind instead of measuring natively (Linux only)')


def _add_micro_args(parser: argparse.ArgumentParser):
    parser.add_argument('--filter', help='run only the microbenchmarks matching this regex')
    parser.add_argument('--iterations', type=int, default=10, help='iterations per benchmark under Callgrind (default: 10)')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 1, help='benchmarks to run at once under Callgrind (default: CPU count)')


def _positive_int(text: str) -> int:
    try:
        value = int(text)
    except ValueError:
        raise argparse.ArgumentTypeError(f'expected an integer, got {text!r}')

    # With no runs, a suite would produce no results, and no failures to report
    if value < 1:
        raise argparse.ArgumentTypeError(f'must be at least 1, got {value}')
    return value


def _add_scenario_args(parser: argparse.ArgumentParser):
    parser.add_argument('--scenario', action='append', help='run only this scenario (repeatable; default: all)')
    parser.add_argument('--param', action='append', default=[], metavar='SCENARIO.KEY=VALUE', help='override a scenario parameter (repeatable)')
    parser.add_argument('--reps', type=_positive_int, help='runs of each scenario on each side (default: 5, or 1 under Callgrind)')
    parser.add_argument('--timeout', type=float, default=120.0, help='seconds before a run is killed (default: 120)')


def _parse_params(params: list[str]) -> dict[str, list[str]]:
    by_scenario: dict[str, list[str]] = defaultdict(list)
    for param in params:
        scenario, dot, assignment = param.partition('.')
        if not dot or '=' not in assignment:
            sys.exit(f'error: expected --param SCENARIO.KEY=VALUE, got {param!r}')
        by_scenario[scenario].append(assignment)
    return by_scenario


def _run_micro(build: Build, args: argparse.Namespace, results: Results):
    micro = build.binary('micro')
    assert micro
    if args.callgrind:
        run_callgrind(micro, args.filter, args.iterations, args.jobs, results)
    else:
        run_native(micro, args.filter, args.micro_args, results)


def _run_scenarios(build: Build, args: argparse.Namespace, results: Results):
    binary = build.binary('scenarios')
    assert binary
    available = list_scenarios(binary)
    scenarios = args.scenario or available
    unknown = [s for s in scenarios if s not in available]
    params = _parse_params(args.param)
    unknown += [s for s in params if s not in available]
    if unknown:
        sys.exit(f'error: unknown scenario(s) {", ".join(unknown)}; available: {", ".join(available)}')
    # Instruction counts barely vary between runs, so one run per side is enough
    reps = args.reps if args.reps is not None else (1 if args.callgrind else 5)
    mode = ' under Callgrind' if args.callgrind else ''
    print(f'Running {len(scenarios)} scenario(s){mode}, {reps} rep(s) per side', flush=True)
    run_scenarios(binary, scenarios, params, reps, args.timeout, args.callgrind, results)


def _print_summary(results: Results):
    print()
    for result in results.results:
        run = f' [{result["run"]}]' if result.get('run') else ''
        values = ', '.join(f'{m}={format_value(m, v)}' for m, v in sorted(result['metrics'].items()))
        print(f'{result["suite"]}/{result["name"]}{run}: {values}')
    for entry in results.overhead:
        print(f'{entry["suite"]}/{entry["name"]} overhead (instrumented - baseline, 95% CI):')
        for metric, o in entry['metrics'].items():
            ci = ''
            if o['ci_low'] is not None:
                ci = f'  [{format_value(metric, o["ci_low"])}, {format_value(metric, o["ci_high"])}]'
            print(f'  {metric}: {format_value(metric, o["delta"])}{ci}')
    for failure in results.failures:
        run = f' [{failure["run"]}]' if failure.get('run') else ''
        print(f'FAILED {failure["suite"]}/{failure["name"]}{run}: {failure["error"]}')


def _default_out(build_dir: str, subcommand: str, callgrind: bool) -> str:
    stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
    mode = '-callgrind' if callgrind else ''
    return os.path.join(build_dir, 'benchmark-results', f'{subcommand}{mode}-{stamp}.json')


def _run_suites(args: argparse.Namespace) -> int:
    build = load_build(args.build, args.config)
    results = Results(env=describe_environment(build, args.branch, args.callgrind))

    # Binary size is the same in every mode, so only native runs measure it
    if args.callgrind and args.command == 'size':
        sys.exit('error: size can\'t run under Callgrind; it\'s measured in native runs')

    if args.command in ('micro', 'run'):
        _run_micro(build, args, results)
    if args.command in ('scenarios', 'run'):
        _run_scenarios(build, args, results)
    if args.command in ('size', 'run'):
        if args.callgrind:
            print('Skipping size, which only native runs measure', flush=True)
        else:
            measure_size(build, results)

    out = args.out or _default_out(args.build, args.command, args.callgrind)
    save_results(results, out)
    _print_summary(results)
    print(f'\nWrote {out}')

    # Every suite has run, and its failures are recorded; report them in the exit status
    return 1 if results.failures else 0


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(prog='benchmark', description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    subparsers = parser.add_subparsers(dest='command', required=True)

    micro = subparsers.add_parser('micro', help='run the microbenchmarks')
    _add_build_args(micro)
    _add_micro_args(micro)
    micro.add_argument('micro_args', nargs='*', metavar='-- GOOGLE_BENCHMARK_ARGS', help='extra arguments for the micro binary, after --')

    scenarios = subparsers.add_parser('scenarios', help='run the scenario benchmarks')
    _add_build_args(scenarios)
    _add_scenario_args(scenarios)

    size = subparsers.add_parser('size', help='measure the binary size the SDK adds')
    _add_build_args(size)

    run = subparsers.add_parser('run', help='run micro, scenarios, and size')
    _add_build_args(run)
    _add_micro_args(run)
    _add_scenario_args(run)

    compare_parser = subparsers.add_parser('compare', help='compare two results files')
    compare_parser.add_argument('--base', required=True, help='results file to compare against')
    compare_parser.add_argument('--head', required=True, help='results file to check')
    compare_parser.add_argument('--callgrind-base', metavar='RESULTS', help='Callgrind results from the same build as --base, to compare too')
    compare_parser.add_argument('--callgrind-head', metavar='RESULTS', help='Callgrind results from the same build as --head, to compare too')
    compare_parser.add_argument('--threshold', type=float, default=0.05, help='largest allowed increase of a gated metric, as a fraction, e.g. 0.03 for 3%% (default: 0.05)')
    compare_parser.add_argument('--gate', action='append', metavar='METRIC', help=f'gate on this metric (repeatable; default: {", ".join(DEFAULT_GATED_METRICS)})')

    upload_parser = subparsers.add_parser('upload', help='submit results to Datadog')
    upload_parser.add_argument('results', help='results file to submit, from a native run')
    upload_parser.add_argument('--callgrind', metavar='RESULTS', help='results file from a Callgrind run of the same build, whose instruction counts to submit too')
    upload_parser.add_argument('--dry-run', action='store_true', help='print the series instead of submitting them')

    args = parser.parse_args(argv)
    if args.command == 'run':
        args.micro_args = []
    if args.command == 'compare' and (args.callgrind_base is None) != (args.callgrind_head is None):
        compare_parser.error('--callgrind-base and --callgrind-head must be given together')

    # Under Callgrind, each benchmark runs with a command line of its own, so extra
    # arguments couldn't be passed along; reject them rather than ignore them
    if args.command == 'micro' and args.callgrind and args.micro_args:
        micro.error('extra Google Benchmark arguments are not supported with --callgrind; use --filter and --iterations')

    try:
        if args.command in ('micro', 'scenarios', 'size', 'run'):
            return _run_suites(args)
        if args.command == 'compare':
            gated = set(args.gate or DEFAULT_GATED_METRICS)
            base = load_results(args.base)
            head = load_results(args.head)
            if args.callgrind_base:
                callgrind_base = load_results(args.callgrind_base)
                callgrind_head = load_results(args.callgrind_head)
                passed = compare_with_callgrind(base, head, callgrind_base, callgrind_head, args.threshold, gated)
            else:
                passed = compare(base, head, args.threshold, gated)
            return 0 if passed else 1
        if args.command == 'upload':
            callgrind = load_results(args.callgrind) if args.callgrind else None
            upload(load_results(args.results), callgrind, args.dry_run)
            return 0
    except RuntimeError as e:
        print(f'error: {e}', file=sys.stderr)
        return 2
    return 2


if __name__ == '__main__':
    sys.exit(main())
