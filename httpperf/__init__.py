import asyncio
import collections.abc
import datetime
import email.utils
import functools
import http
import io
import json as _json
import os
import ssl
import stat
import sys
import threading
import time
import warnings
import weakref
from urllib.parse import urlencode, urljoin, urlparse

from httpperf._backend import ext as _httpperf
from httpperf.version import __version__ as __version__

_json_dumps = _json.JSONEncoder(separators=(",", ":"), check_circular=False).encode


def _json_loads(body):
    return _json.loads(body.decode("utf-8"))


_CA_FILES = (
    "/etc/ssl/certs/ca-certificates.crt",
    "/etc/pki/tls/certs/ca-bundle.crt",
    "/etc/ssl/ca-bundle.pem",
    "/etc/pki/tls/cacert.pem",
    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
    "/etc/ssl/cert.pem",
)


def _find_ca():
    paths = ssl.get_default_verify_paths()
    ca_file = os.environ.get(paths.openssl_cafile_env)
    ca_dir = os.environ.get(paths.openssl_capath_env)
    ca_file = ca_file if ca_file and os.path.isfile(ca_file) else None
    ca_dir = ca_dir if ca_dir and os.path.isdir(ca_dir) else None
    if ca_file or ca_dir:
        return ca_file, ca_dir
    builtin = _httpperf.default_ca_file()
    if builtin and os.path.exists(builtin):
        return None, None
    if paths.cafile and os.path.isfile(paths.cafile):
        return paths.cafile, None
    return next((path for path in _CA_FILES if os.path.exists(path)), None), None


_ca = _find_ca()


def _verify(verify):
    return _ca if verify is True and _ca != (None, None) else verify


class RequestError(Exception):
    def __init__(self, message, code=None):
        super().__init__(message)
        self.code = code


class Timeout(RequestError):
    pass


class HTTPError(RequestError):
    def __init__(self, message, response):
        super().__init__(message)
        self.response = response


CURLE_OPERATION_TIMEDOUT = 28


_FALSE_TRUE = ["FALSE", "TRUE"]


class Cookie:
    __slots__ = "_http_only _domain _include_subdomains _path _is_secure _expiration _name _value".split()

    def __init__(self, http_only, domain, include_subdomains, path, is_secure, expiration, name, value):
        self._http_only = http_only
        self._domain = domain
        self._include_subdomains = include_subdomains
        self._path = path
        self._is_secure = is_secure
        self._expiration = expiration
        self._name = name
        self._value = value

    def __repr__(self):
        return (
            "Cookie(http_only={}, domain={}, include_subdomains={}, path={}, is_secure={}, "
            "expiration={}, name={}, value={})"
        ).format(
            self._http_only,
            self._domain,
            self._include_subdomains,
            self._path,
            self._is_secure,
            self._expiration,
            self._name,
            self._value,
        )

    def __str__(self):
        return self.__repr__()

    @property
    def http_only(self):
        return self._http_only

    @property
    def domain(self):
        return self._domain

    @property
    def include_subdomains(self):
        return self._include_subdomains

    @property
    def path(self):
        return self._path

    @property
    def is_secure(self):
        return self._is_secure

    @property
    def expiration(self):
        return self._expiration

    @property
    def name(self):
        return self._name

    @property
    def value(self):
        return self._value

    @property
    def has_expired(self):
        return self.expiration != 0 and time.time() > self.expiration

    def format(self):
        bits = []
        if self.http_only:
            bits.append("#HttpOnly_")
        bits.append(self.domain)
        bits.append("\t")
        bits.append(_FALSE_TRUE[self.include_subdomains])
        bits.append("\t")
        bits.append(self.path)
        bits.append("\t")
        bits.append(_FALSE_TRUE[self.is_secure])
        bits.append("\t")
        bits.append(str(self.expiration))
        bits.append("\t")
        bits.append(self.name)
        bits.append("\t")
        bits.append(self.value)
        return "".join(bits)


