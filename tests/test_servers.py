import asyncio
import os

import pytest

import httpperf

PORTS = {"nginx": (9441, 9081), "caddy": (9442, 9082), "h2o": (9443, 9083)}
NAMES = [n for n in os.environ.get("HTTPPERF_SERVERS", "").split(",") if n]
DIR = os.environ.get("HTTPPERF_SERVERS_DIR", "")
pytestmark = pytest.mark.skipif(not NAMES, reason="set HTTPPERF_SERVERS; see tests/servers/start.sh")

CASES = [pytest.param((n, v), id="%s-%s" % (n, v)) for n in NAMES for v in ("HTTP/1.1", "HTTP/2", "HTTP/3")]
CASES += [pytest.param((n, "plain"), id="%s-plain" % n) for n in NAMES]


def file(name):
    with open(os.path.join(DIR, "www", name), "rb") as f:
        return f.read()


@pytest.fixture
def server(request):
    name, version = request.param
    tls, plain = PORTS[name]
    if version == "plain":
        return "http://127.0.0.1:%d" % plain, "HTTP/1.1"
    return "https://127.0.0.1:%d" % tls, version


@pytest.fixture
def s(server):
    try:
        session = httpperf.Session(verify=os.path.join(DIR, "tls", "cert.pem"), http_version=server[1])
    except ValueError:
        pytest.skip("this build has no " + server[1])
    yield session
    session.close()


pytestmark = [pytestmark, pytest.mark.parametrize("server", CASES, indirect=True)]


async def test_the_chosen_version_is_used(s, server):
    url, version = server
    assert (await s.get(url + "/small.txt")).http_version == version


async def test_a_small_file_arrives(s, server):
    assert (await s.get(server[0] + "/small.txt")).body == b"hello\n"


async def test_a_large_file_arrives_intact(s, server):
    assert (await s.get(server[0] + "/big.bin")).body == file("big.bin")


async def test_text_is_sent_gzipped(s, server):
    assert (await s.get(server[0] + "/text.txt")).headers.get("content-encoding") == "gzip"


async def test_a_gzipped_file_is_decoded(s, server):
    assert (await s.get(server[0] + "/text.txt")).body == file("text.txt")


async def test_a_missing_file_is_404(s, server):
    assert (await s.get(server[0] + "/missing")).status_code == 404


async def test_head_has_no_body(s, server):
    assert (await s.head(server[0] + "/big.bin")).body == b""


async def test_an_upload_is_accepted(s, server):
    assert (await s.post(server[0] + "/upload", data=b"x" * 1048576)).status_code == 204


async def test_many_requests_at_once_all_arrive(s, server):
    responses = await asyncio.gather(*(s.get(server[0] + "/small.txt") for _ in range(100)))
    assert [r.body for r in responses] == [b"hello\n"] * 100
