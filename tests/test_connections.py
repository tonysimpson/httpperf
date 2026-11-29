import asyncio
import http.server
import socket
import struct
import sys
import threading
import time

import pytest
from helpers import until

import httpperf


class CountingHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    disable_nagle_algorithm = True
    open_connections = 0

    def setup(self):
        super().setup()
        CountingHandler.open_connections += 1

    def finish(self):
        super().finish()
        CountingHandler.open_connections -= 1

    def do_GET(self):
        if self.path == "/slow":
            time.sleep(0.05)
        self.send_response(200)
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"ok")

    def log_message(self, *args):
        pass


@pytest.fixture(scope="module")
def url():
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), CountingHandler)
    threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True).start()
    yield "http://127.0.0.1:%d/" % server.server_address[1]
    server.shutdown()
    server.server_close()


def unused_port():
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    return port


HELD = []


def refusing_url(host):
    sock = socket.socket()
    sock.bind((host, 0))
    HELD.append(sock)
    return "http://%s:%d" % (host, sock.getsockname()[1])


@pytest.fixture
def silent_url():
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    sock.listen(8)
    yield "http://127.0.0.1:%d/" % sock.getsockname()[1]
    sock.close()


@pytest.fixture
def full_url():
    if sys.platform == "darwin":
        yield "http://127.0.0.2:9/"
        return
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    sock.listen(0)
    filler = socket.create_connection(sock.getsockname())
    yield "http://127.0.0.1:%d/" % sock.getsockname()[1]
    filler.close()
    sock.close()


async def get_together(session, url, n):
    return await asyncio.gather(*(session.get(url) for _ in range(n)))


async def seconds_to_time_out(request):
    start = time.monotonic()
    with pytest.raises(httpperf.Timeout):
        await request
    return time.monotonic() - start


def connections_to_server():
    return CountingHandler.open_connections


async def test_closing_a_session_closes_its_connections(url):
    s = httpperf.Session(connections="session")
    await s.get(url)
    assert await until(lambda: connections_to_server() == 1)
    s.close()
    assert await until(lambda: connections_to_server() == 0)


async def test_a_closed_session_refuses_requests(url):
    s = httpperf.Session()
    s.close()
    with pytest.raises(RuntimeError):
        await s.get(url)


@pytest.mark.parametrize("connections, new_connections", [("session", [True, False]), ("none", [True, True])])
async def test_connection_reuse(url, connections, new_connections):
    async with httpperf.Session(connections=connections) as s:
        assert [(await s.get(url)).connect_time > 0 for _ in new_connections] == new_connections


@pytest.mark.parametrize("connections", ["shared", "none"])
@pytest.mark.parametrize("limits, allowed", [({"max_host_connections": 2}, 2), ({"max_total_connections": 3}, 3)])
async def test_requests_over_an_engine_limit_queue(url, limits, allowed, connections):
    async with httpperf.Engine(**limits) as engine:
        responses = await get_together(httpperf.Session(engine=engine, connections=connections), url + "slow", 6)
    assert sum(r.queue_time > 0 for r in responses) == 6 - allowed


@pytest.mark.parametrize("limits, allowed", [({"max_host_connections": 2}, 2), ({"max_total_connections": 3}, 3)])
async def test_engine_limits_cap_new_connections(url, limits, allowed):
    async with httpperf.Engine(**limits) as engine:
        responses = await get_together(httpperf.Session(engine=engine), url + "slow", 6)
    assert sum(r.connect_time > 0 for r in responses) == allowed


async def test_max_idle_connections(url):
    async with httpperf.Engine(max_idle_connections=1) as engine:
        s = httpperf.Session(engine=engine)
        await get_together(s, url + "slow", 3)
        responses = await get_together(s, url + "slow", 3)
    assert sum(r.connect_time > 0 for r in responses) == 3 - 1


@pytest.mark.parametrize("options, wait", [({"idle_timeout": 0}, 1.1), ({"max_connection_age": 1}, 2.1)])
async def test_expired_connections_are_not_reused(url, options, wait):
    async with httpperf.Session(connections="session", **options) as s:
        await s.get(url)
        await asyncio.sleep(wait)
        assert (await s.get(url)).connect_time > 0