def parse_cookie_string(cookie_string):
    cookie_string = cookie_string.strip()
    if cookie_string.startswith("#HttpOnly_"):
        http_only = True
        cookie_string = cookie_string[10:]
    else:
        http_only = False
    parts = cookie_string.split("\t")
    if len(parts) == 6:
        domain, include_subdomains, path, is_secure, expiration, name = parts
        value = ""
    else:
        domain, include_subdomains, path, is_secure, expiration, name, value = parts
    return Cookie(
        http_only, domain, include_subdomains == "TRUE", path, is_secure == "TRUE", int(expiration), name, value
    )


def parse_cookie_list_string(cookie_list_string):
    return [parse_cookie_string(line) for line in cookie_list_string.splitlines() if line.strip()]


def _has_header(name, headers, headers_list):
    name = name.lower()
    if headers and any(key.lower() == name for key in headers):
        return True
    return bool(headers_list) and any(line.partition(":")[0].strip().lower() == name for line in headers_list)


def _without_headers(header_tuple, names):
    kept = tuple(line for line in header_tuple or () if line.partition(":")[0].strip().lower() not in names)
    return kept or None


def _origin(url):
    parts = urlparse(url)
    try:
        port = parts.port
    except ValueError:
        return None
    scheme = parts.scheme.lower()
    return scheme, parts.hostname, port or {"http": 80, "https": 443}.get(scheme)


def _header_value(name, header_tuple):
    for line in header_tuple or ():
        key, _, value = line.partition(":")
        if key.strip().lower() == name:
            return value
    return None


def _form_quote(value):
    return value.replace('"', "%22").replace("\r", "%0D").replace("\n", "%0A").encode("utf-8")


def _as_bytes(value):
    if hasattr(value, "read"):
        value = value.read()
    if isinstance(value, str):
        return value.encode("utf-8")
    if isinstance(value, (bytes, bytearray)):
        return bytes(value)
    return str(value).encode("utf-8")


def _fields(fields):
    for name, value in fields.items() if isinstance(fields, dict) else fields or ():
        if isinstance(value, (list, tuple)):
            value = [v for v in value if v is not None]
        if value is not None:
            yield name, value


def _multipart(data, files):
    boundary = os.urandom(16).hex().encode()
    parts = []
    for name, value in _fields(data):
        parts += [b"--", boundary, b'\r\nContent-Disposition: form-data; name="', _form_quote(name), b'"\r\n\r\n']
        parts += [_as_bytes(value), b"\r\n"]
    for name, value in files.items() if isinstance(files, dict) else files:
        content_type = "application/octet-stream"
        if isinstance(value, tuple):
            filename, content = value[0], value[1]
            if len(value) > 2:
                content_type = value[2]
        else:
            filename = getattr(value, "name", None)
            filename, content = os.path.basename(filename if isinstance(filename, str) else name), value
        parts += [b"--", boundary, b'\r\nContent-Disposition: form-data; name="', _form_quote(name)]
        parts += [b'"; filename="', _form_quote(filename), b'"\r\nContent-Type: ', content_type.encode("latin-1")]
        parts += [b"\r\n\r\n", _as_bytes(content), b"\r\n"]
    parts += [b"--", boundary, b"--\r\n"]
    return b"".join(parts), "multipart/form-data; boundary=" + boundary.decode()


def session_cookie_for_url(
    url, name, value, http_only=False, include_subdomains=True, is_secure=False, include_url_path=False
):
    parsed = urlparse(url)
    path = parsed.path if include_url_path else "/"
    return Cookie(http_only, "." + parsed.hostname, include_subdomains, path, is_secure, 0, name, value)


