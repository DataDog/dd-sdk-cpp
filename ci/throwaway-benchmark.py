#!/usr/bin/env python3
"""
Throwaway: benchmarks two revisions of the SDK on one machine, to compare them.

Usage: throwaway-benchmark.py --base DIR --head DIR --out DIR [--jobs N] [--quick]

Builds both source trees, then runs every measurement one at a time, so that nothing
competes with it. Every step runs even if an earlier one fails, so that the output holds as
much data as possible. Exits with 1 if any step failed.
"""
import argparse
import glob
import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import time

FAILED = []


def run(name, cmd, log=None, check=True, **kwargs):
    start = time.monotonic()
    print(f'=== {name}: {" ".join(cmd)}', flush=True)
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace', **kwargs)
    if log:
        with open(log, 'w', encoding='utf-8') as f:
            f.write(result.stdout)
    if check and result.returncode != 0:
        FAILED.append(name)
        print('\n'.join(result.stdout.splitlines()[-60:]))
    print(f'    exit {result.returncode} after {time.monotonic() - start:.0f} s', flush=True)
    return result


def main():
    parser = argparse.ArgumentParser()
    for name in ('base', 'head', 'out'):
        parser.add_argument('--' + name, required=True, type=os.path.abspath)
    parser.add_argument('--jobs', default='8')
    parser.add_argument('--quick', action='store_true', help='check that everything runs, without measuring well')
    parser.add_argument('--callgrind', action='store_true', help='only count instructions under Callgrind; otherwise, only measure natively')
    args = parser.parse_args()
    trees = {'baseline': args.base, 'timeseries': args.head}
    out = args.out
    os.makedirs(out, exist_ok=True)
    path = lambda name: os.path.join(out, name)

    with open(path('machine.txt'), 'w', encoding='utf-8') as f:
        f.write(f'{platform.platform()}\n{platform.processor()}\nhost CPUs: {os.cpu_count()}\n')
        if os.path.isfile('/proc/cpuinfo'):
            f.write(next((l for l in open('/proc/cpuinfo') if l.startswith('model name')), ''))
    print(open(path('machine.txt')).read())

    binaries = {}
    for name, tree in trees.items():
        build = os.path.join(tree, 'build-bench')
        run(f'configure {name}', ['cmake', '-DCMAKE_BUILD_TYPE=Release', '-DDD_BUILD_BENCHMARKS=ON', '-S', tree, '-B', build], path(f'{name}-configure.log'))
        if run(f'build {name}', ['cmake', '--build', build, '--config', 'Release', '--parallel', args.jobs], path(f'{name}-build.log')).returncode:
            return 1
        with open(os.path.join(build, 'benchmarks', 'manifest-Release.json'), encoding='utf-8') as f:
            binaries[name] = json.load(f)

    def tool(name, tree, sub, *extra):
        label = f'{name}-{sub}'
        run(label, [sys.executable, os.path.join(tree, 'tools', 'benchmark', 'main.py'), sub, '--build', os.path.join(tree, 'build-bench'), '--config', 'Release', '--branch', name, '--out', path(label + '.json'), *extra], path(label + '.log'))

    def compare(name, base, head, *extra):
        # Exits with 1 when a metric regressed: that's a finding, not a failed step
        run(name, [sys.executable, os.path.join(args.head, 'tools', 'benchmark', 'main.py'), 'compare', '--base', path(base), '--head', path(head), *extra], path(name + '.txt'), check=False)

    def measure_native():
        for name, tree in trees.items():
            tool(name, tree, 'size')
        compare('compare-size', 'baseline-size.json', 'timeseries-size.json')

        # The repeated baseline shows how much results vary by themselves
        micro = ['--', '--benchmark_repetitions=' + ('1' if args.quick else '7'), '--benchmark_min_time=' + ('0.01s' if args.quick else '0.25s')]
        for name, tree in (('baseline', args.base), ('timeseries', args.head), ('baseline-aa', args.base)):
            tool(name, tree, 'micro', *micro)
        compare('compare-micro', 'baseline-micro.json', 'timeseries-micro.json')
        compare('compare-micro-noise', 'baseline-micro.json', 'baseline-aa-micro.json')

        # Short scenarios without an idle period, alternating between the revisions
        sys.path.insert(0, os.path.join(args.head, 'tools', 'benchmark'))
        from lib.stats import median_difference_ci
        from lib.stub_server import StubIntake
        import statistics
        lines, raw = [], {}
        with StubIntake() as intake:
            for scenario in ('logging', 'rum', 'rum_timeseries', 'typical'):
                samples = raw[scenario] = {'baseline': [], 'timeseries': []}
                for rep in range(2 if args.quick else 40):
                    for name in (('baseline', 'timeseries') if rep % 2 == 0 else ('timeseries', 'baseline')):
                        tmp = tempfile.mkdtemp()
                        os.mkdir(os.path.join(tmp, 's'))
                        result = os.path.join(tmp, 'o.json')
                        code = subprocess.run([binaries[name]['scenarios'], '--scenario', scenario, '--param', 'idle_ms=0', '--endpoint', intake.url, '--storage', os.path.join(tmp, 's'), '--out', result]).returncode
                        if code == 0:
                            samples[name].append(json.load(open(result))['metrics'])
                        else:
                            FAILED.append(f'interleaved {scenario} {name}')
                        shutil.rmtree(tmp, ignore_errors=True)
                if not samples['baseline'] or not samples['timeseries']:
                    continue
                for metric in ('startup.cpu_time', 'usage.cpu_time', 'shutdown.cpu_time', 'start_time', 'stop_time'):
                    b, t = ([s[metric] / 1e6 for s in samples[name]] for name in ('baseline', 'timeseries'))
                    lines.append('%-15s %-18s base %8.3f ts %8.3f diff %+.3f [%+.3f, %+.3f] ms' % ((scenario, metric, statistics.median(b), statistics.median(t)) + median_difference_ci(b, t)))
        print('\n'.join(lines), flush=True)
        with open(path('interleaved.txt'), 'w') as f:
            f.write('\n'.join(lines) + '\n')
        with open(path('interleaved.json'), 'w') as f:
            json.dump(raw, f)

        # Cost of a long-lived idle session. Off and on run side by side, as both are almost
        # entirely asleep, and then see the same conditions.
        probe = next(iter(glob.glob(os.path.join(os.path.dirname(binaries['timeseries']['scenarios']), 'timeseries_probe*'))), None)
        results = []
        for extra_threads in ('0', '128'):
            running = []
            for rep in range(1 if args.quick else 3):
                for enabled in ('0', '1'):
                    running.append(subprocess.Popen([probe, 'idle', enabled, tempfile.mkdtemp(), '3' if args.quick else '60', extra_threads], stdout=subprocess.PIPE, text=True))
            for process in running:
                results.append('idle ' + process.communicate()[0].strip())
                if process.returncode:
                    FAILED.append('probe idle')
        for enabled in ('0', '1'):
            results.append('latency ' + run('probe latency', [probe, 'latency', enabled, tempfile.mkdtemp()]).stdout.strip())
        print('\n'.join(results), flush=True)
        with open(path('probe.txt'), 'w') as f:
            f.write('\n'.join(results) + '\n')

        # Memory and thread counts of an active session
        for name, tree in trees.items():
            tool(name, tree, 'scenarios', '--reps', '1' if args.quick else '5', '--scenario', 'rum_active', '--scenario', 'rum_active_timeseries')
        compare('compare-scenarios', 'baseline-scenarios.json', 'timeseries-scenarios.json')

    def measure_callgrind():
        # Exact instruction counts
        for name, tree in trees.items():
            for sub in ('micro', 'scenarios'):
                extra = ['--jobs', args.jobs] if sub == 'micro' else []
                label = f'{name}-{sub}-callgrind'
                run(label, [sys.executable, os.path.join(tree, 'tools', 'benchmark', 'main.py'), sub, '--callgrind', '--build', os.path.join(tree, 'build-bench'), '--config', 'Release', '--branch', name, '--out', path(label + '.json'), *extra], path(label + '.log'))
        for sub in ('micro', 'scenarios'):
            compare(f'compare-{sub}-callgrind', f'baseline-{sub}-callgrind.json', f'timeseries-{sub}-callgrind.json')

    measure_callgrind() if args.callgrind else measure_native()

    for name in sorted(glob.glob(path('compare-*.txt'))):
        print(f'\n##### {os.path.basename(name)}\n{open(name, encoding="utf-8").read()}')
    print('FAILED STEPS:', FAILED or 'none')
    return 1 if FAILED else 0


if __name__ == '__main__':
    sys.exit(main())
