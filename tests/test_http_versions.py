import asyncio
import gzip
import importlib.util
import os
import socket
import sys
import threading

import pytest
import pytest_httpbin.certs
from helpers import until
from hypercorn.asyncio import serve
from hypercorn.config import Config

import httpperf

GZIPPED = gzip.compress(b"hello world")
GZIP_BODIES = {"/gzip": GZIPPED, "/cut-gzip": GZIPPED[:-4]}


async def app(scope, receive, send):
    if scope["type"] != "http":
        return
    if scope["path"] in GZIP_BODIES:
        headers = [(b"content-encoding", b"gzip")]
        await send({"type": "http.response.start", "status": 200, "headers": headers})
        await send({"type": "http.response.body", "body": GZIP_BODIES[scope["path"]]})
        return
    if scope["path"] == "/gzip-on-two-lines":
        headers = [(b"content-encoding", b"gzip"), (b"content-encoding", b"gzip")]
        await send({"type": "http.response.start", "status": 200, "headers": headers})
        await send({"type": "http.response.body", "body": gzip.compress(GZIPPED)})
        return
    received = 0
    while scope["path"] == "/count":
        message = await receive()
        received += len(message.get("body", b""))
        if not message.get("more_body"):
            break
    await asyncio.sleep(0.5 if scope["path"] == "/slow" else 0.05)
    text = scope["http_version"] + (" %d" % received if scope["path"] == "/count" else "")
    await send({"type": "http.response.start", "status": 200, "headers": [(b"content-type", b"text/plain")]})
    await send({"type": "http.response.body", "body": text.encode()})


CA = pytest_httpbin.certs.where()


@pytest.fixture(scope="module")
def h2_url():
    certs = os.path.dirname(pytest_httpbin.certs.where())
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    config = Config()
    config.bind = ["127.0.0.1:%d" % port]
    if HTTP3:
        config.quic_bind = ["127.0.0.1:%d" % port]
    config.graceful_timeout = 0.1
    config.certfile = os.path.join(certs, "server.pem")
    config.keyfile = os.path.join(certs, "server.key")
    loop = asyncio.new_event_loop()
    started = threading.Event()
    stop = []

    async def run():
        stop.append(asyncio.Event())
        task = asyncio.ensure_future(serve(app, config, shutdown_trigger=stop[0].wait))
        while True:
            try:
                socket.create_connection(("127.0.0.1", port), timeout=0.1).close()
                break
            except OSError:
                await asyncio.sleep(0.01)
        started.set()
        await task

    thread = threading.Thread(target=loop.run_until_complete, args=(run(),), daemon=True)
    thread.start()
    started.wait(5)
    yield "https://127.0.0.1:%d/" % port
    loop.call_soon_threadsafe(stop[0].set)
    thread.join(5)
    loop.close()


def libcurl_has_http3():
    try:
        httpperf.Session(verify=CA, http_version="HTTP/3")
    except ValueError:
        return False
    return True


HTTP3 = sys.version_info >= (3, 9) and importlib.util.find_spec("aioquic") is not None and libcurl_has_http3()
needs_http3 = pytest.mark.skipif(
    not HTTP3, reason="needs libcurl with HTTP/3, aioquic, and Python 3.9+ (hypercorn's HTTP/3 server hangs on 3.8)"
)
ALL_VERSIONS = [pytest.param("HTTP/3", marks=needs_http3), "HTTP/2", "HTTP/1.1"]
MULTIPLEXED = [pytest.param("HTTP/3", marks=needs_http3), "HTTP/2"]


async def get_with(url, version):
    async with httpperf.Session(verify=CA, http_version=version) as s:
        return await s.get(url)


async def get_together(session, url, n):
    return await asyncio.gather(*(session.get(url) for _ in range(n)))


def limiter_host(owner):
    state = (owner._session if isinstance(owner, httpperf.Session) else owner._ae_loop)._limiter_state()
    (host,) = state["hosts"].values()
    usage = (1 if host["active"] else 0) if host["multiplexed"] else host["active"]
    assert state["connections"] == usage
    return host


