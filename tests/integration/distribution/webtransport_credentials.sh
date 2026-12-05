#!/usr/bin/env bash
set -euo pipefail
cd "$1"
openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc -x509 -days 3650 \
    -subj /CN=Sulfur-Test-CA -addext basicConstraints=critical,CA:TRUE -keyout webtransport-ca.key -out webtransport-ca.pem 2>/dev/null
openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc \
    -subj /CN=localhost -keyout webtransport-server.key -out webtransport-server.csr 2>/dev/null
printf '%s\n' 'basicConstraints=critical,CA:FALSE' 'subjectAltName=DNS:localhost' 'extendedKeyUsage=serverAuth' > webtransport-server.ext
openssl x509 -req -in webtransport-server.csr -CA webtransport-ca.pem -CAkey webtransport-ca.key \
    -set_serial 1 -days 3650 -extfile webtransport-server.ext -out webtransport-server.pem 2>/dev/null
openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc -x509 -days 3650 \
    -subj /CN=Sulfur-Unrelated-CA -addext basicConstraints=critical,CA:TRUE -keyout webtransport-unrelated.key \
    -out webtransport-unrelated.pem 2>/dev/null
