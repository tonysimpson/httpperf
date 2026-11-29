#!/bin/sh
set -eu
out=build/coverage
tree=$out/tree
gcovr="$UV tool run gcovr==7.2"
rm -rf "$out" build/hx/*.gcda build/hx/*.gcno
mkdir -p "$tree"
make hx-test DEPS="$DEPS" CFLAGS="--coverage -O0" HX_SANITIZE=-fsanitize=address
$gcovr --root . --filter hx/src/ --json "$out/c.json" build/hx
rm -f build/hx/*.gcda build/hx/*.gcno
git ls-files -z | xargs -0 cp --parents -t "$tree"
(
    cd "$tree"
    $UV venv -q -p "$PY_VERSION" .venv
    $UV pip install -q --python .venv/bin/python $GROUPS setuptools
    CFLAGS="$DEPS_CFLAGS --coverage -O0" LDFLAGS="$DEPS_LDFLAGS --coverage" \
        .venv/bin/python setup.py -q build_ext --inplace --build-temp build/temp
    HTTPPERF_BACKEND=hx .venv/bin/python -m pytest -q -p no:cacheprovider tests
    $gcovr --root . --filter hx/src/ --json ../python.json build/temp
)
$gcovr --add-tracefile "$out/c.json" --add-tracefile "$out/python.json" --print-summary \
    --txt-metric branch --txt "$out/branches.txt" --html-details "$out/index.html"