def _encoding_from_content_type(content_type):
    if content_type is None:
        return "latin1"
    mime, _, params = content_type.partition(";")
    for param in params.split(";"):
        key, _, value = param.partition("=")
        value = value.strip().strip("'\"")
        if key.strip().lower() == "charset" and value:
            return value
    mime = mime.strip().lower()
    if mime == "application/json" or mime.endswith("+json"):
        return "utf-8"
    return "latin1"


def _cookie_expiration(attrs):
    if "max-age" in attrs:
        try:
            max_age = int(attrs["max-age"])
        except ValueError:
            return 0
        return int(time.time()) + max_age if max_age > 0 else 1
    if "expires" in attrs:
        try:
            return max(int(email.utils.parsedate_to_datetime(attrs["expires"]).timestamp()), 1)
        except (TypeError, ValueError, IndexError, OverflowError):
            return 0
    return 0


def _parse_set_cookie(value, url):
    pair, *rest = value.split(";")
    name, sep, cookie_value = pair.partition("=")
    if not sep or not name.strip():
        return None
    attrs = {}
    for attr in rest:
        key, _, attr_value = attr.partition("=")
        attrs[key.strip().lower()] = attr_value.strip()
    parsed = urlparse(url)
    domain = attrs.get("domain", "").lstrip(".")
    path = attrs.get("path", "")
    if not path.startswith("/"):
        path = parsed.path.rpartition("/")[0] or "/"
    return Cookie(
        "httponly" in attrs,
        "." + domain if domain else parsed.hostname,
        bool(domain),
        path,
        "secure" in attrs,
        _cookie_expiration(attrs),
        name.strip(),
        cookie_value.strip(),
    )


def _cookie_list_to_cookie_dict(cookie_list):
    return {cookie.name: cookie.value for cookie in cookie_list}


class Request:
    __slots__ = "_method _url _header_list _cookie_list _auth _data".split()

    def __init__(self, method, url, header_list, cookie_list, auth, data):
        self._method = method
        self._url = url
        self._header_list = header_list
        self._cookie_list = cookie_list
        self._auth = auth
        self._data = data

    @property
    def method(self):
        return self._method

    @property
    def url(self):
        return self._url

    @property
    def header_list(self):
        return self._header_list

    @property
    def headers(self):
        return {
            name.strip(): value.strip()
            for name, _, value in (header.partition(":") for header in self.header_list or ())
        }

    @property
    def cookie_list(self):
        return self._cookie_list

    @property
    def cookies(self):
        return _cookie_list_to_cookie_dict(self.cookie_list or ())

    @property
    def auth(self):
        return self._auth

    @property
    def data(self):
        return self._data


class Headers(collections.abc.Mapping):
    __slots__ = ("_items",)

    def __init__(self, pairs):
        items = {name.lower(): (name, value) for name, value in pairs}
        if len(items) != len(pairs):
            items = {}
            for name, value in pairs:
                key = name.lower()
                if key in items:
                    items[key] = (items[key][0], items[key][1] + ", " + value)
                else:
                    items[key] = (name, value)
        self._items = items

    def __getitem__(self, name):
        return self._items[name.lower()][1]

    def __contains__(self, name):
        return isinstance(name, str) and name.lower() in self._items

    def __iter__(self):
        return (name for name, _ in self._items.values())

    def __len__(self):
        return len(self._items)

    def __repr__(self):
        return repr(dict(self.items()))


_UNSET = object()


