# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.
"""
A stand-in for Datadog's intake, which accepts every request that the SDK sends, so that
scenarios include the cost of uploading data without sending it anywhere.
"""
import http.server
import threading


class _Handler(http.server.BaseHTTPRequestHandler):
    # Keep connections open between requests, as a real intake does
    protocol_version = 'HTTP/1.1'

    def do_POST(self):
        # Read the whole body, so that the connection can be reused for the next request
        if 'chunked' in (self.headers.get('Transfer-Encoding') or '').lower():
            self._read_chunked_body()
        else:
            length = int(self.headers.get('Content-Length') or 0)
            if length > 0:
                self.rfile.read(length)
        self.send_response(202)
        self.send_header('Content-Length', '0')
        self.end_headers()

    def _read_chunked_body(self):
        # Each chunk is "<size in hex>\r\n<data>\r\n"; a chunk of size 0 ends the body,
        # followed by optional trailer lines and a blank line
        while True:
            size = int(self.rfile.readline().split(b';', 1)[0].strip() or b'0', 16)
            if size == 0:
                break
            self.rfile.read(size + 2)
        while self.rfile.readline().strip():
            pass

    def log_message(self, format, *args):
        pass


class StubIntake:
    """
    Serves on 127.0.0.1, on a port that the operating system chooses, from a background
    thread. Use as a context manager.
    """

    def __enter__(self) -> 'StubIntake':
        self._server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), _Handler)
        self._server.daemon_threads = True
        self._thread = threading.Thread(target=self._server.serve_forever, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, *exc_info):
        self._server.shutdown()
        self._server.server_close()
        self._thread.join()

    @property
    def url(self) -> str:
        host, port = self._server.server_address[:2]
        return f'http://{host}:{port}'
