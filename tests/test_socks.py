import ipaddress
import socket
import struct
import threading

import pytest
import pytest_httpbin.certs

import httpperf

PROXY_VARIABLES = ("http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY", "no_proxy")


def read_exactly(conn, n):
    data = b""
    while len(data) < n:
        chunk = conn.recv(n - len(data))
        if not chunk:
            raise ConnectionError
        data += chunk
    return data


def relay(source, sink):
    try:
        while True:
            data = source.recv(65536)
            if not data:
                break
            sink.sendall(data)
    except OSError:
        pass
    finally:
        for s in (source, sink):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


class SocksProxy:
    def __init__(self, credentials=None, reply=0):
        self.credentials = credentials
        self.reply = reply
        self.targets = []
        self.logins = []
        self.connections = 0
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(64)
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def url(self, scheme, login=""):
        return "%s://%s127.0.0.1:%d" % (scheme, login, self.port)

    def serve(self):
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            self.connections += 1
            threading.Thread(target=self.handle, args=(conn,), daemon=True).start()

    def handle(self, conn):
        try:
            self.negotiate(conn)
        except (ConnectionError, OSError):
            conn.close()

    def negotiate(self, conn):
        _, count = read_exactly(conn, 2)
        methods = read_exactly(conn, count)
        wanted = 2 if self.credentials else 0
        if wanted not in methods:
            conn.sendall(b"\x05\xff")
            conn.close()
            return
        conn.sendall(bytes([5, wanted]))
        if wanted == 2:
            _, length = read_exactly(conn, 2)
            user = read_exactly(conn, length).decode()
            length = read_exactly(conn, 1)[0]
            password = read_exactly(conn, length).decode()
            self.logins.append((user, password))
            ok = (user, password) == self.credentials
            conn.sendall(b"\x01\x00" if ok else b"\x01\x01")
            if not ok:
                conn.close()
                return
        _, command, _, kind = read_exactly(conn, 4)
        if kind == 1:
            host = str(ipaddress.IPv4Address(read_exactly(conn, 4)))
        elif kind == 4:
            host = str(ipaddress.IPv6Address(read_exactly(conn, 16)))
        else:
            host = read_exactly(conn, read_exactly(conn, 1)[0]).decode()
        (port,) = struct.unpack("!H", read_exactly(conn, 2))
        self.targets.append((command, host, port))
        if self.reply != 0:
            conn.sendall(bytes([5, self.reply, 0, 1, 0, 0, 0, 0, 0, 0]))
            conn.close()
            return
        upstream = socket.create_connection(("127.0.0.1", port))
        conn.sendall(b"\x05\x00\x00\x01\x7f\x00\x00\x01" + struct.pack("!H", upstream.getsockname()[1]))
        threading.Thread(target=relay, args=(upstream, conn), daemon=True).start()
        relay(conn, upstream)

    def close(self):
        self.sock.close()


@pytest.fixture
def proxy_environment(monkeypatch):
    for name in PROXY_VARIABLES:
        monkeypatch.delenv(name, raising=False)
    return monkeypatch


@pytest.fixture
def socks():
    proxy = SocksProxy()
    yield proxy
    proxy.close()


def by_name(server):
    return server.url.replace("127.0.0.1", "localhost")


async def test_a_request_through_a_socks5_proxy_gets_its_response(server, socks, proxy_environment):
    proxy_environment.setenv("all_proxy", socks.url("socks5h"))
    async with httpperf.Session() as s:
        r = await s.get(server.url + "/")
    assert r.status_code == 200


async def test_socks5h_sends_the_host_name_to_the_proxy(server, socks, proxy_environment):
    proxy_environment.setenv("all_proxy", socks.url("socks5h"))
    async with httpperf.Session() as s:
        await s.get(by_name(server) + "/")
    assert socks.targets == [(1, "localhost", int(server.url.rsplit(":", 1)[1]))]


async def test_socks5_resolves_the_host_name_itself(server, socks, proxy_environment):
    proxy_environment.setenv("all_proxy", socks.url("socks5"))
    async with httpperf.Session() as s:
        await s.get(by_name(server) + "/")
    assert socks.targets[0][1] in ("127.0.0.1", "::1")


async def test_an_https_request_goes_through_a_socks5_proxy(httpbin_secure, socks, proxy_environment):
    proxy_environment.setenv("https_proxy", socks.url("socks5h"))
    async with httpperf.Session(verify=pytest_httpbin.certs.where()) as s:
        r = await s.get(httpbin_secure.url + "/get")
    assert (r.status_code, len(socks.targets)) == (200, 1)


async def test_socks5_credentials_come_from_the_proxy_url(server, proxy_environment):
    proxy = SocksProxy(credentials=("user", "pw"))
    proxy_environment.setenv("all_proxy", proxy.url("socks5h", "user:pw@"))
    async with httpperf.Session() as s:
        r = await s.get(server.url + "/")
    proxy.close()
    assert (r.status_code, proxy.logins) == (200, [("user", "pw")])


async def test_a_socks5_proxy_that_needs_credentials_refuses_a_client_without_them(server, proxy_environment):
    proxy = SocksProxy(credentials=("user", "pw"))
    proxy_environment.setenv("all_proxy", proxy.url("socks5h"))
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError):
            await s.get(server.url + "/")
    proxy.close()


async def test_wrong_socks5_credentials_are_a_request_error(server, proxy_environment):
    proxy = SocksProxy(credentials=("user", "pw"))
    proxy_environment.setenv("all_proxy", proxy.url("socks5h", "user:wrong@"))
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError):
            await s.get(server.url + "/")
    proxy.close()


async def test_a_socks5_proxy_refusing_the_connection_is_a_request_error(server, proxy_environment):
    proxy = SocksProxy(reply=5)
    proxy_environment.setenv("all_proxy", proxy.url("socks5h"))
    async with httpperf.Session() as s:
        with pytest.raises(httpperf.RequestError):
            await s.get(server.url + "/")
    proxy.close()


async def test_requests_through_a_socks5_proxy_share_a_connection(server, socks, proxy_environment):
    proxy_environment.setenv("all_proxy", socks.url("socks5h"))
    async with httpperf.Session() as s:
        await s.get(server.url + "/")
        await s.get(server.url + "/")
    assert socks.connections == 1


async def test_a_direct_request_does_not_reuse_a_socks5_connection(server, socks, proxy_environment):
    proxy_environment.setenv("all_proxy", socks.url("socks5h"))
    proxied = httpperf.Session()
    await proxied.get(server.url + "/")
    proxy_environment.delenv("all_proxy")
    async with httpperf.Session() as direct:
        await direct.get(server.url + "/")
    proxied.close()
    assert len(socks.targets) == 1
