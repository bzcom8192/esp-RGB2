#!/bin/sh
# Host tests: no board or PlatformIO needed, only g++ and OpenSSL 3 (libssl-dev).
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
g++ -std=gnu++17 -g -O1 -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -Istubs -I../../src test_firmware.cpp -lcrypto -o "$out/test"
"$out/test"
