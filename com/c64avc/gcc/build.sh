#!/usr/bin/env bash
# Builds the H.264 blob with GCC and GNU binutils instead of TI's tools: optional, see README.md here. The default is
# TI's build, scripts/dsp_build.sh, which this does not touch.
#
#   docker build -t c6x-gcc com/c64avc/gcc
#   docker run --rm -v "$PWD:/repo:ro" -v "$OUT:/out" -e IMAGE=2363004 c6x-gcc /repo/com/c64avc/gcc/build.sh
#
# IMAGE: as in scripts/dsp_build.sh, which describes the values. BUILD: the output directory (/out). The blob comes out
# under the names of TI's build, $BUILD/dsp[-<image>]-c64avc/{blob.bin, blob_be.bin, blob.map, blob_patch.json}, beside
# blob.elf, blob.dis, ld.map and obj/. blob.map is not a TI map: it has the one line cpl/tools/build.py reads.
# STOCK_IMAGE_<IMAGE> or STOCK_IMAGE: as in scripts/dsp_build.sh, that image's stock dvd_dm642.bin, for blob_patch.py's check.
# The last step writes blob.gcc.sha256 (inputs.py), which cpl/tools/build.py compares with the sources.
# C_LOOPS=1 compiles the C of the hand-written loops of kernels/ instead, for comparison (slow).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${BUILD:-/out}
P=c6x-linux-gnu-
IMAGE=${IMAGE:-2356132}
case "$IMAGE" in
2356132) OUT=$BUILD/dsp-c64avc; ORG=0x819f30e0; LEN=0x0010cf20; IMGP= ;;
2363004|2362340|2362232|2026684) OUT=$BUILD/dsp-$IMAGE-c64avc; ORG=0x819f70e0; LEN=0x00108f20; IMGP=-DIMG_$IMAGE ;;
*) echo "build.sh: unknown IMAGE $IMAGE" >&2; exit 1 ;;
esac
SV=STOCK_IMAGE_$IMAGE
STOCK=${!SV:-${STOCK_IMAGE:-}}
[ -z "$STOCK" ] || [ -f "$STOCK" ] || { echo "build.sh: no stock image $STOCK ($SV / STOCK_IMAGE)" >&2; exit 1; }
O=$OUT/obj
rm -rf "$O"; mkdir -p "$O"
# a build that fails leaves no blob; blob.sha256 is build.py's stamp of a TI blob
rm -f "$OUT"/{blob.bin,blob_be.bin,blob.map,blob.sha256,blob.gcc.sha256,blob_patch.json}
# -mno-dsbt -fno-pic: the package defaults to uClinux shared-library code. -msdata=none: far data, never B14, as
# --mem_model:data=far. -mlong-calls: code runs in L2 and in SDRAM, too far apart for a B.
CF=(-march=c64x -mlittle-endian -mno-dsbt -fno-pic -msdata=none -mlong-calls -std=gnu99 -ffreestanding
    -O2 -fno-guess-branch-probability -fno-tree-ter -fno-tree-sink
    -fno-tree-loop-distribute-patterns -ffunction-sections -fdata-sections -Wall -Wno-unknown-pragmas
    -Dfar= -Dnear= -include c6x.h -DNDEBUG $IMGP
    -I"$ROOT/gcc/include" -I"$ROOT/src" -I"$ROOT/shim" -I"$ROOT/shim/c64x" ${EXTRA_CFLAGS:-})
AF=(-march=c64x -mlittle-endian)