@pytest.mark.parametrize(
    "limits, hosts, queued",
    [({"max_host_connections": 2}, ["127.0.0.1"], 6 - 2), ({"max_connections": 3}, ["127.0.0.1", "localhost"], 6 - 3)],
)
async def test_requests_over_a_session_limit_queue(url, limits, hosts, queued):
    urls = [url.replace("127.0.0.1", host) + "slow" for host in hosts for _ in range(6 // len(hosts))]
    async with httpperf.Session(connections="session", **limits) as s:
        responses = await asyncio.gather(*(s.get(u) for u in urls))
    assert sum(r.queue_time > 0 for r in responses) == queued


async def test_queue_time_is_not_client_lag(url):
    async with httpperf.Session(connections="session", max_host_connections=2) as s:
        responses = await get_together(s, url + "slow", 6)
    assert max(r.client_lag - r.queue_time for r in responses) < 0.05


async def test_async_with_closes_the_session(url):
    async with httpperf.Session() as s:
        await s.get(url)
    with pytest.raises(RuntimeError):
        await s.get(url)


async def test_with_closes_the_session(url):
    with httpperf.Session() as s:
        await s.get(url)
    with pytest.raises(RuntimeError):
        await s.get(url)


async def test_async_with_stops_the_engine(url):
    async with httpperf.Engine() as engine:
        await httpperf.Session(engine=engine).get(url)
    engine._thread.join(2)
    assert not engine._thread.is_alive()


def test_with_stops_the_engine():
    with httpperf.Engine() as engine:
        pass
    engine._thread.join(2)
    assert not engine._thread.is_alive()


async def test_timeout(silent_url):
    async with httpperf.Session() as s:
        assert await seconds_to_time_out(s.get(silent_url, timeout=0.2)) == pytest.approx(0.2, abs=0.05)


async def test_connect_timeout(full_url):
    async with httpperf.Session() as s:
        assert await seconds_to_time_out(s.get(full_url, connect_timeout=0.2)) == pytest.approx(0.2, abs=0.05)


async def test_a_session_timeout_applies_to_its_requests(url):
    async with httpperf.Session(timeout=0.01) as s:
        await seconds_to_time_out(s.get(url + "slow"))


@pytest.mark.parametrize("timeout", [0, 1])
async def test_a_request_timeout_overrides_the_sessions(url, timeout):
    async with httpperf.Session(timeout=0.01) as s:
        assert (await s.get(url + "slow", timeout=timeout)).status_code == 200


@pytest.mark.parametrize("timeout", [-1, float("nan")])
async def test_invalid_timeouts_are_refused(url, timeout):
    async with httpperf.Session() as s:
        with pytest.raises(ValueError):
            await s.get(url, timeout=timeout)


async def test_a_timeout_must_be_a_number(url):
    async with httpperf.Session() as s:
        with pytest.raises(TypeError):
            await s.get(url, connect_timeout="1")


async def test_a_refused_connection_names_the_port():
    port = unused_port()
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError, match=r"\b%d\b" % port):
            await s.get("http://127.0.0.1:%d/" % port)


async def test_a_refused_connection_has_curls_error_code():
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError) as e:
            await s.get("http://127.0.0.1:%d/" % unused_port())
    assert e.value.code == 7


async def test_timings_are_in_order(url):
    async with httpperf.Session() as s:
        r = await s.get(url + "slow")
    if r.posttransfer_time is None:
        pytest.skip("libcurl older than 8.10")
    assert r.pretransfer_time <= r.posttransfer_time < r.starttransfer_time <= r.total_time


async def test_server_time_is_the_wait_after_sending(url):
    async with httpperf.Session() as s:
        r = await s.get(url + "slow")
    if r.posttransfer_time is None:
        pytest.skip("libcurl older than 8.10")
    assert 0.05 <= r.starttransfer_time - r.posttransfer_time < 0.5


async def test_client_lag_is_small_when_idle(url):
    async with httpperf.Session() as s:
        r = await s.get(url)
    assert 0 <= r.client_lag < 0.01


@pytest.fixture
def proxy_environment(monkeypatch):
    for name in (
        "http_proxy",
        "HTTP_PROXY",
        "https_proxy",
        "HTTPS_PROXY",
        "all_proxy",
        "ALL_PROXY",
        "no_proxy",
        "NO_PROXY",
    ):
        monkeypatch.delenv(name, raising=False)
    return monkeypatch


DEAD_PROXY = refusing_url("127.0.0.1")


async def went_through(wire, url):
    async with httpperf.Session() as s:
        await s.get(url)
    return len(wire.requests) > 0