@pytest.mark.parametrize(
    "version, server_saw", [pytest.param("HTTP/3", "3", marks=needs_http3), ("HTTP/2", "2"), ("HTTP/1.1", "1.1")]
)
async def test_requests_use_the_chosen_version(h2_url, version, server_saw):
    assert (await get_with(h2_url, version)).text == server_saw


async def pieces(count, size):
    for _ in range(count):
        yield b"x" * size


@pytest.mark.parametrize(
    "version, server_saw", [pytest.param("HTTP/3", "3", marks=needs_http3), ("HTTP/2", "2"), ("HTTP/1.1", "1.1")]
)
async def test_a_streamed_upload_uses_the_chosen_version(h2_url, version, server_saw):
    async with httpperf.Session(verify=CA, http_version=version) as s:
        response = await s.post(h2_url + "count", data=pieces(50, 10000))
    assert response.text == server_saw + " 500000"


@pytest.mark.parametrize("version", MULTIPLEXED)
async def test_a_streamed_upload_shares_the_connection(h2_url, version):
    async with httpperf.Session(verify=CA, connections="session", http_version=version) as s:
        first = await s.get(h2_url)
        upload = await s.post(h2_url + "count", data=pieces(3, 1000))
    assert first.connect_time > 0 and upload.connect_time == 0


@pytest.mark.parametrize("version", ALL_VERSIONS)
async def test_responses_report_their_version(h2_url, version):
    assert (await get_with(h2_url, version)).http_version == version


@pytest.mark.parametrize("version", ALL_VERSIONS)
async def test_a_gzip_body_is_decoded_over_every_version(h2_url, version):
    assert (await get_with(h2_url + "gzip", version)).body == b"hello world"


@pytest.mark.parametrize("version", ALL_VERSIONS)
async def test_content_encodings_on_two_lines_are_both_undone(h2_url, version):
    assert (await get_with(h2_url + "gzip-on-two-lines", version)).body == b"hello world"


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl accepts a cut-off gzip body", strict=True
)
@pytest.mark.parametrize("version", ALL_VERSIONS)
async def test_a_cut_off_gzip_body_is_an_error_over_every_version(h2_url, version):
    with pytest.raises(httpperf.RequestError):
        await get_with(h2_url + "cut-gzip", version)


@pytest.mark.parametrize("version", ALL_VERSIONS)
async def test_headers_arrive_over_every_version(h2_url, version):
    assert (await get_with(h2_url, version)).headers["Content-Type"] == "text/plain"


@pytest.mark.parametrize(
    "version, new_connections", [pytest.param("HTTP/3", 1, marks=needs_http3), ("HTTP/2", 1), ("HTTP/1.1", 5)]
)
async def test_concurrent_requests_share_a_connection(h2_url, version, new_connections):
    async with httpperf.Session(verify=CA, connections="session", http_version=version) as s:
        responses = await get_together(s, h2_url, 5)
    assert sum(r.connect_time > 0 for r in responses) == new_connections


async def two_batches_under_a_host_limit_of_2(url):
    async with httpperf.Session(verify=CA, connections="session", max_host_connections=2) as s:
        return await get_together(s, url, 6), await get_together(s, url, 6)


async def test_a_multiplexed_host_under_a_limit_uses_one_connection(h2_url):
    first, second = await two_batches_under_a_host_limit_of_2(h2_url)
    assert sum(r.connect_time > 0 for r in first + second) == 1


async def test_requests_queue_until_the_host_is_known_to_multiplex(h2_url):
    first, _ = await two_batches_under_a_host_limit_of_2(h2_url)
    assert sum(r.queue_time > 0 for r in first) == 6 - 2