asm() {     # $O/$1.s -> $O/$1.o
    python3 "$ROOT/gcc/align.py" "$O/$1.s" "$O/$1.p" && "${P}as" "${AF[@]}" "$O/$1.p" -o "$O/$1.o"
}
own() {     # options of one file: at -O2 the CABAC file is too big for L2, and the deblocking without these
    case "$1" in
    c64avc_deblk) echo -fno-gcse -fno-tree-pre -fno-tree-ch -fno-ivopts ;;
    c64avc_cabac) echo -Os ;;
    esac
}
one() {     # source -> object
    local s=$1 b
    b=$(basename "${s%.*}")
    case "$s" in
    *.asm) python3 "$ROOT/gcc/ti2gas.py" "$s" "$O/$b.s" && asm "$b" ;;
    *.c)   python3 "$ROOT/gcc/ti2gcc.py" $([ -n "${C_LOOPS:-}" ] || echo -k) "$s" "$O/$b.c" &&
           "${P}gcc" "${CF[@]}" $(own "$b") -S "$O/$b.c" -o "$O/$b.s" && asm "$b" ;;
    esac
}
python3 "$ROOT/gcc/ti2gcc.py" "$ROOT/src/c64avc_internal.h" "$O/c64avc_internal.h"
pids=()
[ -n "${C_LOOPS:-}" ] || "${P}as" "${AF[@]}" "$ROOT/gcc/kernels/kernels.s" -o "$O/kernels.o"
for s in "$ROOT"/src/*.c "$ROOT"/src/c64x/*.asm "$ROOT"/shim/*.c "$ROOT"/shim/c64x/*.c "$ROOT"/shim/blob/*.c \
         "$ROOT"/gcc/libc_gcc.c; do
    one "$s" & pids+=($!)
    if [ ${#pids[@]} -ge 6 ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
done
for f in divsi3 modsi3 udivsi3 umodsi3 udivmodsi4 divmodsi4 strasgi; do
    "${P}gcc" -march=c64x -mno-dsbt -fno-pic -xassembler-with-cpp -DL_$f -c /opt/c6x/lib1funcs.S -o "$O/lib_$f.o" &
    pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done

# asm6x's linker makes "trampolines" for a B out of reach (+-4 MiB); GNU ld does not. Find the C functions the assembly
# (in L2) calls that lie outside it, and give the assembly a veneer in L2 instead. B31 is free for that in the ABI.
order() { awk -v r="$1" '$1==r{printf "*%s(%s) ", $2, $3}' "$ROOT/gcc/layout.txt"; }
sed "s/@ORG@/$ORG/; s/@LEN@/$LEN/; s|@HOT@|$(order hot)|; s|@HOT2@|$(order hot2)|; s|@TEXT@|$(order text)|" "$ROOT/gcc/blob_gcc.ld.in" > "$OUT/blob.ld"
link() { "${P}ld" --no-warn-rwx-segments --gc-sections -T "$OUT/blob.ld" -Map "$OUT/ld.map" "$@" "$O"/*.o -o "$OUT/blob.elf"; }
link --noinhibit-exec > "$OUT/link1.log" 2>&1 || true
far=$(python3 - "$OUT/link1.log" <<'PY'
import re, sys
print(' '.join(sorted(set(re.findall(r'truncated to fit: R_C6000_PCR_S\d+ against (?:undefined )?symbol .(\w+)',
                                     open(sys.argv[1]).read())))))
PY
)
if [ -n "$far" ]; then
    echo "veneers: $far"
    {
        echo '        .section .c64avc_hot.veneers,"ax",@progbits'
        for f in $far; do
            printf '        .global __far_%s\n__far_%s:\n' "$f" "$f"
            printf '        mvkl .s2 %s, b31\n        mvkh .s2 %s, b31\n        b .s2 b31\n        nop 5\n' "$f" "$f"
        done
    } > "$O/veneers.s"
    for a in "$ROOT"/src/c64x/*.asm; do
        b=$(basename "${a%.*}")
        # shellcheck disable=SC2086
        python3 "$ROOT/gcc/ti2gas.py" "$a" "$O/$b.s" $(printf -- '-F %s ' $far)
        asm "$b"
    done
    "${P}as" "${AF[@]}" "$O/veneers.s" -o "$O/veneers.o"
fi
link

"${P}objcopy" -O binary --gap-fill 0 "$OUT/blob.elf" "$OUT/blob.bin"
"${P}objdump" -d "$OUT/blob.elf" > "$OUT/blob.dis"
if grep -qiE '\bb14\b|\bsploop' "$OUT/blob.dis"; then echo "ERROR: B14 or SPLOOP in the blob" >&2; exit 1; fi
end=0x$("${P}nm" "$OUT/blob.elf" | awk '$3=="blob_end"{print $1}')
echo "c64avc blob (GCC) $ORG..$end = $((end - ORG)) bytes"
python3 -I "$ROOT/scripts/wordswap.py" "$OUT/blob.bin" "$OUT/blob_be.bin" "$((end - ORG))"
hdr=$("${P}nm" "$OUT/blob.elf" | awk '$3=="blob_header"{print $1}')      # where ld put it, for build.py's check
[ -n "$hdr" ] || { echo "ERROR: no blob_header in blob.elf" >&2; exit 1; }
printf 'ENTRY POINT SYMBOL: "_blob_header"  address: %s\n' "$hdr" > "$OUT/blob.map"
python3 -I "$ROOT/scripts/blob_patch.py" --image "$IMAGE" "$OUT" ${STOCK:+"$STOCK"}
"${P}size" -A "$OUT/blob.elf"
IMAGE=$IMAGE python3 -I "$ROOT/gcc/inputs.py" "$OUT" > "$OUT/blob.gcc.sha256.tmp"
mv "$OUT/blob.gcc.sha256.tmp" "$OUT/blob.gcc.sha256"