@pytest.mark.parametrize(
    "environment, proxied",
    [
        ({}, False),
        ({"http_proxy": "PROXY"}, True),
        ({"http_proxy": "PROXY", "NO_PROXY": "127.0.0.1"}, False),
        ({"ALL_PROXY": "PROXY"}, True),
        ({"HTTP_PROXY": "PROXY"}, False),
    ],
)
async def test_proxy_environment(url, wire, proxy_environment, environment, proxied):
    for name, value in environment.items():
        proxy_environment.setenv(name, value.replace("PROXY", wire.url))
    assert await went_through(wire, url) == proxied


async def test_a_session_keeps_the_proxy_environment_it_was_made_with(url, proxy_environment):
    async with httpperf.Session() as s:
        proxy_environment.setenv("http_proxy", DEAD_PROXY)
        assert (await s.get(url)).status_code == 200


async def new_connections_while_responses_arrive(engine, url):
    busy = httpperf.Session(engine=engine)
    done = False

    async def traffic():
        while not done:
            await busy.get(url)

    workers = [asyncio.create_task(traffic()) for _ in range(20)]
    sessions = [httpperf.Session(engine=engine, connections="session") for _ in range(350)]
    responses = await asyncio.gather(*(s.get(url) for s in sessions))
    for s in sessions:
        s.close()
    done = True
    await asyncio.gather(*workers)
    return [r.status_code for r in responses]


async def test_many_new_connections_while_responses_arrive(server):
    for _ in range(4):
        async with httpperf.Engine() as engine:
            assert await new_connections_while_responses_arrive(engine, server.url) == [200] * 350


async def try_get(url):
    async with httpperf.Session() as s:
        try:
            await s.get(url)
        except httpperf.RequestError:
            pass


@pytest.mark.parametrize("scheme", ["http", "https"])
async def test_a_schemes_proxy_beats_all_proxy(wire, other_wire, proxy_environment, scheme):
    wire.reply = other_wire.reply = b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n"
    proxy_environment.setenv(scheme + "_proxy", wire.url)
    proxy_environment.setenv("all_proxy", other_wire.url)
    await try_get(scheme + "://example.invalid/")
    assert (len(wire.requests), len(other_wire.requests)) == (1, 0)


@pytest.mark.parametrize("no_proxy", ["127.0.0.1", "*", "localhost,127.0.0.1", " 127.0.0.1 "])
async def test_no_proxy_forms(url, wire, proxy_environment, no_proxy):
    proxy_environment.setenv("http_proxy", wire.url)
    proxy_environment.setenv("no_proxy", no_proxy)
    assert not await went_through(wire, url)


@pytest.mark.parametrize("no_proxy", ["example.invalid", ".invalid", "invalid"])
async def test_no_proxy_matches_domains(wire, proxy_environment, no_proxy):
    proxy_environment.setenv("http_proxy", wire.url)
    proxy_environment.setenv("no_proxy", no_proxy)
    await try_get("http://example.invalid/")
    assert wire.requests == []


async def test_a_proxied_request_uses_the_absolute_url(wire, proxy_environment):
    proxy_environment.setenv("http_proxy", wire.url)
    async with httpperf.Session() as s:
        await s.get("http://example.invalid/x?a=1")
    assert wire.head().startswith("GET http://example.invalid/x?a=1 HTTP/1.1\r\n")


async def test_proxy_credentials_come_from_the_proxy_url(wire, proxy_environment):
    proxy_environment.setenv("http_proxy", wire.url.replace("//", "//user:pw@"))
    async with httpperf.Session() as s:
        await s.get("http://example.invalid/")
    assert "\r\nProxy-Authorization: Basic dXNlcjpwdw==" in wire.head()


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl waits for a CRLF blank line", strict=True
)
async def test_a_proxy_reply_with_bare_lf_line_endings_fails_without_waiting(wire, proxy_environment):
    proxy_environment.setenv("https_proxy", wire.url)
    wire.reply = b"HTTP/1.1 200 OK\n\n"
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError) as caught:
            await s.get("https://example.invalid/", timeout=3)
    assert not isinstance(caught.value, httpperf.Timeout)