async def test_requests_to_a_multiplexed_host_do_not_queue(h2_url):
    _, second = await two_batches_under_a_host_limit_of_2(h2_url)
    assert sum(r.queue_time > 0 for r in second) == 0


HYPERCORN_DROPS_RESET_STREAMS = pytest.mark.skip(
    reason="hypercorn closes the whole QUIC connection when curl 8.23 resets a cancelled stream"
)


@pytest.mark.parametrize("version", [pytest.param("HTTP/3", marks=HYPERCORN_DROPS_RESET_STREAMS), "HTTP/2"])
async def test_cancelling_one_stream_keeps_the_connection(h2_url, version):
    async with httpperf.Session(verify=CA, connections="session", http_version=version) as s:
        tasks = [asyncio.create_task(s.get(h2_url + "slow")) for _ in range(6)]
        await asyncio.sleep(0.3)
        for task in tasks[::2]:
            task.cancel()
        responses = await asyncio.gather(*tasks[1::2]) + [await s.get(h2_url)]
    assert sum(r.connect_time > 0 for r in responses) == 0


@pytest.mark.parametrize("version", MULTIPLEXED)
async def test_a_multiplexed_host_takes_one_limiter_slot(h2_url, version):
    async with httpperf.Session(verify=CA, connections="session", http_version=version, max_host_connections=2) as s:
        await s.get(h2_url)
        tasks = [asyncio.create_task(s.get(h2_url + "slow")) for _ in range(6)]
        assert await until(lambda: limiter_host(s) == {"active": 6, "waiting": 0, "multiplexed": True})
        await asyncio.gather(*tasks)


async def test_a_failed_request_does_not_stop_multiplexing(h2_url):
    async with httpperf.Session(verify=CA, connections="session", max_host_connections=2) as s:
        await s.get(h2_url)
        with pytest.raises(httpperf.Timeout):
            await s.get(h2_url + "slow", timeout=0.1)
        assert limiter_host(s)["multiplexed"] is True


async def test_the_limiter_follows_a_host_back_to_http1(h2_url):
    async with httpperf.Engine(max_host_connections=4) as engine:
        await httpperf.Session(verify=CA, engine=engine).get(h2_url)
        await httpperf.Session(verify=CA, engine=engine, http_version="HTTP/1.1").get(h2_url)
        assert limiter_host(engine)["multiplexed"] is False


async def new_connections_past_the_stream_limit(url, version, stream_limit):
    async with httpperf.Session(verify=CA, connections="session", http_version=version, stream_limit=stream_limit) as s:
        await s.get(url)
        responses = await get_together(s, url + "slow", 150)
    assert all(r.status_code == 200 for r in responses)
    return sum(r.connect_time > 0 for r in responses)


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl opens another connection", strict=True
)
@pytest.mark.parametrize("version", MULTIPLEXED)
async def test_requests_past_the_servers_stream_limit_wait_for_a_stream(h2_url, version):
    assert await new_connections_past_the_stream_limit(h2_url, version, "wait") == 0


@pytest.mark.parametrize("version", MULTIPLEXED)
async def test_requests_past_the_servers_stream_limit_may_open_another_connection(h2_url, version):
    assert await new_connections_past_the_stream_limit(h2_url, version, "connect") > 0


@pytest.mark.parametrize("version", MULTIPLEXED)
async def test_a_stream_cap_below_the_servers_opens_more_connections(h2_url, version):
    async with httpperf.Engine(max_streams_per_connection=5) as engine:
        s = httpperf.Session(verify=CA, engine=engine, http_version=version, stream_limit="connect")
        await s.get(h2_url)
        responses = await get_together(s, h2_url + "slow", 20)
    assert sum(r.connect_time > 0 for r in responses) >= 3


def test_a_negative_stream_cap_is_refused():
    with pytest.raises(ValueError):
        httpperf.Engine(max_streams_per_connection=-1)


def test_an_unknown_stream_limit_is_refused():
    with pytest.raises(ValueError):
        httpperf.Session(stream_limit="queue")
