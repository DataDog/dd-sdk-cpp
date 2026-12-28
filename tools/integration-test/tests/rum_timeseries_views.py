# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.

from lib.test import TestContext


async def main(t: TestContext):
    """
    RUM: timeseries follow views

    Verifies that the repl reports the background when its active view stops, which
    writes the collected timeseries, and the foreground when a view starts, which
    resumes the collection. Stopping a view that another one has replaced changes nothing.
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
        start-view details
        sleep 2500
        stop-view home
        sleep 2500
        stop-view details
        sleep 1500
        start-view home
        sleep 2500
        stop-core
        exit
    """)
    await p.join()

    assert p.exitcode == 0, f'repl exited with code {p.exitcode}\n{p.stderr}'

    rum_events = [e for req in p.requests if req.url.path == '/api/v2/rum' for e in req.ndjson]
    timeseries = [e for e in rum_events if e['type'] == 'timeseries']
    names = sorted(e['timeseries']['name'] for e in timeseries)

    # One batch until 'details' stopped, and one from the start of 'home' to the end
    assert names == ['cpu', 'cpu', 'memory', 'memory'], \
        f'Expected two batches of cpu and memory timeseries, got: {timeseries}'
