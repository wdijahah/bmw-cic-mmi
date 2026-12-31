#!/usr/bin/env bash
# Make kernels.s again after a change of gen_la.py or sched.cpp (python3 and a host C++ compiler, about a minute).
# The search has a time limit, so each run gives other, equally valid schedules: run check.py and sim/loops.cpp after it.
set -euo pipefail
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 gen_la.py > "$T/k.la"
${CXX:-c++} -std=c++17 -O3 -w sched.cpp -o "$T/sched"
sed -n 's/^kernel //p' "$T/k.la" > "$T/names"
xargs -P "${JOBS:-10}" -I{} sh -c '"$1/sched" "$1/k.la" 20 {} > "$1/{}.s" 2> "$1/{}.log" && tail -1 "$1/{}.log"' - "$T" < "$T/names"
{ sed -n 1p "$T/$(head -1 "$T/names").s"; while read -r k; do sed 1d "$T/$k.s"; done < "$T/names"; } > "$T/kernels.s"
mv "$T/kernels.s" kernels.s
