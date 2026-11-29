import asyncio
import gzip
import socket
import threading
import time
import zlib

import pytest

import httpperf

unsolicited_coding_accepted_before_curl_8_14 = pytest.mark.xfail(
    getattr(httpperf._httpperf, "libcurl_version_num", 0x080E00) < 0x080E00,
    reason="libcurl before 8.14 passes a gzip transfer coding through",
    strict=True,
)


def reply(wire, head, body=b""):
    wire.reply = head.replace(b"\n", b"\r\n") + b"\r\n" + body


@pytest.mark.parametrize(
    "content_type, encoding",
    [
        ('text/html; charset="utf-8"', "utf-8"),
        ("text/html; Charset=UTF-8", "UTF-8"),
        ("text/html; charset=", "latin1"),
        ("text/html; charset", "latin1"),
    ],
)
async def test_unusual_charsets(wire, s, content_type, encoding):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Type: %s\nContent-Length: 0\n" % content_type.encode())
    assert (await s.get(wire.url)).encoding == encoding


async def test_a_non_ascii_reason_phrase(wire, s):
    reply(wire, b"HTTP/1.1 200 \xc3\xa9t\xe9\nContent-Length: 0\n")
    r = await s.get(wire.url)
    assert (r.ok, isinstance(r.reason, str)) == (True, True)