class Response:
    __slots__ = (
        "_req",
        "_resp",
        "_start_time",
        "_end_time",
        "_redirect_url",
        "_prev",
        "_body",
        "_text",
        "_header",
        "_headers_tuple",
        "_headers",
        "_encoding",
        "_json",
        "_json_loads",
        "_stream",
        "_consumed",
        "_made",
    )

    def __init__(self, req, resp, start_time, end_time, json_loads=_json_loads, stream=False):
        self._stream = stream
        self._consumed = False
        self._made = time.monotonic()
        self._json_loads = json_loads
        self._req = req
        self._resp = resp
        self._start_time = start_time
        self._end_time = end_time
        self._redirect_url = _UNSET
        self._prev = None
        self._body = _UNSET
        self._text = None
        self._header = None
        self._headers_tuple = None
        self._headers = None
        self._encoding = None
        self._json = _UNSET

    @property
    def request(self):
        return self._req

    @property
    def status_code(self):
        return self._resp.get_response_code()

    response_code = status_code

    @property
    def ok(self):
        return self.status_code < 400

    @property
    def reason(self):
        status_line = self._final_header_block().partition("\r\n")[0]
        reason = status_line.split(" ", 2)[2].strip() if status_line.count(" ") >= 2 else ""
        if not reason:
            try:
                reason = http.HTTPStatus(self.status_code).phrase
            except ValueError:
                pass
        return reason

    @property
    def elapsed(self):
        return datetime.timedelta(seconds=self.total_time)

    def raise_for_status(self):
        if self.status_code >= 400:
            kind = "Client" if self.status_code < 500 else "Server"
            raise HTTPError("%d %s Error: %s for url: %s" % (self.status_code, kind, self.reason, self.url), self)

    @property
    def url(self):
        return self._resp.get_effective_url()

    @property
    def redirect_url(self):
        if self._redirect_url is _UNSET:
            if self._stream:
                location = self.headers.get("location")
                is_redirect = location is not None and 300 <= self.status_code < 400
                self._redirect_url = urljoin(self.url, location) if is_redirect else None
            else:
                self._redirect_url = self._resp.get_redirect_url()
        return self._redirect_url

    @property
    def start_time(self):
        return self._start_time

    @property
    def end_time(self):
        return self._end_time

    @property
    def queue_time(self):
        return self._resp.get_queue_time()

    @property
    def client_lag(self):
        return self._end_time - self._start_time - self._resp.get_total_time() - self._resp.get_queue_time()

    @property
    def total_time(self):
        return self._resp.get_total_time()

    @property
    def namelookup_time(self):
        return self._resp.get_namelookup_time()

    @property
    def connect_time(self):
        return self._resp.get_connect_time()

    @property
    def appconnect_time(self):
        return self._resp.get_appconnect_time()

    @property
    def pretransfer_time(self):
        return self._resp.get_pretransfer_time()

    @property
    def posttransfer_time(self):
        return self._resp.get_posttransfer_time()

    @property
    def starttransfer_time(self):
        return self._resp.get_starttransfer_time()

    @property
    def upload_size(self):
        return self._resp.get_size_upload()

    @property
    def download_size(self):
        return self._resp.get_size_download()

    @property
    def primary_ip(self):
        return self._resp.get_primary_ip()

    @property
    def http_version(self):
        return self._resp.get_http_version()

    @property
    def cookielist(self):
        url = self.url
        cookies = (_parse_set_cookie(v, url) for name, v in self.headers_tuple if name.lower() == "set-cookie")
        return [cookie for cookie in cookies if cookie is not None]

    @property
    def cookies(self):
        return _cookie_list_to_cookie_dict(self.cookielist)

    @property
    def history(self):
        result = []
        cur = self._prev
        while cur is not None:
            result.append(cur)
            cur = cur._prev
        result.reverse()
        return result

    @property
    def body(self):
        if self._body is _UNSET:
            if self._consumed:
                raise RuntimeError("the body was already read by iter_content()")
            if self._stream:
                raise RuntimeError("the body is streamed: await r.read() first")
            self._body = self._resp.get_body()
        return self._body

    async def read(self):
        if self._body is _UNSET and self._stream:
            self._body = b"".join([chunk async for chunk in self.iter_content()])
        return self.body

    async def iter_content(self, chunk_size=None):
        if self._consumed:
            raise RuntimeError("the body was already read by iter_content()")
        if not self._stream:
            body = self._kept_body()
            self._consumed = True
            step = chunk_size or len(body) or 1
            for i in range(0, len(body), step):
                yield body[i : i + step]
            return
        self._consumed = True
        try:
            async for data in self._chunks():
                if chunk_size is None or len(data) <= chunk_size:
                    yield data
                    continue
                for i in range(0, len(data), chunk_size):
                    yield data[i : i + chunk_size]
        finally:
            self._resp.stream_close()

    async def _chunks(self):
        resp = self._resp
        loop = asyncio.get_running_loop()
        while True:
            data = resp.stream_take()
            if data:
                yield data
            elif data is None:
                break
            else:
                waiter = loop.create_future()
                if resp.stream_wait(waiter):
                    await waiter
        self._end_time += time.monotonic() - self._made
        error = resp.stream_result()
        if error is not None:
            raise _error(*error)

    def close(self):
        if self._stream:
            self._resp.stream_close()

    def __enter__(self):
        return self

    def __exit__(self, *exc_info):
        self.close()

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc_info):
        self.close()

    @property
    def paused_time(self):
        return self._resp.get_paused_time()

    def _kept_body(self):
        if self.body is None:
            raise ValueError("the body was discarded")
        return self.body

    @property
    def encoding(self):
        if self._encoding is None:
            self._encoding = _encoding_from_content_type(self.headers.get("content-type"))
        return self._encoding

    @encoding.setter
    def encoding(self, encoding):
        self._encoding = encoding
        self._text = None

    @property
    def text(self):
        if self._text is None:
            self._text = self._kept_body().decode(self.encoding)
        return self._text

    def json(self):
        if self._json is _UNSET:
            self._json = self._json_loads(self._kept_body())
        return self._json

    @property
    def headers(self):
        if self._headers is None:
            self._headers = Headers(self.headers_tuple)
        return self._headers

    @property
    def headers_tuple(self):
        if self._headers_tuple is None:
            self._headers_tuple = _httpperf.parse_headers(self._resp.get_header())
        return self._headers_tuple

    def _final_header_block(self):
        blocks = [b for b in self.header.split("\r\n\r\n") if b]
        return blocks[-1] if blocks else ""

    @property
    def header(self):
        if self._header is None:
            self._header = self._resp.get_header().decode("latin-1")
        return self._header


