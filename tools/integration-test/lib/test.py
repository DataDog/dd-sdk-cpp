# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
Types used to define integration test cases.
"""
import os
import subprocess
import inspect
import importlib
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, List, Dict, Optional

from lib.proxy import ProxyServer
from lib.repl import ReplProcess, __repo_root__, _next_sdk_id

# Crash modes in additive order: each mode compiles in the crash handlers of the modes
# before it, so a test that requires a mode also runs in builds of every later mode
VALID_CRASH_MODES = ('noop', 'inprocess', 'crashpad')


def crash_mode_includes(build_crash_mode: str, required_crash_mode: str) -> bool:
    """Returns whether a build with `build_crash_mode` compiles in the handlers of `required_crash_mode`."""
    return VALID_CRASH_MODES.index(build_crash_mode) >= VALID_CRASH_MODES.index(required_crash_mode)


@dataclass
class StorageDirectory:
    path: str

    def get(self, *parts: str) -> Path:
        return Path(self.path, *parts)
    
    def get_artifact_dir(self, name: str) -> Path:
        return self.get('.datadog', name)
    
    def get_pending_events_dir(self, pid: int, feature_name: str) -> Path:
        return self.get('.datadog', 'main', str(pid), feature_name, 'intermediate-v1')
    
    def get_granted_events_dir(self, pid: int, feature_name: str) -> Path:
        return self.get('.datadog', 'main', str(pid), feature_name, 'v1')


class TestContext:
    """
    Provided to each test's `main` function. Holds the shared storage directory for this
    test run and allows spawning repl processes configured to use that storage and the
    proxy.
    """
    def __init__(self, storage: StorageDirectory, repl_binary_path: str, proxy: ProxyServer, proxy_url: str, crash_mode: str):
        self.storage = storage
        self._repl_binary_path = repl_binary_path
        self._proxy = proxy
        self._proxy_url = proxy_url
        self._crash_mode = crash_mode
        self._repls: List[ReplProcess] = []

    @property
    def crash_mode(self) -> str:
        """The crash mode that the repl was compiled with."""
        return self._crash_mode

    def spawn_repl(self, abort_on_warning: bool = True) -> ReplProcess:
        """
        Spawns a new repl process configured with the test's shared storage directory
        and the proxy endpoint. The process is ready to receive commands via `run()`.

        The repl aborts on any SDK error, and, unless `abort_on_warning` is False, on any
        SDK warning.
        """
        sdk_id = _next_sdk_id()
        args = [
            self._repl_binary_path,
            '--abort-on-error',
        ]
        if abort_on_warning:
            args.append('--abort-on-warning')
        args += [
            f'--custom-endpoint-url={self._proxy_url}/sdk-{sdk_id}',
            f'--application-storage-path={self.storage.path}',
        ]
        env = dict(os.environ)
        if self._crash_mode == 'crashpad':
            # Two ASan suppressions are required when running a Crashpad build:
            # - detect_container_overflow=0: Crashpad is not ASan-instrumented, so
            #   mixing it with an ASan-instrumented repl triggers a false positive in
            #   StartHandler(). Suppress it so the handler launches successfully.
            # - handle_segv=0: ASan installs its own fatal signal handler that intercepts
            #   SIGSEGV before Crashpad's Mach exception handler, preventing crash
            #   capture. Suppress it so Crashpad handles the signal instead.
            existing = env.get('ASAN_OPTIONS', '')
            extra = 'detect_container_overflow=0,handle_segv=0'
            env['ASAN_OPTIONS'] = (existing + ',' + extra).lstrip(',')

        proc = subprocess.Popen(
            args,
            cwd=__repo_root__,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
        )
        repl = ReplProcess(proc, sdk_id, self.storage.path, self._proxy)
        self._repls.append(repl)
        return repl


AsyncTestFunc = Callable[[TestContext], None]


@dataclass
class Test:
    name: str
    func: AsyncTestFunc
    required_crash_mode: Optional[str]  # Minimum crash mode; None means runs under all
    requires_unsanitized: bool  # True if sanitizers would intercept the test's crash

    def get_skip_reason(self, crash_mode: str, sanitized: bool) -> Optional[str]:
        if self.required_crash_mode is not None and not crash_mode_includes(crash_mode, self.required_crash_mode):
            qualifying_modes = [m for m in VALID_CRASH_MODES if crash_mode_includes(m, self.required_crash_mode)]
            return 'requires crash-mode=%s' % ' or '.join(qualifying_modes)
        if self.requires_unsanitized and sanitized:
            return 'requires a build without sanitizers'
        return None


def collect_tests(crash_mode: str) -> List[Test]:
    tests: List[Test] = []
    filenames_by_test_name: Dict[str, str] = {}

    tests_dir = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', 'tests'))
    for filename in sorted(os.listdir(tests_dir)):
        # Only consider Python source files
        filename_noext, ext = os.path.splitext(filename)
        if ext.lower() != '.py':
            continue

        # Skip any hidden files, __init__.py, etc.
        if filename.startswith('.') or filename.startswith('__'):
            continue

        # Import the Python file as a module and check for a symbol named 'main'
        module = importlib.import_module(f'tests.{filename_noext}')
        if 'main' not in dir(module):
            raise ValueError('No main function defined in tests/%s' % filename)

        # Verify that 'main' is an async function with the expected signature
        test_main = getattr(module, 'main')
        if not inspect.iscoroutinefunction(test_main):
            raise ValueError('main function in tests/%s must be async' % filename)
        sig = inspect.signature(test_main)
        if len(sig.parameters) != 1:
            raise ValueError('main function in tests/%s takes %d parameter(s); expected 1' % (filename, len(sig.parameters)))

        # Verify that 'main' has a docstring with a test name on the first line
        doc = inspect.getdoc(test_main)
        if not doc:
            raise ValueError('main function in tests/%s has no docstring' % filename)
        name = doc.splitlines()[0].strip()
        if not name:
            raise ValueError('main function docstring in tests/%s does not specify test name as first line' % filename)

        # Require every test to have a unique name
        other_filename = filenames_by_test_name.get(name)
        if other_filename:
            raise ValueError('duplicate test name "%s" used in both tests/%s and tests/%s' % (name, other_filename, filename))
        filenames_by_test_name[name] = filename

        # Read the optional CRASH_MODE module attribute
        required_crash_mode = getattr(module, 'CRASH_MODE', None)
        if required_crash_mode is not None and required_crash_mode not in VALID_CRASH_MODES:
            raise ValueError('CRASH_MODE in tests/%s is %r; expected one of %s' % (filename, required_crash_mode, VALID_CRASH_MODES))

        # Read the optional REQUIRES_UNSANITIZED module attribute
        requires_unsanitized = getattr(module, 'REQUIRES_UNSANITIZED', False)
        if not isinstance(requires_unsanitized, bool):
            raise ValueError('REQUIRES_UNSANITIZED in tests/%s is %r; expected a bool' % (filename, requires_unsanitized))

        tests.append(Test(name, test_main, required_crash_mode, requires_unsanitized))

    return tests
