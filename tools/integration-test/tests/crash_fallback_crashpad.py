# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
import os

from lib.test import TestContext

# This test only runs when the SDK was compiled with DD_CRASH_MODE=crashpad, which
# compiles in both the Crashpad and in-process handlers
CRASH_MODE = 'crashpad'

# The deliberate crash is undefined behavior that UBSan reports and aborts on before the
# SDK's crash handler can see it, so this test only runs in builds without sanitizers
REQUIRES_UNSANITIZED = True


async def main(t: TestContext):
    """
    CrashReporting (Crashpad): falls back to in-process when crashpad_handler is missing
    """
    # Given a repl process that enables both handlers, but points the Crashpad handler at
    # an executable that doesn't exist
    p1 = t.spawn_repl()
    p1.run("""
    set-config client-token fake-client-token
    set-config rum-application-id a991ca10-4004-4004-4004-beefbeefbeef
    set-config crash-reporting-handler-exe-path /nonexistent/crashpad_handler
    create-core tracking-consent:granted
    register-crash-reporting handlers:crashpad,inprocess
    get-crash-handler-status
    register-rum
    start-core
    start-view crash-view
    sleep 10
    crash bad-sdk-usage
    """)

    # When that process crashes
    await p1.join()
    assert p1.exitcode != 0

    # Then the in-process handler was selected and active
    assert 'handler:inprocess is_active:true' in p1.stdout, p1.stdout

    # And no request was sent, since Crashpad wasn't running to upload a minidump
    assert len(p1.requests) == 0

    # And the in-process handler wrote a crash file and a crash context file, rather
    # than Crashpad initializing its database
    crashes_dir = t.storage.get_artifact_dir('.crashes')
    assert not (crashes_dir / 'settings.dat').exists()
    crash_filenames = sorted(os.listdir(crashes_dir))
    assert len(crash_filenames) == 2, crash_filenames
    assert crash_filenames[0].startswith('crash_')
    assert crash_filenames[0].endswith(f'_{p1.pid}')
    assert crash_filenames[1] == crash_filenames[0] + '.ctx'

    # Next: When another process starts with the in-process handler, configured to flush
    # requests on shutdown
    p2 = t.spawn_repl()
    p2.run("""
    set-config client-token fake-client-token
    set-config rum-application-id a991ca10-4004-4004-4004-beefbeefbeef
    set-config flush-on-stop
    create-core tracking-consent:granted
    register-crash-reporting handlers:inprocess
    register-rum
    start-core
    sleep 10
    stop-core
    exit
    """)
    await p2.join()
    assert p2.exitcode == 0

    # Then the crash files were consumed
    assert not (crashes_dir / crash_filenames[0]).exists()
    assert not (crashes_dir / crash_filenames[1]).exists()

    # And the new process uploaded a RUM Error event for the crash
    rum_events = [e for r in p2.requests if r.url.path == '/api/v2/rum' for e in r.ndjson]
    errors = [e for e in rum_events if e['type'] == 'error']
    assert len(errors) == 1, rum_events
    assert errors[0]['error']['is_crash'] == True
