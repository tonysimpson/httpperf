import asyncio
import http.server
import os
import socket
import ssl
import subprocess
import threading

import pytest
import pytest_httpbin.certs
from helpers import until

import httpperf

CA = pytest_httpbin.certs.where()


class ReusedHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        body = str(self.connection.session_reused).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


@pytest.fixture(scope="module")
def tls_url():
    certs = os.path.dirname(pytest_httpbin.certs.where())
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(os.path.join(certs, "server.pem"), os.path.join(certs, "server.key"))
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), ReusedHandler)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True).start()
    yield "https://127.0.0.1:%d/" % server.server_address[1]
    server.shutdown()
    server.server_close()


async def resumed(url, tls):
    async with httpperf.Engine() as engine:
        await httpperf.Session(engine=engine, connections="session", tls=tls, verify=CA).get(url)
        r = await httpperf.Session(engine=engine, connections="session", tls=tls, verify=CA).get(url)
    return r.text == "True"


SHARED_TLS_CACHE = pytest.mark.skipif(
    getattr(httpperf._httpperf, "libcurl_version_num", 0x080C00) < 0x080C00,
    reason="before libcurl 8.12, TLS sessions are kept per curl handle, not per engine",
)


@pytest.mark.parametrize("tls, expected", [pytest.param("shared", True, marks=SHARED_TLS_CACHE), ("session", False)])
async def test_tls_resumption_across_sessions(tls_url, tls, expected):
    assert await resumed(tls_url, tls) == expected


class ClientCertHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        body = dict(item[0] for item in self.connection.getpeercert()["subject"])["commonName"].encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


@pytest.fixture(scope="module")
def client_certs(tmp_path_factory):
    path = tmp_path_factory.mktemp("certs")
    certs = {}
    for name in ("user1", "user2"):
        cert, key = str(path / (name + ".pem")), str(path / (name + ".key"))
        subprocess.run(
            ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1"]
            + ["-subj", "/CN=" + name, "-keyout", key, "-out", cert],
            check=True,
            capture_output=True,
        )
        certs[name] = (cert, key)
    return certs


@pytest.fixture(scope="module")
def mtls_url(client_certs):
    certs = os.path.dirname(pytest_httpbin.certs.where())
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(os.path.join(certs, "server.pem"), os.path.join(certs, "server.key"))
    context.verify_mode = ssl.CERT_REQUIRED
    for cert, _ in client_certs.values():
        context.load_verify_locations(cert)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), ClientCertHandler)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True).start()
    yield "https://127.0.0.1:%d/" % server.server_address[1]
    server.shutdown()
    server.server_close()


async def who(session, url, **options):
    return (await session.get(url, **options)).text


async def test_each_session_presents_its_own_certificate(mtls_url, client_certs):
    async with httpperf.Engine() as engine:
        user1 = httpperf.Session(engine=engine, cert=client_certs["user1"], verify=CA)
        user2 = httpperf.Session(engine=engine, cert=client_certs["user2"], verify=CA)
        names = [await who(s, mtls_url) for s in (user1, user2, user1, user2)]
    assert names == ["user1", "user2", "user1", "user2"]


async def test_a_request_certificate_overrides_the_sessions(mtls_url, client_certs):
    async with httpperf.Session(cert=client_certs["user1"], verify=CA) as s:
        assert await who(s, mtls_url, cert=client_certs["user2"]) == "user2"


async def test_no_certificate_is_refused(mtls_url):
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError):
            await s.get(mtls_url)


async def test_a_certificate_must_be_a_pair(mtls_url):
    async with httpperf.Session() as s:
        with pytest.raises(ValueError):
            await s.get(mtls_url, cert="user1.pem")


async def verified(url, session_verify, **options):
    async with httpperf.Session(verify=session_verify) as s:
        try:
            await s.get(url, **options)
        except httpperf.RequestError:
            return False
    return True


async def test_verify_is_the_default(tls_url):
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError):
            await s.get(tls_url)


@pytest.mark.parametrize(
    "session_verify, options, succeeds",
    [
        (False, {}, True),
        (False, {"verify": True}, False),
        (False, {"verify": CA}, True),
        (True, {}, False),
        (CA, {}, True),
        (CA, {"verify": False}, True),
    ],
)
async def test_verify(tls_url, session_verify, options, succeeds):
    assert await verified(tls_url, session_verify, **options) == succeeds


