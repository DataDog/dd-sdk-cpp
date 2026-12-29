# Unless explicitly stated otherwise all files in this repository are licensed under the
# Apache License Version 2.0.
#
# This product includes software developed at Datadog (https://www.datadoghq.com/).
# Copyright 2025-Present Datadog, Inc.

import re
from enum import Enum, auto

from lib.repl import ReplProcess
from lib.test import TestContext


HEADER_NAMES = {
    'datadog': {
        'x-datadog-trace-id', 'x-datadog-parent-id', 'x-datadog-sampling-priority',
        'x-datadog-origin', 'x-datadog-tags', 'baggage',
    },
    'b3': {'b3'},
    'b3multi': {'x-b3-traceid', 'x-b3-spanid', 'x-b3-sampled'},
    'tracecontext': {'traceparent', 'tracestate', 'baggage'},
}
DEFAULT_FORMATS = ('datadog', 'tracecontext')
TRACE_BLOCK = re.compile(r'^(?:> )?Request trace index: (\d+)\nHeaders:\n((?:  [^\n]+\n)*)',
                         re.MULTILINE)


def start_rum(t: TestContext, first_party_hosts: str) -> ReplProcess:
    p = t.spawn_repl()
    p.run(f"""
        set-config client-token fake-client-token
        set-config rum-application-id a991ca10-4004-4004-aabc-abcdef000001
        set-config first-party-hosts {first_party_hosts}
        set-config flush-on-stop
        create-core tracking-consent:granted
        register-rum
        start-core
        start-view network
    """)
    return p


def record_request(p: ReplProcess, adapter: int, host: str, key: str) -> str:
    url = f'https://{host}/{key}'
    p.run(f'get-trace-for-url adapter:{adapter} url:{url}')

    # Each lookup uses slot 0 because the preceding request already consumed it.
    p.run(f'start-resource {key} {url} method:get trace:0')
    p.run(f'stop-resource {key} status:200 size:1234 type:fetch')
    return url


# Extract the headers from the printed output, and the events that were submitted to
# the local test endpoint.
async def finish_rum(p: ReplProcess, urls: list[str]):
    p.run("""
        stop-view network
        stop-core
        exit
    """)
    await p.join()
    assert p.exitcode == 0, f'REPL exited with code {p.exitcode}\n{p.stderr}'

    # Filter out diagnostic lines that can be printed interleaved with the header
    # output ones.
    stdout = re.sub(r'\n(?:\x1b\[[0-9;]*m)?\[DATADOG [^\n]*\n', '', p.stdout)
    blocks = TRACE_BLOCK.findall(stdout)
    assert len(blocks) == len(urls), f'Expected {len(urls)} trace lookups, got {len(blocks)}'
    headers_by_url = {}
    for url, (slot, block) in zip(urls, blocks, strict=True):
        assert slot == '0', f'{url}: expected trace slot 0, got {slot}'
        headers = {}
        for line in block.splitlines():
            name, value = line.strip().split(': ', 1)
            name = name.lower()
            assert name not in headers, f'{url}: duplicate header {name}'
            headers[name] = value
        headers_by_url[url] = headers
    events = [event for req in p.requests if req.url.path == '/api/v2/rum'
              for event in req.ndjson]
    return headers_by_url, events


