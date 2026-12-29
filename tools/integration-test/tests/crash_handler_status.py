# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
from lib.test import TestContext, crash_mode_includes


async def main(t: TestContext):
    """
    CrashReporting: handler status reflects enabled handlers
    """
    # Given a repl process that registers Crash Reporting without enabling any handler,
    # and that tolerates the resulting warning
    p1 = t.spawn_repl(abort_on_warning=False)
    p1.run("""
    set-config client-token fake-client-token
    create-core tracking-consent:granted
    register-crash-reporting
    get-crash-handler-status
    exit
    """)
    await p1.join()
    assert p1.exitcode == 0, p1.stdout + p1.stderr

    # Then registration warned that no handler is enabled
    assert 'no crash handler enabled' in p1.stdout + p1.stderr, p1.stdout + p1.stderr

    # And the status reports that no handler is active
    assert 'handler:none is_active:false' in p1.stdout, p1.stdout

    # The remaining checks need the in-process handler compiled in
    if not crash_mode_includes(t.crash_mode, 'inprocess'):
        return

    # When another process enables the in-process handler
    p2 = t.spawn_repl()
    p2.run("""
    set-config client-token fake-client-token
    create-core tracking-consent:granted
    register-crash-reporting handlers:inprocess
    get-crash-handler-status
    exit
    """)
    await p2.join()
    assert p2.exitcode == 0, p2.stdout + p2.stderr

    # Then the status reports that the in-process handler is active
    assert 'handler:inprocess is_active:true' in p2.stdout, p2.stdout