async def test_verify_must_be_a_bool_or_a_path(tls_url):
    async with httpperf.Session() as s:
        with pytest.raises(ValueError):
            await s.get(tls_url, verify=1)


@pytest.fixture
def ca_lookup(monkeypatch, tmp_path):
    for name in ("SSL_CERT_FILE", "SSL_CERT_DIR"):
        monkeypatch.delenv(name, raising=False)
    bundle = tmp_path / "ca.pem"
    bundle.write_text("")
    python_bundle = tmp_path / "python.pem"
    python_bundle.write_text("")
    paths = ssl.DefaultVerifyPaths(
        str(python_bundle), str(tmp_path), "SSL_CERT_FILE", str(python_bundle), "SSL_CERT_DIR", str(tmp_path)
    )
    monkeypatch.setattr(ssl, "get_default_verify_paths", lambda: paths)
    monkeypatch.setattr(httpperf._httpperf, "default_ca_file", lambda: None)
    monkeypatch.setattr(httpperf, "_CA_FILES", ("/missing/ca.pem", str(bundle)))
    return tmp_path


@pytest.mark.parametrize("file, directory", [(True, False), (True, True), (False, True)])
def test_ca_lookup_uses_the_environment_first(ca_lookup, monkeypatch, file, directory):
    monkeypatch.setattr(httpperf._httpperf, "default_ca_file", lambda: str(ca_lookup / "ca.pem"))
    if file:
        monkeypatch.setenv("SSL_CERT_FILE", str(ca_lookup / "ca.pem"))
    if directory:
        monkeypatch.setenv("SSL_CERT_DIR", str(ca_lookup))
    expected = (str(ca_lookup / "ca.pem") if file else None, str(ca_lookup) if directory else None)
    assert httpperf._find_ca() == expected


def test_ca_lookup_ignores_missing_environment_paths(ca_lookup, monkeypatch):
    monkeypatch.setenv("SSL_CERT_FILE", "/missing/ca.pem")
    monkeypatch.setenv("SSL_CERT_DIR", "/missing/certs")
    assert httpperf._find_ca() == (str(ca_lookup / "python.pem"), None)


def test_ca_lookup_leaves_libcurls_own_bundle_alone(ca_lookup, monkeypatch):
    monkeypatch.setattr(httpperf._httpperf, "default_ca_file", lambda: str(ca_lookup / "ca.pem"))
    assert httpperf._find_ca() == (None, None)


def test_ca_lookup_skips_a_missing_libcurl_bundle(ca_lookup, monkeypatch):
    monkeypatch.setattr(httpperf._httpperf, "default_ca_file", lambda: "/missing/ca.pem")
    assert httpperf._find_ca() == (str(ca_lookup / "python.pem"), None)


def test_ca_lookup_uses_pythons_bundle_without_its_directory(ca_lookup):
    assert httpperf._find_ca() == (str(ca_lookup / "python.pem"), None)


def test_ca_lookup_falls_back_to_known_bundles(ca_lookup):
    (ca_lookup / "python.pem").unlink()
    assert httpperf._find_ca() == (str(ca_lookup / "ca.pem"), None)


def test_ca_lookup_finds_nothing_without_bundles(ca_lookup, monkeypatch):
    (ca_lookup / "python.pem").unlink()
    monkeypatch.setattr(httpperf, "_CA_FILES", ("/missing/ca.pem",))
    assert httpperf._find_ca() == (None, None)


async def test_verify_with_ssl_cert_dir(tls_url, monkeypatch, tmp_path):
    with open(CA) as f:
        (tmp_path / "ca.pem").write_text(f.read())
    subprocess.run(["openssl", "rehash", str(tmp_path)], check=True, capture_output=True)
    monkeypatch.delenv("SSL_CERT_FILE", raising=False)
    monkeypatch.setenv("SSL_CERT_DIR", str(tmp_path))
    monkeypatch.setattr(httpperf, "_ca", httpperf._find_ca())
    assert await verified(tls_url, True)


async def test_a_request_can_verify_against_ca_certificates_as_bytes(tls_url):
    with open(CA, "rb") as f:
        pem = f.read()
    async with httpperf.Session() as s:
        assert (await s.get(tls_url, verify=pem)).status_code == 200


async def test_a_session_can_verify_against_ca_certificates_as_bytes(tls_url):
    with open(CA, "rb") as f:
        pem = f.read()
    async with httpperf.Session(verify=pem) as s:
        assert (await s.get(tls_url)).status_code == 200