# Checks if the headers are the expected ones, and their contents. The IDs in the headers are compared
# with the ones in the _dd keys in the RUM request, applying the correct conversions (hex-dec, etc).
def check_request(headers, events, url, formats, sampled):
    want_names = set().union(*(HEADER_NAMES[fmt] for fmt in formats))
    assert headers.keys() == want_names, f'{url}: expected {want_names}, got {headers}'
    resources = [e for e in events if e['type'] == 'resource'
                 and e['resource']['url'] == url]
    assert len(resources) == 1, f'{url}: expected one resource event, got {resources}'
    dd = resources[0]['_dd']
    if not sampled:
        for field in ('trace_id', 'span_id', 'parent_span_id'):
            assert field not in dd, f'{url}: unexpected {field} in {dd}'

    sampling_flag = str(int(sampled))
    for fmt in formats:
        if fmt == 'datadog':
            tags = dict(tag.split('=', 1) for tag in headers['x-datadog-tags'].split(','))
            trace_id = tags['_dd.p.tid'] + f"{int(headers['x-datadog-trace-id']):016x}"
            span_id = int(headers['x-datadog-parent-id'])
            flag = headers['x-datadog-sampling-priority']
        elif fmt == 'tracecontext':
            _, trace_id, span_hex, flags = headers['traceparent'].split('-')
            span_id = int(span_hex, 16)
            assert flags in ('00', '01'), f'{url}: unexpected traceparent flags {flags}'
            flag = flags[-1]
        elif fmt == 'b3':
            trace_id, span_hex, flag = headers['b3'].split('-')
            span_id = int(span_hex, 16)
        else:
            trace_id = headers['x-b3-traceid']
            span_id = int(headers['x-b3-spanid'], 16)
            flag = headers['x-b3-sampled']

        assert flag == sampling_flag, f'{url}: {fmt} sampling flag was {flag}'
        if sampled:
            assert dd.get('trace_id') == trace_id, f'{url}: {fmt} trace ID mismatch in {dd}'
            assert dd.get('span_id') == str(span_id), f'{url}: {fmt} span ID mismatch in {dd}'
            assert dd.get('rule_psr') == 1.0, f'{url}: expected a 100% sample rate in {dd}'


# Configures both core and two network adapters, the second one with a few overrides.
# Then, runs two requests per host (one of each per adapter). Finally, it grabs the
# output data and checks if everything is consistent between the generated headers and
# the RUM resource event.
async def check_first_party_hosts(t: TestContext):
    p = start_rum(t, 'default.example.com=default dd.example.com=datadog '
                  'b3.example.com=b3 b3multi.example.com=b3multi w3c.example.com=tracecontext')
    p.run("""
        create-network-adapter policy:all rate:100
        create-network-adapter policy:all rate:100 dd.example.com=b3,tracecontext b3multi.example.com=none extra.example.com=datadog
    """)
    # Each row gives the header formats for the core adapter and the custom adapter.
    hosts = [
        ('default.example.com', DEFAULT_FORMATS, DEFAULT_FORMATS),
        ('dd.example.com', ('datadog',), ('b3', 'tracecontext')),
        ('b3.example.com', ('b3',), ('b3',)),
        ('b3multi.example.com', ('b3multi',), ()),
        ('w3c.example.com', ('tracecontext',), ('tracecontext',)),
        ('extra.example.com', (), ('datadog',)),
        ('unrelated.example.net', (), ()),
    ]
    cases = []
    # For each host, expected formats for the first adapter (the core config)
    # and the second adapter (core mixed with overrides)
    for host, core_formats, custom_formats in hosts:
        # For each of the defined adapters, create a tuple with the adapter index,
        # and the expected formats. Ex: for the second line in hosts, creates:
        #  (0, ('datadog'))
        #  (1, ('b3', 'tracecontext'))
        for adapter, formats in enumerate((core_formats, custom_formats)):
            url = record_request(p, adapter, host, f'{host}-{adapter}')
            cases.append((url, formats))

    headers, events = await finish_rum(p, [url for url, _ in cases])
    for url, formats in cases:
        check_request(headers[url], events, url, formats, sampled=bool(formats))


# Tries the 4 combinations between sample policies (All, Sampled) and requests that are
# indeed sampled, or not, given their sample rate.
async def check_sampling_policies(t: TestContext):
    class HeaderState(Enum):
        SAMPLED = auto()
        UNSAMPLED = auto()
        ABSENT = auto()

    p = start_rum(t, 'default.example.com=default')
    cases = [
        ('all', 100, HeaderState.SAMPLED),
        ('all', 0, HeaderState.UNSAMPLED),
        ('sampled', 100, HeaderState.SAMPLED),
        ('sampled', 0, HeaderState.ABSENT),
    ]
    urls = []
    for adapter, (policy, rate, _) in enumerate(cases):
        p.run(f'create-network-adapter policy:{policy} rate:{rate}')
        urls.append(record_request(p, adapter, 'default.example.com', f'{policy}-{rate}'))

    headers, events = await finish_rum(p, urls)
    for url, (_, _, expected) in zip(urls, cases, strict=True):
        formats = () if expected == HeaderState.ABSENT else DEFAULT_FORMATS
        check_request(headers[url], events, url, formats, sampled=expected == HeaderState.SAMPLED)


async def main(t: TestContext):
    """RUM: network instrumentation"""
    await check_first_party_hosts(t)
    await check_sampling_policies(t)
