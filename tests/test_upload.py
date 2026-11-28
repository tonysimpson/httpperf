import asyncio
import socket
import struct
import threading

import pytest
from helpers import BIG

import httpperf


@pytest.fixture
def big_file(tmp_path):
    path = tmp_path / "big"
    path.write_bytes(BIG)
    with open(path, "rb") as f:
        yield f


def pieces():
    for i in range(0, len(BIG), 100000):
        yield BIG[i : i + 100000]


async def test_a_file_is_uploaded_whole(s, server, big_file):
    assert (await s.post(server.url, data=big_file)).body == BIG


async def test_a_file_is_sent_with_its_length(s, server, big_file):
    assert (await s.post(server.url, data=big_file)).headers["x-chunked"] == "False"


async def test_a_file_is_sent_with_no_content_type(s, server, big_file):
    assert (await s.post(server.url, data=big_file)).headers["x-content-type"] == ""


async def test_an_iterable_is_uploaded_whole(s, server):
    assert (await s.put(server.url, data=pieces())).body == BIG


async def test_an_iterable_is_sent_chunked(s, server):
    assert (await s.put(server.url, data=pieces())).headers["x-chunked"] == "True"


async def test_an_async_iterable_is_uploaded_whole(s, server):
    async def chunks():
        for piece in pieces():
            yield piece

    assert (await s.post(server.url, data=chunks())).body == BIG


async def test_a_slow_source_pauses_the_transfer(s, server):
    async def slow():
        yield b"a"
        await asyncio.sleep(0.1)
        yield b"b"

    assert (await s.post(server.url, data=slow())).paused_time > 0.05


async def test_other_requests_carry_on_while_an_upload_waits(s, server):
    others = asyncio.Event()

    async def waiting():
        yield b"a"
        await others.wait()

    upload = asyncio.ensure_future(s.post(server.url, data=waiting()))
    assert (await s.get(server.url)).body == b"ok"
    others.set()
    assert (await upload).body == b"a"


@pytest.mark.skipif(
    getattr(httpperf._httpperf, "libcurl_version_num", 0x080700) < 0x080700,
    reason="before libcurl 8.7, a short upload waits for the rest until the timeout",
)
async def test_an_iterable_shorter_than_its_content_length_fails_without_waiting(s, server):
    with pytest.raises(httpperf.RequestError) as failure:
        await s.post(server.url, data=iter([b"hello"]), headers={"Content-Length": "10"}, timeout=5)
    assert not isinstance(failure.value, httpperf.Timeout)


async def test_an_error_in_the_source_is_raised(s, server):
    def failing():
        yield b"a"
        raise OSError("disk gone")

    with pytest.raises(OSError, match="disk gone"):
        await s.post(server.url, data=failing())


async def test_a_large_body_is_sent_without_expect(s, server):
    assert (await s.post(server.url, data=BIG)).headers["x-expect"] == ""


async def test_an_expect_header_that_is_set_is_kept(s, server):
    r = await s.post(server.url, data=BIG, headers={"Expect": "100-continue"})
    assert r.headers["x-expect"] == "100-continue"


async def test_a_307_redirect_sends_the_file_again(s, server, big_file):
    assert (await s.post(server.url + "/redirect/307", data=big_file)).body == BIG


async def test_a_307_redirect_cannot_send_an_iterable_again(s, server):
    with pytest.raises(httpperf.RequestError, match="sent again"):
        await s.post(server.url + "/redirect/307", data=pieces())


async def test_a_303_redirect_after_an_upload_is_a_get(s, server, big_file):
    assert (await s.post(server.url + "/redirect/303", data=big_file)).body == b"ok"


OK = b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"


class DroppingServer:
    def __init__(self):
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.url = "http://127.0.0.1:%d/" % self.listener.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        handle = self.drop_the_second_request
        while True:
            connection, _ = self.listener.accept()
            threading.Thread(target=handle, args=(connection,), daemon=True).start()
            handle = self.answer

    def drop_the_second_request(self, connection):
        reader = connection.makefile("rb")
        self.read_head(reader)
        connection.sendall(OK)
        self.read_head(reader)
        reader.read(1000)
        connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        reader.close()
        connection.close()

    def answer(self, connection):
        with connection, connection.makefile("rb") as reader:
            while (length := self.read_head(reader)) is not None:
                reader.read(length)
                connection.sendall(OK)

    def read_head(self, reader):
        length = 0
        while (line := reader.readline()) != b"\r\n":
            if not line:
                return None
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":")[1])
        return length


async def test_an_upload_on_a_closed_reused_connection_is_an_error(s, big_file):
    server = DroppingServer()
    await s.get(server.url)
    with pytest.raises(httpperf.RequestError):
        await s.post(server.url, data=big_file)


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf",
    reason="curl doesn't retry when the reset comes while it is sending the body",
    strict=False,
)
async def test_an_in_memory_upload_on_a_closed_reused_connection_is_sent_again_whole(s):
    server = DroppingServer()
    await s.get(server.url)
    assert (await s.post(server.url, data=BIG)).body == b"ok"


async def test_an_iterable_upload_on_a_closed_reused_connection_is_an_error(s):
    server = DroppingServer()
    await s.get(server.url)
    with pytest.raises(httpperf.RequestError):
        await s.post(server.url, data=pieces())


async def test_an_upload_can_be_retried_after_a_closed_connection(s, big_file):
    server = DroppingServer()
    await s.get(server.url)
    with pytest.raises(httpperf.RequestError):
        await s.post(server.url, data=big_file)
    big_file.seek(0)
    assert (await s.post(server.url, data=big_file)).body == b"ok"


TOO_BIG = b"HTTP/1.1 413 Content Too Large\r\nContent-Length: 7\r\n%s\r\ntoo big"


class EarlyReplyServer:
    def __init__(self, close):
        self.close = close
        self.connections = 0
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.url = "http://127.0.0.1:%d/" % self.listener.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            connection, _ = self.listener.accept()
            self.connections += 1
            threading.Thread(target=self.handle, args=(connection,), daemon=True).start()

    def handle(self, connection):
        connection.settimeout(5)
        with connection, connection.makefile("rb") as reader:
            while (length := DroppingServer.read_head(None, reader)) is not None:
                if length < len(BIG):
                    reader.read(length)
                    connection.sendall(OK)
                    continue
                connection.sendall(TOO_BIG % (b"Connection: close\r\n" if self.close else b""))
                if self.close:
                    while reader.read(65536):
                        pass
                    return
                reader.read(length)


async def test_a_reply_before_a_file_upload_ends_is_delivered(s, big_file):
    server = EarlyReplyServer(close=True)
    assert (await s.post(server.url, data=big_file)).status_code == 413


async def test_a_reply_before_an_iterable_upload_ends_is_delivered(s):
    server = EarlyReplyServer(close=True)
    assert (await s.post(server.url, data=pieces(), headers={"Content-Length": str(len(BIG))})).status_code == 413


async def test_a_reply_before_an_in_memory_upload_ends_is_delivered(s):
    server = EarlyReplyServer(close=True)
    assert (await s.post(server.url, data=BIG)).status_code == 413


async def test_a_request_after_an_early_reply_that_closes_succeeds(s, big_file):
    server = EarlyReplyServer(close=True)
    await s.post(server.url, data=big_file)
    assert (await s.get(server.url)).body == b"ok"


async def test_a_request_after_an_early_reply_that_keeps_the_connection_succeeds(s, big_file):
    server = EarlyReplyServer(close=False)
    await s.post(server.url, data=big_file)
    assert (await s.get(server.url)).body == b"ok"
