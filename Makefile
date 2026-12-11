PY_VERSION ?= 3.13
VENV ?= .venv
PYTHON ?= $(VENV)/bin/python
C_SOURCES := src/httpperf.c src/parse_headers.h src/hx/module.c $(wildcard hx/include/*.h hx/src/*.[ch] hx/tests/*.c)
HX_CORE := hx/src/client.c hx/src/cookie.c hx/src/decode.c hx/src/dns.c hx/src/h1.c hx/src/h3.c hx/src/tls.c hx/src/ws.c hx/vendor/llhttp/llhttp.c hx/vendor/llhttp/api.c hx/vendor/llhttp/http.c
INSTALLED := $(VENV)/.installed
UV ?= $(or $(shell command -v uv),.tools/bin/uv)
GROUPS := --group dev $(if $(filter %t,$(PY_VERSION)),,--group http3)
DEPS ?= .deps
ifneq ($(DEPS),)
DEPS_DIR := $(abspath $(DEPS))
DEPS_BUILT := $(DEPS_DIR)/.built
DEPS_CFLAGS := -I$(DEPS_DIR)/include
DEPS_LDFLAGS := -L$(DEPS_DIR)/lib -Wl,-rpath,$(DEPS_DIR)/lib
endif
HX_LIB_DIRS := $(patsubst -L%,%,$(filter -L%,$(LDFLAGS))) /usr/local/lib /usr/local/lib64
ifneq ($(DEPS)$(wildcard $(addsuffix /libngtcp2_crypto_boringssl.a,$(HX_LIB_DIRS))),)
HX_H3_CFLAGS := -DHX_H3
HX_H3_LIBS := -lngtcp2_crypto_boringssl -lngtcp2 -lnghttp3
else ifeq ($(shell printf 'int hx_h3_available(void);\nint main(void) { return !hx_h3_available(); }\n' | \
	$(CC) $(CFLAGS) -DHX_H3 -DHX_H3_OSSL hx/src/h3.c -x c - -x none $(LDFLAGS) -lngtcp2_crypto_ossl -lngtcp2 -lnghttp3 \
	-lssl -lcrypto -o /dev/null 2>/dev/null && echo yes),yes)
HX_H3_CFLAGS := -DHX_H3 -DHX_H3_OSSL
HX_H3_LIBS := -lngtcp2_crypto_ossl -lngtcp2 -lnghttp3
endif
HX_LIBS := $(HX_H3_LIBS) -lz -lssl -lcrypto -lnghttp2

.PHONY: venv deps test hx-test coverage ci-local lint lint-fix clean distclean release

venv: $(INSTALLED)

deps: $(DEPS_BUILT)

$(DEPS_BUILT): tools/build-libcurl.sh
	PREFIX=$(DEPS_DIR) sh tools/build-libcurl.sh
	touch $@

$(INSTALLED): setup.py pyproject.toml $(DEPS_BUILT) $(wildcard src/*.c src/*.h src/hx/*.c hx/src/*.[ch] hx/include/*.h src/ae/*.c src/ae/*.h) | $(UV)
	test -x $(VENV)/bin/python || $(UV) venv -p $(PY_VERSION) $(VENV)
	CFLAGS="$(DEPS_CFLAGS) $$CFLAGS" LDFLAGS="$(DEPS_LDFLAGS) $$LDFLAGS" \
		$(UV) pip install --python $(VENV)/bin/python $(GROUPS) --reinstall-package httpperf -e .
	touch $@

.tools/bin/uv:
	python3 -m venv .tools
	.tools/bin/pip install uv

HX_SANITIZE ?= -fsanitize=address,undefined
HX_TEST_CFLAGS := -std=c11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -Wno-unused-parameter $(HX_SANITIZE) -pthread \
	$(DEPS_CFLAGS) $(HX_H3_CFLAGS) $(CFLAGS) $(DEPS_LDFLAGS) $(LDFLAGS)

hx-test: $(DEPS_BUILT)
	mkdir -p build/hx
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_h1.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_h1
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_client.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_client
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_decode.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_decode
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_cookie.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_cookie
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_tls.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_tls
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_ws.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_ws
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_h2.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_h2
	$(CC) $(HX_TEST_CFLAGS) hx/tests/test_buf.c -o build/hx/test_buf
	$(CC) $(HX_TEST_CFLAGS) -include hx/tests/torture.h hx/tests/test_torture.c $(if $(HX_H3_LIBS),hx/tests/h3_server.c) $(HX_CORE) $(HX_LIBS) -o build/hx/test_torture
	$(if $(HX_H3_LIBS),$(CC) $(HX_TEST_CFLAGS) hx/tests/test_h3.c hx/tests/h3_server.c $(HX_CORE) $(HX_LIBS) -o build/hx/test_h3)
	for name in tls tls-other; do openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 \
		-subj /CN=localhost -addext subjectAltName=DNS:localhost,IP:127.0.0.1 \
		-keyout build/hx/$$name-key.pem -out build/hx/$$name-cert.pem 2>/dev/null; done
	build/hx/test_h1
	build/hx/test_client
	build/hx/test_decode
	build/hx/test_cookie
	build/hx/test_tls
	build/hx/test_h2
	build/hx/test_ws
	build/hx/test_buf
	build/hx/test_torture
	$(if $(HX_H3_LIBS),build/hx/test_h3)

coverage: $(DEPS_BUILT) | $(UV)
	UV=$(UV) DEPS="$(DEPS)" PY_VERSION=$(PY_VERSION) GROUPS="$(GROUPS)" DEPS_CFLAGS="$(DEPS_CFLAGS)" \
		DEPS_LDFLAGS="$(DEPS_LDFLAGS)" sh tools/coverage.sh

test: $(INSTALLED)
	HTTPPERF_BACKEND=curl $(PYTHON) -m pytest
	HTTPPERF_BACKEND=hx $(PYTHON) -m pytest -q

ci-local:
	tools/ci-local/run.sh $(PYTHONS)

lint: $(INSTALLED)
	$(PYTHON) -m ruff check .
	$(PYTHON) -m ruff format --check .
	$(VENV)/bin/clang-format --dry-run --Werror $(C_SOURCES)

lint-fix: $(INSTALLED)
	$(PYTHON) -m ruff format .
	$(VENV)/bin/clang-format -i $(C_SOURCES)
	$(PYTHON) -m ruff check --fix .

clean:
	rm -rf build dist *.egg-info httpperf/_httpperf*.so .pytest_cache .ruff_cache uftrace.data massif.out* *.zst $(INSTALLED)
	find httpperf tests -name __pycache__ -prune -exec rm -rf {} +

distclean: clean
	rm -rf $(VENV) .tools

release:
	git diff --quiet HEAD || { echo "commit your changes first"; exit 1; }
	git fetch -q origin main && test "$$(git rev-parse HEAD)" = "$$(git rev-parse origin/main)" || { echo "HEAD is not origin/main"; exit 1; }
	v=$$(sed -n 's/^__version__ = "\(.*\)"/\1/p' httpperf/version.py); \
	git tag -a v$$v -m "httpperf $$v" && git push origin v$$v
