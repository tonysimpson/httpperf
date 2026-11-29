#!/bin/sh
set -eu
engine=${ENGINE:-podman}
here=$(cd "$(dirname "$0")" && pwd)
dir=${1:-$(mktemp -d)}
mkdir -p "$dir/tls" "$dir/www"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 30 -subj /CN=127.0.0.1 \
    -addext subjectAltName=IP:127.0.0.1,DNS:localhost -keyout "$dir/tls/key.pem" -out "$dir/tls/cert.pem" 2>/dev/null
chmod 644 "$dir/tls/key.pem"
printf 'hello\n' > "$dir/www/small.txt"
head -c 1048576 /dev/urandom > "$dir/www/big.bin"
seq 1 100000 > "$dir/www/text.txt"
run() {
    name=$1
    shift
    $engine rm -f "httpperf-$name" >/dev/null 2>&1 || true
    $engine run -d --name "httpperf-$name" --network host -v "$dir:/srv:ro" -v "$here:/conf:ro" "$@" >/dev/null
}
run nginx docker.io/library/nginx:1.29 nginx -c /conf/nginx.conf -g 'daemon off;'
run caddy docker.io/library/caddy:2.10 caddy run --config /conf/Caddyfile --adapter caddyfile
$engine build -q -t httpperf-h2o -f "$here/h2o.Dockerfile" "$here" >/dev/null
run h2o localhost/httpperf-h2o -c /conf/h2o.conf
for port in 9081 9082 9083 9441 9442 9443; do
    i=0
    until curl -sko /dev/null "http://127.0.0.1:$port/small.txt" || curl -sko /dev/null "https://127.0.0.1:$port/small.txt"; do
        i=$((i + 1))
        [ $i -lt 100 ] || { echo "nothing on port $port" >&2; exit 1; }
        sleep 0.1
    done
done
echo "HTTPPERF_SERVERS=nginx,caddy,h2o HTTPPERF_SERVERS_DIR=$dir"
