# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.

from lib.test import TestContext


async def main(t: TestContext):
    """
    RUM: timeseries

    Verifies that a session collects CPU and memory timeseries when they are enabled,
    while the repl generates load.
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
        start-cpu-load
        start-memory-load
        sleep 3500
        stop-memory-load
        stop-cpu-load
        stop-view home
        enter-background
        stop-core
        exit
    """)
    await p.join()

    assert p.exitcode == 0, f'repl exited with code {p.exitcode}\n{p.stderr}'

    rum_events = [e for req in p.requests if req.url.path == '/api/v2/rum' for e in req.ndjson]
    timeseries = [e for e in rum_events if e['type'] == 'timeseries']
    names = sorted(e['timeseries']['name'] for e in timeseries)
    assert names == ['cpu', 'memory'], f'Expected cpu and memory timeseries, got: {timeseries}'

    session_ids = {e['session']['id'] for e in rum_events}
    assert len(session_ids) == 1, f'Expected a single session, got: {session_ids}'