UPLOAD_CHUNK = 65536


def _upload_source(data):
    if data is None or isinstance(data, (str, bytes, bytearray, memoryview)):
        return None
    return data


def _upload_size(source, header_tuple):
    length = _header_value("content-length", header_tuple)
    if length is not None and length.strip().isdigit():
        return int(length)
    try:
        st = os.fstat(source.fileno())
        return st.st_size - source.tell() if stat.S_ISREG(st.st_mode) else -1
    except (AttributeError, OSError, ValueError):
        pass
    try:
        if isinstance(source, io.BufferedIOBase) and source.seekable():
            start = source.tell()
            end = source.seek(0, os.SEEK_END)
            source.seek(start)
            return end - start
    except (OSError, ValueError):
        pass
    return -1


def _upload_start(source):
    try:
        return source.tell() if source.seekable() else None
    except (AttributeError, OSError, ValueError):
        return None


async def _upload_chunks(source):
    if hasattr(source, "read"):
        while True:
            chunk = source.read(UPLOAD_CHUNK)
            if not chunk:
                return
            yield chunk
    elif hasattr(source, "__aiter__"):
        async for chunk in source:
            yield chunk
    else:
        for chunk in source:
            yield chunk


async def _feed(upload, source):
    loop = asyncio.get_running_loop()
    async for chunk in _upload_chunks(source):
        view = memoryview(chunk.encode() if isinstance(chunk, str) else chunk).cast("B")
        while view:
            n = _httpperf.upload_push(upload, view)
            if n is None:
                return
            view = view[n:]
            if view:
                waiter = loop.create_future()
                if _httpperf.upload_wait(upload, waiter):
                    await waiter
    _httpperf.upload_finish(upload)