async def test_json_is_parsed_whatever_the_content_type(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Type: text/plain\nContent-Length: 8\n", b'{"a": 1}')
    assert (await s.get(wire.url)).json() == {"a": 1}


async def test_text_of_a_binary_body_does_not_raise(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Type: application/pdf\nContent-Length: 4\n", b"\xff\xfe\x00\x81")
    assert len((await s.get(wire.url)).text) == 4


async def test_repeated_identical_headers(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nServer: a\nServer: a\nContent-Length: 0\n")
    assert (await s.get(wire.url)).headers["Server"] == "a, a"


@pytest.mark.parametrize("encoding", ["gzip", "br", "zstd"])
async def test_a_head_with_a_content_encoding_has_no_body(wire, s, encoding):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: %s\nContent-Length: 100\n" % encoding.encode())
    assert (await s.head(wire.url)).body == b""


@pytest.mark.parametrize("status", [204, 304])
async def test_an_empty_response_with_a_content_encoding(wire, s, status):
    reply(wire, b"HTTP/1.1 %d X\nContent-Encoding: gzip\n" % status)
    assert (await s.get(wire.url)).body == b""


async def test_an_empty_gzip_body(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: gzip\nContent-Length: 0\n")
    assert (await s.get(wire.url)).body == b""


async def test_a_body_gzipped_twice(wire, s):
    body = gzip.compress(gzip.compress(b"hello"))
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: gzip, gzip\nContent-Length: %d\n" % len(body), body)
    assert (await s.get(wire.url)).body == b"hello"


async def test_x_gzip_is_decoded_as_gzip(wire, s):
    body = gzip.compress(b"hello")
    wire.reply = b"HTTP/1.1 200 OK\r\nContent-Encoding: x-gzip\r\nContent-Length: %d\r\n\r\n%s" % (len(body), body)
    assert (await s.get(wire.url)).body == b"hello"


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl stops after the first gzip member", strict=True
)
async def test_a_gzip_body_of_several_members(wire, s):
    body = gzip.compress(b"hello ") + gzip.compress(b"world")
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: gzip\nContent-Length: %d\n" % len(body), body)
    assert (await s.get(wire.url)).body == b"hello world"


@pytest.mark.parametrize("wbits", [zlib.MAX_WBITS, -zlib.MAX_WBITS])
async def test_deflate_with_and_without_a_zlib_header(wire, s, wbits):
    c = zlib.compressobj(wbits=wbits)
    body = c.compress(b"hello") + c.flush()
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: deflate\nContent-Length: %d\n" % len(body), body)
    assert (await s.get(wire.url)).body == b"hello"


async def test_a_head_with_a_length_leaves_the_connection_usable(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 5\n")
    await s.head(wire.url)
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 2\n", b"ok")
    assert (await s.get(wire.url)).body == b"ok"


async def test_a_102_before_the_response(wire, s):
    reply(wire, b"HTTP/1.1 102 Processing\n\nHTTP/1.1 200 OK\nContent-Length: 2\n", b"ok")
    r = await s.get(wire.url)
    assert (r.status_code, r.body) == (200, b"ok")


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl waits for the switched protocol", strict=True
)
async def test_a_101_to_a_request_that_did_not_upgrade_leaves_no_broken_connection(wire, s):
    reply(wire, b"HTTP/1.1 101 Switching Protocols\nUpgrade: h2c\nConnection: Upgrade\n")
    await s.get(wire.url, headers={"Upgrade": "h2c", "Connection": "Upgrade"}, timeout=1)
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 2\n", b"ok")
    assert (await s.get(wire.url, timeout=1)).body == b"ok"


async def test_a_204_with_a_content_length(wire, s):
    reply(wire, b"HTTP/1.1 204 No Content\nContent-Length: 5\n", b"stray")
    assert (await s.get(wire.url)).body == b""


async def test_a_204_with_a_body_leaves_no_broken_connection(wire, s):
    reply(wire, b"HTTP/1.1 204 No Content\n", b"stray")
    await s.get(wire.url)
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 2\n", b"ok")
    assert (await s.get(wire.url)).body == b"ok"


async def test_a_304_with_a_body_leaves_no_broken_connection(wire, s):
    reply(wire, b"HTTP/1.1 304 Not Modified\n", b"stray")
    await s.get(wire.url)
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 2\n", b"ok")
    assert (await s.get(wire.url)).body == b"ok"


async def test_a_head_answered_with_a_body_leaves_no_broken_connection(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 5\n", b"stray")
    await s.head(wire.url)
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 2\n", b"ok")
    assert (await s.get(wire.url)).body == b"ok"


def late_stray_body(listener):
    while True:
        try:
            connection, _ = listener.accept()
        except OSError:
            return
        with connection:
            reader = connection.makefile("rb")
            while (line := reader.readline()) not in (b"", b"\r\n"):
                pass
            connection.sendall(b"HTTP/1.1 204 No Content\r\n\r\n")
            time.sleep(0.05)
            connection.sendall(b"stray")
            while (line := reader.readline()) not in (b"", b"\r\n"):
                pass
            if line:
                connection.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
            reader.close()


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf",
    reason="curl reuses a connection with stray bytes waiting on it",
    strict=False,
)
async def test_a_204_with_a_body_that_comes_late_leaves_no_broken_connection(s):
    listener = socket.create_server(("127.0.0.1", 0))
    threading.Thread(target=late_stray_body, args=(listener,), daemon=True).start()
    url = "http://127.0.0.1:%d/" % listener.getsockname()[1]
    await s.get(url)
    await asyncio.sleep(0.5)
    assert (await s.get(url)).status_code == 204
    listener.close()


async def test_a_connection_the_server_closed_while_idle_is_not_used(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 2\nConnection: keep-alive\n", b"ok")
    await s.get(wire.url)
    wire.close_after_reply = True
    await s.get(wire.url)
    assert (await s.get(wire.url)).body == b"ok"


async def test_a_body_with_an_unknown_content_encoding_is_a_request_error(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: x-made-up\nContent-Length: 3\n", b"abc")
    with pytest.raises(httpperf.RequestError, match="Unrecognized content encoding"):
        await s.get(wire.url)


async def test_a_corrupt_gzip_body_is_a_request_error(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: gzip\nContent-Length: 8\n", b"not gzip")
    with pytest.raises(httpperf.RequestError, match="unencoding"):
        await s.get(wire.url)


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl accepts a cut-off gzip body", strict=True
)
async def test_a_cut_off_gzip_body_is_a_request_error(wire, s):
    body = gzip.compress(b"hello world")[:-4]
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: gzip\nContent-Length: %d\n" % len(body), body)
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl sets no limit on expansion", strict=True
)
async def test_stacked_gzip_that_expands_too_far_is_a_request_error(wire, s):
    body = bytes(16 << 20)
    for _ in range(3):
        body = gzip.compress(body)
    reply(wire, b"HTTP/1.1 200 OK\nContent-Encoding: gzip, gzip, gzip\nContent-Length: %d\n" % len(body), body)
    with pytest.raises(httpperf.RequestError, match="unencoding"):
        await s.get(wire.url)


@unsolicited_coding_accepted_before_curl_8_14
async def test_gzip_as_a_transfer_coding_is_a_request_error(wire, s):
    wire.close_after_reply = True
    body = gzip.compress(b"hello")
    reply(wire, b"HTTP/1.1 200 OK\nTransfer-Encoding: gzip\n", body)
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


@unsolicited_coding_accepted_before_curl_8_14
async def test_gzip_then_chunked_as_transfer_codings_is_a_request_error(wire, s):
    wire.close_after_reply = True
    body = gzip.compress(b"hello")
    chunked = b"%x\r\n%s\r\n0\r\n\r\n" % (len(body), body)
    reply(wire, b"HTTP/1.1 200 OK\nTransfer-Encoding: gzip, chunked\n", chunked)
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


async def test_deflate_and_gzip_are_accepted(wire, s):
    reply(wire, b"HTTP/1.1 200 OK\nContent-Length: 0\n")
    await s.get(wire.url)
    assert "\r\nAccept-Encoding: deflate, gzip" in wire.head()
