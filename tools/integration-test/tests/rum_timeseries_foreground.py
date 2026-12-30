# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.

from lib.test import TestContext


async def main(t: TestContext):
    """
    RUM: timeseries follow the foreground

    Verifies that entering the background writes the collected timeseries and stops the
    collection, and that entering the foreground resumes it.
    """
    p = t.spawn_repl()
    p.run("""
        set-config client-token fake-client-token
        set-config rum-application-id a991ca10-4004-4004-4004-beefbeefbeef
        set-config flush-on-stop
        set-config timeseries on
        create-core tracking-consent:granted
        register-rum
        start-core
        start-view home
        enter-foreground
        sleep 2500
        stop-view home
        enter-background
        sleep 1500
        start-view home
        enter-foreground
        sleep 2500
        stop-core
        exit
    """)
    await p.join()

    assert p.exitcode == 0, f'repl exited with code {p.exitcode}\n{p.stderr}'

    rum_events = [e for req in p.requests if req.url.path == '/api/v2/rum' for e in req.ndjson]
    timeseries = [e for e in rum_events if e['type'] == 'timeseries']
    names = sorted(e['timeseries']['name'] for e in timeseries)

    # One batch until the background, and one from the return to the foreground to the end
    assert names == ['cpu', 'cpu', 'memory', 'memory'], \
        f'Expected two batches of cpu and memory timeseries, got: {timeseries}'