def _fed(future, feed):
    if not feed.cancelled() and feed.exception() is not None and not future.done():
        future.cancel()


def _error(code, message):
    return (Timeout if code == CURLE_OPERATION_TIMEDOUT else RequestError)(message, code)


class _Future(asyncio.Future):
    __slots__ = ("_session", "_handle")

    def cancel(self, *args):
        if not super().cancel(*args):
            return False
        self._session.cancel(self._handle)
        return True


class Session:
    def __init__(
        self,
        *,
        engine=None,
        connections="shared",
        tls="shared",
        http_version="HTTP/2",
        idle_timeout=118,
        max_connection_age=0,
        max_host_connections=0,
        max_connections=0,
        stream_limit="wait",
        cert=None,
        verify=True,
        timeout=None,
        connect_timeout=None,
        json_dumps=None,
        json_loads=None,
    ):
        if stream_limit not in ("wait", "connect"):
            raise ValueError("stream_limit must be 'wait' or 'connect', not %r" % (stream_limit,))
        self._engine = engine
        self._json_dumps = json_dumps or (engine._json_dumps if engine is not None else _json_dumps)
        self._json_loads = json_loads or (engine._json_loads if engine is not None else _json_loads)
        self._options = {
            "cert": cert,
            "verify": _verify(verify),
            "timeout": timeout,
            "connect_timeout": connect_timeout,
        }
        self._session = _httpperf.Session(
            engine._ae_loop if engine is not None else None,
            connections,
            tls,
            http_version,
            idle_timeout,
            max_connection_age,
            max_host_connections,
            max_connections,
            stream_limit,
        )
        self._response_callback = None

    def close(self):
        self._session.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc_info):
        self.close()

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc_info):
        self.close()

    @property
    def engine(self):
        return self._engine

    def stats(self):
        return self._session.stats()

    def cookies(self):
        return _cookie_list_to_cookie_dict(parse_cookie_string(c) for c in self._session.get_cookielist())

    async def get(self, url, **kwargs):
        return await self.request("GET", url, **kwargs)

    async def put(self, url, **kwargs):
        return await self.request("PUT", url, **kwargs)

    async def patch(self, url, **kwargs):
        return await self.request("PATCH", url, **kwargs)

    async def post(self, url, **kwargs):
        return await self.request("POST", url, **kwargs)

    async def delete(self, url, **kwargs):
        return await self.request("DELETE", url, **kwargs)

    async def head(self, url, **kwargs):
        kwargs.setdefault("allow_redirects", False)
        return await self.request("HEAD", url, **kwargs)

    async def options(self, url, **kwargs):
        return await self.request("OPTIONS", url, **kwargs)

    async def request(
        self,
        method,
        url,
        params=None,
        headers=None,
        headers_list=None,
        cookies=None,
        cookie_list=None,
        auth=None,
        data=None,
        json=None,
        files=None,
        allow_redirects=True,
        max_redirects=5,
        cert=None,
        verify=None,
        timeout=None,
        connect_timeout=None,
        discard_body=False,
        stream=False,
    ):
        if stream and discard_body:
            raise ValueError("stream cannot be combined with discard_body")
        options = self._options
        if (
            cert is not None
            or verify is not None
            or timeout is not None
            or connect_timeout is not None
            or discard_body
            or stream
        ):
            options = dict(options)
            if discard_body:
                options["discard_body"] = True
            if stream:
                options["stream"] = True
            if cert is not None:
                options["cert"] = cert
            if verify is not None:
                options["verify"] = _verify(verify)
            if timeout is not None:
                options["timeout"] = timeout
            if connect_timeout is not None:
                options["connect_timeout"] = connect_timeout
        if params:
            base, hash_, fragment = url.partition("#")
            query = params if isinstance(params, str) else urlencode(list(_fields(params)), doseq=True)
            url = base + ("&" if "?" in base else "?") + query + hash_ + fragment

        content_type = None
        if json is not None:
            if data is not None or files is not None:
                raise ValueError("json cannot be combined with data or files")
            data = self._json_dumps(json)
            content_type = "application/json"
        elif files is not None:
            data, content_type = _multipart(data, files)
        elif isinstance(data, (dict, list, tuple)):
            data = urlencode(list(_fields(data)), doseq=True)
            content_type = "application/x-www-form-urlencoded"
        if content_type is not None and not _has_header("content-type", headers, headers_list):
            headers_list = list(headers_list) if headers_list else []
            headers_list.append("Content-Type: " + content_type)

        if headers:
            headers_list = list(headers_list or ()) + ["%s: %s" % i for i in headers.items() if i[1] is not None]
        if data is None and method.upper() in {"POST", "PUT", "PATCH"}:
            data = b""

        if cookies:
            cookie_list = list(cookie_list or ()) + [session_cookie_for_url(url, k, v) for k, v in cookies.items()]

        return await self._request(
            method,
            url,
            tuple(headers_list) if headers_list else None,
            tuple(cookie_list) if cookie_list else None,
            auth,
            data,
            options,
            allow_redirects,
            max_redirects,
        )

    def _submit(self, loop, method, url, **kwargs):
        engine = self._engine
        if engine is None:
            engine = self._engine = _default_engine(loop)
            self._session.attach(engine._ae_loop)
        if loop is not engine._loop():
            engine._bind(loop)
        future = _Future(loop=loop)
        future._session = self._session
        future._handle = self._session.request(future, method, url, **kwargs)
        return future

    def set_response_callback(self, callback):
        self._response_callback = callback

    async def _request(
        self,
        method,
        url,
        header_tuple,
        cookie_tuple,
        auth,
        data,
        options,
        allow_redirects,
        remaining_redirects,
        prev=None,
    ):
        start_time = time.time()
        start = time.monotonic()
        request = Request(method, url, header_tuple, cookie_tuple, auth, data)
        source = _upload_source(data)
        call_options = options
        if source is not None:
            upload_start = _upload_start(source)
            call_options = dict(options, upload_size=_upload_size(source, header_tuple))
        if data is not None and not _has_header("expect", None, header_tuple):
            header_tuple = (header_tuple or ()) + ("Expect:",)

        loop = asyncio.get_running_loop()
        future = self._submit(
            loop,
            method,
            url,
            headers=header_tuple,
            cookies=tuple(c.format() for c in cookie_tuple) if cookie_tuple else None,
            auth=auth,
            data=None if source is not None else data,
            **call_options,
        )
        feed = None
        if source is not None:
            future._handle, upload = future._handle
            feed = loop.create_task(_feed(upload, source))
            feed.add_done_callback(functools.partial(_fed, future))
        try:
            resp = await future
        except BaseException:
            if feed is not None:
                if feed.done() and not feed.cancelled() and feed.exception() is not None:
                    raise feed.exception() from None
                feed.cancel()
            raise
        stream = options.get("stream", False)
        response = Response(request, resp, start_time, start_time + time.monotonic() - start, self._json_loads, stream)
        if prev is not None:
            response._prev = prev

        if self._response_callback:
            self._response_callback(response)
        if allow_redirects and (300 <= response.status_code < 400) and response.redirect_url is not None:
            if remaining_redirects == 0:
                response.close()
                raise RequestError("Max Redirects")
            if stream:
                await response.read()
            status = response.status_code
            if _origin(response.redirect_url) != _origin(url) or _origin(url) is None:
                header_tuple = _without_headers(header_tuple, ("authorization",))
                auth = None
            if (status == 303 and method.upper() != "HEAD") or (status in {301, 302} and method.upper() == "POST"):
                redir_response = await self._request(
                    "GET",
                    response.redirect_url,
                    _without_headers(header_tuple, ("content-type", "content-length", "transfer-encoding")),
                    None,
                    auth,
                    None,
                    options,
                    allow_redirects,
                    remaining_redirects - 1,
                    response,
                )
            else:
                if source is not None:
                    if upload_start is None:
                        raise RequestError("the body can't be sent again for the redirect")
                    source.seek(upload_start)
                redir_response = await self._request(
                    method,
                    response.redirect_url,
                    header_tuple,
                    None,
                    auth,
                    data,
                    options,
                    allow_redirects,
                    remaining_redirects - 1,
                    response,
                )
            return redir_response
        return response

    def erase_all_cookies(self):
        self._session.apply_cookielist(("ALL",))

    def erase_session_cookies(self):
        self._session.apply_cookielist(("SESS",))

    def get_cookie_list(self):
        return [parse_cookie_string(cookie) for cookie in self._session.get_cookielist()]

    def add_cookie_list(self, cookie_list):
        self._session.apply_cookielist(tuple(c.format() for c in cookie_list))