async def test_an_https_request_tunnels_through_the_proxy(wire, proxy_environment):
    proxy_environment.setenv("https_proxy", wire.url)
    wire.reply = b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n"
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError):
            await s.get("https://example.invalid/")
    assert wire.head().startswith("CONNECT example.invalid:443 HTTP/1.1\r\n")


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf",
    reason="curl reuses the connection unless the server echoes Connection: close",
    strict=True,
)
async def test_a_request_sent_with_connection_close_does_not_leave_its_connection_for_reuse(wire, s):
    await s.get(wire.url, headers={"Connection": "close"})
    await s.get(wire.url)
    assert wire.connections == 2


def reset_the_second_request(listener):
    first, _ = listener.accept()
    reader = first.makefile("rb")
    while reader.readline() != b"\r\n":
        pass
    first.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
    while reader.readline() != b"\r\n":
        pass
    first.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    reader.close()
    first.close()
    second, _ = listener.accept()
    with second, second.makefile("rb") as reader:
        while reader.readline() != b"\r\n":
            pass
        second.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")


async def test_a_get_reset_on_a_reused_connection_is_retried(s):
    listener = socket.create_server(("127.0.0.1", 0))
    threading.Thread(target=reset_the_second_request, args=(listener,), daemon=True).start()
    url = "http://127.0.0.1:%d/" % listener.getsockname()[1]
    await s.get(url)
    assert (await s.get(url)).body == b"ok"
    listener.close()


def silent_ipv6_then_working_ipv4():
    for _ in range(20):
        silent = socket.socket(socket.AF_INET6)
        silent.bind(("::1", 0))
        port = silent.getsockname()[1]
        working = socket.socket()
        try:
            working.bind(("127.0.0.1", port))
        except OSError:
            silent.close()
            working.close()
            continue
        silent.listen(0)
        filler = socket.create_connection(("::1", port))
        working.listen()
        return silent, filler, working, port
    raise RuntimeError("no free port on both addresses")


def answer_once(listener):
    connection, _ = listener.accept()
    with connection, connection.makefile("rb") as reader:
        while reader.readline() != b"\r\n":
            pass
        connection.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")


@pytest.mark.skipif(sys.platform == "darwin", reason="a full listen queue doesn't drop connections on macOS")
async def test_a_first_address_that_never_answers_leaves_time_for_the_next(s):
    if [a[4][0] for a in socket.getaddrinfo("localhost", 80, type=socket.SOCK_STREAM)][:2] != ["::1", "127.0.0.1"]:
        pytest.skip("localhost doesn't resolve to ::1 then 127.0.0.1")
    silent, filler, working, port = silent_ipv6_then_working_ipv4()
    threading.Thread(target=answer_once, args=(working,), daemon=True).start()
    try:
        assert (await s.get("http://localhost:%d/" % port, connect_timeout=2)).body == b"ok"
    finally:
        for sock in (filler, silent, working):
            sock.close()


async def test_a_direct_request_does_not_use_a_proxied_connection(wire, other_wire, proxy_environment):
    async with httpperf.Engine() as engine:
        proxy_environment.setenv("http_proxy", other_wire.url)
        proxied = httpperf.Session(engine=engine)
        proxy_environment.delenv("http_proxy")
        direct = httpperf.Session(engine=engine)
        await proxied.get(wire.url + "/a")
        await direct.get(wire.url + "/b")
    assert [wire.target(), other_wire.target()] == ["/b", wire.url + "/a"]


async def test_an_http_1_0_response_without_keep_alive_is_not_reused(wire, s):
    wire.reply = b"HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nok"
    await s.get(wire.url)
    await s.get(wire.url)
    assert wire.connections == 2


async def test_bytes_after_a_response_are_not_read_as_the_next_one(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nokHTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nstray"
    await s.get(wire.url)
    await asyncio.sleep(0.1)
    assert (await s.get(wire.url)).body == b"ok"


class DropAfterFirstServer:
    def __init__(self):
        self.connections = 0
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.url = "http://127.0.0.1:%d/" % self.listener.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            connection, _ = self.listener.accept()
            self.connections += 1
            threading.Thread(target=self.handle, args=(connection, self.connections == 1), daemon=True).start()

    def handle(self, connection, answer_first):
        with connection, connection.makefile("rb") as reader:
            if answer_first:
                self.read_head(reader)
                connection.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
            self.read_head(reader)
            connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))

    def read_head(self, reader):
        while reader.readline() not in (b"\r\n", b""):
            pass


async def test_a_retry_that_fails_is_not_retried_again(s):
    server = DropAfterFirstServer()
    await s.get(server.url)
    with pytest.raises(httpperf.RequestError):
        await s.get(server.url)
    assert server.connections == 2
