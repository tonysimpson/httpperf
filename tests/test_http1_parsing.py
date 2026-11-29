import re
import socket
import threading

import pytest

import httpperf

hx_only = pytest.mark.skipif(httpperf._httpperf.__name__ == "httpperf._httpperf", reason="curl accepts it")
unfolded_before_curl_8_18 = pytest.mark.xfail(
    getattr(httpperf._httpperf, "libcurl_version_num", 0x081200) < 0x081200,
    reason="libcurl before 8.18 passes the continuation line on separately",
    strict=True,
)
curl_version = getattr(httpperf._httpperf, "libcurl_version_num", 0x081700)
bare_cr_accepted_before_curl_8_21 = pytest.mark.xfail(
    curl_version < 0x081500, reason="libcurl before 8.21 accepts a stray CR in a field", strict=True
)
bad_length_accepted_by_old_curl = pytest.mark.xfail(
    curl_version < 0x081200, reason="libcurl 8.5 accepts it; 8.18 refuses it", strict=False
)


def chunked(wire, body):
    wire.reply = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + body


async def test_a_chunk_extension_is_ignored(wire, s):
    chunked(wire, b"2;a=b\r\nok\r\n0\r\n\r\n")
    assert (await s.get(wire.url)).body == b"ok"


async def test_a_chunk_extension_after_whitespace_is_ignored(wire, s):
    chunked(wire, b"2 ;a=b\r\nok\r\n0\r\n\r\n")
    assert (await s.get(wire.url)).body == b"ok"


@unfolded_before_curl_8_18
async def test_a_folded_header_is_joined_with_spaces(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nX-A: b\r\n c\r\nContent-Length: 2\r\n\r\nok"
    assert re.fullmatch("b +c", (await s.get(wire.url)).headers["X-A"])


@unfolded_before_curl_8_18
async def test_a_header_folded_with_a_tab_is_joined_with_spaces(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nX-A: b\r\n\tc\r\nContent-Length: 2\r\n\r\nok"
    assert re.fullmatch("b[ \t]+c", (await s.get(wire.url)).headers["X-A"])


async def test_a_folded_header_leaves_the_body_alone(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nX-A: b\r\n c\r\nContent-Length: 5\r\n\r\no\r\n k"
    assert (await s.get(wire.url)).body == b"o\r\n k"


@hx_only
async def test_content_length_with_chunked_is_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nContent-Length: 50\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nok\r\n0\r\n\r\n"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


@hx_only
async def test_bare_lf_line_endings_are_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\nContent-Length: 2\n\nok"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


@hx_only
async def test_two_content_lengths_are_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\nok"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


@hx_only
async def test_a_space_before_a_colon_is_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nX-A : b\r\nContent-Length: 2\r\n\r\nok"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


@hx_only
async def test_whitespace_after_the_status_line_is_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\n X-A: b\r\nContent-Length: 2\r\n\r\nok"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


def endless_headers(listener):
    connection, _ = listener.accept()
    with connection:
        connection.recv(65536)
        try:
            connection.sendall(b"HTTP/1.1 200 OK\r\n")
            while True:
                connection.sendall(b"X-A: " + b"a" * 1000 + b"\r\n")
        except OSError:
            pass


async def test_headers_that_never_end_are_an_error(s):
    listener = socket.create_server(("127.0.0.1", 0))
    threading.Thread(target=endless_headers, args=(listener,), daemon=True).start()
    with pytest.raises(httpperf.RequestError) as caught:
        await s.get("http://127.0.0.1:%d/" % listener.getsockname()[1], timeout=10)
    listener.close()
    assert not isinstance(caught.value, httpperf.Timeout)


@bad_length_accepted_by_old_curl
async def test_a_letter_in_the_content_length_is_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nContent-Length: 2x\r\n\r\nok"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


async def test_a_negative_content_length_is_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\nok"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


@bare_cr_accepted_before_curl_8_21
async def test_a_bare_cr_in_a_field_is_rejected(wire, s):
    wire.reply = b"HTTP/1.1 200 OK\r\nX-A: b\rc\r\nContent-Length: 2\r\n\r\nok"
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


async def test_a_chunk_size_too_big_to_hold_is_rejected(wire, s):
    chunked(wire, b"1" + b"0" * 20 + b"\r\nok\r\n0\r\n\r\n")
    with pytest.raises(httpperf.RequestError):
        await s.get(wire.url)


async def test_trailer_fields_after_the_last_chunk_leave_the_connection_usable(wire, s):
    chunked(wire, b"2\r\nok\r\n0\r\nX-T: 1\r\n\r\n")
    assert [(await s.get(wire.url)).body for _ in range(2)] == [b"ok", b"ok"]
    assert wire.connections == 1
