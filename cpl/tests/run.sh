#!/bin/sh
# Host tests (any C compiler; no QNX, no car).
set -e
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CC:-cc} -std=gnu99 -g -Wall -Wextra -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -Isrc -Isrc/common \
    tests/test_guidance.c src/iap2/iap2_guidance.c src/iap2/iap2_wire.c -o "$out/test_guidance"
"$out/test_guidance"