async def test_empty_ca_certificates_as_bytes_trust_nothing(tls_url):
    async with httpperf.Session(verify=b"") as s:
        with pytest.raises(httpperf.RequestError):
            await s.get(tls_url)


class ClosingTLSServer:
    def __init__(self, notify, reply=b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"):
        certs = os.path.dirname(CA)
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(os.path.join(certs, "server.pem"), os.path.join(certs, "server.key"))
        self.notify = notify
        self.reply = reply
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.url = "https://127.0.0.1:%d/" % self.listener.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                connection, _ = self.listener.accept()
            except OSError:
                return
            threading.Thread(target=self.handle, args=(connection,), daemon=True).start()

    def handle(self, connection):
        try:
            tls = self.context.wrap_socket(connection, server_side=True)
            data = b""
            while b"\r\n\r\n" not in data:
                data += tls.recv(65536)
            if b"chunked" in data.lower():
                while not data.endswith(b"0\r\n\r\n"):
                    data += tls.recv(65536)
            tls.sendall(self.reply)
            if self.notify:
                tls.unwrap().close()
            else:
                tls.close()
        except (OSError, ssl.SSLError):
            connection.close()


@pytest.mark.parametrize("notify", [True, False], ids=["close_notify", "no_close_notify"])
@pytest.mark.parametrize("wait", [0, 0.2], ids=["at_once", "after_the_close"])
async def test_a_request_after_a_tls_server_closed_the_connection_succeeds(notify, wait):
    server = ClosingTLSServer(notify)
    async with httpperf.Session(verify=CA) as s:
        await s.get(server.url)
        await asyncio.sleep(wait)
        assert (await s.get(server.url)).body == b"ok"
    server.listener.close()


def pieces():
    yield b"a" * 1000
    yield b"b" * 1000


@pytest.mark.xfail(
    httpperf._httpperf.__name__ == "httpperf._httpperf",
    reason="curl reuses the closed connection and can't send the upload again",
    strict=False,
)
@pytest.mark.parametrize("notify", [True, False], ids=["close_notify", "no_close_notify"])
async def test_an_upload_after_a_tls_server_closed_an_idle_connection_succeeds(notify):
    server = ClosingTLSServer(notify)
    async with httpperf.Session(verify=CA) as s:
        await s.get(server.url)
        await asyncio.sleep(0.2)
        assert (await s.post(server.url, data=pieces())).body == b"ok"
    server.listener.close()


async def test_a_tls_body_without_a_length_ends_with_a_closure_alert():
    server = ClosingTLSServer(True, b"HTTP/1.1 200 OK\r\n\r\nok")
    async with httpperf.Session(verify=CA) as s:
        assert (await s.get(server.url)).body == b"ok"
    server.listener.close()


@pytest.mark.xfail(
    getattr(httpperf._httpperf, "libcurl_version_num", 0x081700) < 0x081200,
    reason="libcurl 8.5 takes the cut-off body as complete; 8.18 doesn't",
    strict=False,
)
async def test_a_tls_body_without_a_length_is_cut_short_without_a_closure_alert():
    server = ClosingTLSServer(False, b"HTTP/1.1 200 OK\r\n\r\nok")
    async with httpperf.Session(verify=CA) as s:
        with pytest.raises(httpperf.RequestError):
            await s.get(server.url)
    server.listener.close()


class ClosureRecordingTLSServer:
    def __init__(self):
        certs = os.path.dirname(CA)
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(os.path.join(certs, "server.pem"), os.path.join(certs, "server.key"))
        self.closes = []
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.url = "https://127.0.0.1:%d/" % self.listener.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        connection, _ = self.listener.accept()
        with self.context.wrap_socket(connection, server_side=True, suppress_ragged_eofs=False) as tls:
            data = b""
            while b"\r\n\r\n" not in data:
                data += tls.recv(65536)
            tls.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
            try:
                while tls.recv(65536):
                    pass
                self.closes.append("closure alert")
            except (OSError, ssl.SSLError):
                self.closes.append("no closure alert")


async def test_closing_a_tls_connection_sends_a_closure_alert():
    server = ClosureRecordingTLSServer()
    async with httpperf.Session(verify=CA, connections="session") as s:
        await s.get(server.url)
    assert await until(lambda: server.closes)
    assert server.closes == ["closure alert"]
    server.listener.close()