class Engine:
    _closed = True

    def __init__(
        self,
        *,
        max_host_connections=100,
        max_total_connections=0,
        max_idle_connections=1000,
        max_streams_per_connection=0,
        buffer_size=16384,
        host_stats=False,
        json_dumps=_json_dumps,
        json_loads=_json_loads,
    ):
        self._json_dumps = json_dumps
        self._json_loads = json_loads
        self._loop = _no_loop
        self._lock = threading.Lock()
        self._ae_loop = _httpperf.EventLoop(
            max_host_connections,
            max_total_connections,
            max_idle_connections,
            buffer_size,
            host_stats,
            max_streams_per_connection,
        )
        self._closed = False
        self._thread = threading.Thread(target=self._ae_loop.main, name="httpperf-engine", daemon=True)
        self._thread.start()

    def stats(self):
        return self._ae_loop.stats()

    def host_stats(self):
        return self._ae_loop.host_stats()

    def _bind(self, loop):
        with self._lock:
            if self._closed:
                raise RuntimeError("engine is closed")
            current = self._loop()
            if current is loop:
                return
            if current is not None and not current.is_closed():
                raise RuntimeError("engine is in use by another event loop")
            self._loop = weakref.ref(loop)
            loop.add_reader(self._ae_loop.get_out_fd(), self._complete)

    def _complete(self):
        for error, response, future in self._ae_loop.get_completed():
            if future.done():
                continue
            try:
                if response is not None or error is None:
                    future.set_result(response)
                else:
                    future.set_exception(_error(*error))
            except RuntimeError:
                pass

    def close(self):
        if self._closed:
            return
        with self._lock:
            if self._closed:
                return
            self._closed = True
            loop = self._loop()
            self._loop = _no_loop
        if loop is not None and not loop.is_closed():
            loop.remove_reader(self._ae_loop.get_out_fd())
        if self._thread is None or not self._thread.is_alive():
            return
        self._ae_loop.stop()
        if sys.is_finalizing():
            return
        self._thread.join()
        futures = self._ae_loop.abandon()
        if futures:
            warnings.warn(f"engine closed with {len(futures)} requests in flight", ResourceWarning, stacklevel=2)
        for future in futures:
            loop = future.get_loop()
            if not loop.is_closed():
                loop.call_soon_threadsafe(_abandon, future)

    def __del__(self):
        self.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc_info):
        self.close()

    async def __aenter__(self):
        return self

    async def __aexit__(self, *exc_info):
        self.close()


def _no_loop():
    return None


def _abandon(future):
    if not future.done():
        future.set_exception(RequestError("engine closed before the request finished"))


_engines = weakref.WeakKeyDictionary()
_engines_lock = threading.Lock()


def _default_engine(loop):
    with _engines_lock:
        ref = _engines.get(loop)
        engine = ref() if ref is not None else None
        if engine is None or engine._closed:
            engine = Engine()
            _engines[loop] = weakref.ref(engine)
        return engine
