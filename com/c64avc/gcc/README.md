# The H.264 blob, built with GCC

An optional way to build the decoder blob with free tools: GCC and binutils for the C6000, from Fedora's packages, in a
container. It needs no TI account, no TI download and no TI file, so it can also run in CI. It compiles the same sources
as TI's build (`../src`, `../shim`), which stay as they are.

**TI's build, `../scripts/dsp_build.sh`, stays the default.** Nothing uses this directory unless you ask for it.

**This build has run in one car, for a short time.** See [what was tested](#what-was-tested) and [what was not](#not-tested).

## Building

From the repository's root, with Docker (arm64 or x86_64):

```bash
docker build -t c6x-gcc com/c64avc/gcc
OUT=/path/to/dsp-gcc; mkdir -p "$OUT"
for i in 2356132 2363004 2362340 2362232 2026684; do
    docker run --rm -v "$PWD:/repo:ro" -v "$OUT:/out" -e IMAGE=$i c6x-gcc /repo/com/c64avc/gcc/build.sh
done
```

`$OUT` then has the directories and files of TI's build (`dsp-c64avc/blob.bin`, `dsp-2363004-c64avc/blob.bin`, ...). To put
them on a stick, build it with

```bash
DSP_PREBUILT=1 DSP_BUILD="$OUT" ... python3 cpl/tools/build.py --out /path/to/out
```

`DSP_PREBUILT=1` takes the blobs in `DSP_BUILD` and needs no `TI_CGT`. The last step of `build.sh` writes `blob.gcc.sha256`, a hash
of its inputs (`inputs.py`: the sources, `IMAGE`, `EXTRA_CFLAGS`, `C_LOOPS`) and of the blob. `build.py` stops when it is missing or
does not match: after a change of the sources, for a `C_LOOPS=1` build, or for a blob of TI's build. Run `build.sh` again then.
Without `DSP_PREBUILT=1`, `build.py` works as always: it does not accept these blobs and builds TI's in their place. So use a
`DSP_BUILD` of its own for GCC's.

## How it works

| File | What |
|---|---|
| `Dockerfile` | the tools, pinned: GCC 15.2.1, binutils 2.45, and GCC's source file for the divide helpers (the package's `libgcc.a` is for the C674x) |
| `build.sh` | the build: copies of the sources are converted, compiled and linked |
| `inputs.py` | the stamp `blob.gcc.sha256`, for `build.sh` and `cpl/tools/build.py` |
| `ti2gcc.py`, `include/`, `libc_gcc.c` | TI's pragmas, intrinsics and `memcpy` for GCC |
| `ti2gas.py`, `align.py` | the assembly of `../src/c64x` in GNU syntax; padding so that no branch target spans two fetch packets, as TI's assembler does |
| `blob_gcc.ld.in`, `layout.txt` | the linker script, with the addresses of `../shim/blob/blob_c64avc.cmd`, and the order of the functions |
| `kernels/` | 28 loops in assembly (below) |
| `sim/` | a simulator of the C64x core and the tests that run on it |
| `compare_asm.py` | compares the assembled `../src/c64x` with TI's objects, for who has them |

GCC overlaps the iterations of a loop only for the C64x+ and later, not for the DM642's plain C64x. Compiled from C, the
picture conversion took 5 to 12 times TI's cycles here. So the loops that matter are assembly: `kernels/gen_la.py` has their
bodies, written by hand from our C, `sched.cpp` finds the cycles, units and registers, and `kernels.s` is the result
(committed; `make.sh` makes it again). No output of TI's compiler is in it.

The C stays the definition. `kernels/glue.py` puts the loops into the copies of the C and holds a hash of the text each one
was written from. **When somebody changes that C, this build stops** until the loop has been looked at and the hash is
renewed (`python3 kernels/glue.py FILE.c` prints it). TI's build is not affected.

## What was tested

On a PC, in the simulator, with blobs of this tree. TI's blob was built with cl6x 7.4.24 for comparison.
The comparisons with TI's blob and the sizes are from before `milestone` of 30 December 2026 was merged; what was run again
after it is [below](#after-the-merge).

- All five images build, fit their memory, and pass `blob_patch.py` and the checks of `build.py`. The blob for 2363004 has
  1,085,600 bytes (TI: 1,085,728). The x86_64 and the arm64 container give the same bytes.
- **Decoding**: 18 clips made with x264 (P and I pictures, weighted prediction, 1 to 4 references, slices, 8x8 transform,
  scaling matrices, cropping, 400x240 to 1280x720 and 480x1088). GCC's blob, TI's blob, the same C on the PC and FFmpeg give the
  same pictures, 12 frames a clip, one with 60. With an interrupt about every 7 and every 97 cycles, six clips
  decode the same. The blobs for the other four images: two clips each.
- **The loops**: 4,604 random cases a run against the compiled C (`sim/loops.cpp`), four runs, two of them with interrupts: no
  difference. `kernels/check.py` finds no broken resource rule in `kernels.s`.
- **The conversion** gives the same bytes as TI's blob for every colour conversion.
- **The assembly**: all 3,978 execute packets are the same as in TI's objects. The 156 operands the linker fills in and the
  tables are not part of that comparison.

Cycles per frame against TI's blob, with a rough model of the cache misses (`-c`): from 2 % more to 47 % less. The three clips
closest to CarPlay's stream (800x320, one reference, no weighted prediction): 0 to 8 % less; the large gains are clips with
weighted prediction. The conversion of full-range BT.601 pictures: 8 to 14 % less; the other conversions: 5 to 21 % more.
This compares two builds. It does not say how fast they are in the car.

`hscale_row_y` (Wide mode) is the one difference from TI's blob: for 1280 to 720 the first pixel of a row is 137 in TI's blob and
128 in GCC's and in the same C on the PC. TI's compiler seems to turn the clamp of a negative index in `one_ref` into
an unsigned compare.

<a id="after-the-merge"></a>**After the merge** of `milestone` of 30 December 2026: all five images build (2363004: 1,085,344 bytes). Six clips decode as
in FFmpeg, three of them also with an interrupt about every 7 and every 97 cycles, and two clips on each of the other images.
The two new error paths, on 2363004: when the row hook reports that the L2 code is lost, the call returns with
an error and the pictures from the next I picture on are right; when a QDMA's end is never seen, the bounded wait
gives up, counts it and the decoder goes on. `kernels/check.py` and `sim/loops.cpp`: no fault, no difference.

**In a car**, on 26 December 2026, with DSP image 2363004: this tree's blob showed CarPlay for about 45 s at 1280x480, about
23 pictures/s with the limit at 25. In the attempt before that there was no picture, as the decoder got no PPS; the cause is not
known. The fork this comes from has the same build with a slightly different decoder and shim. Its blob ran for several drives in
the same car, with pictures as with TI's.

## Not tested

- This tree's blob on a longer drive, its speed against TI's in the car, and any GCC blob on the images 2356132, 2362340,
  2362232 and 2026684.
- The shim's own entry points, the video output (`rgbout.c`, `pcim.c`), the clock block and the calls into the car's image: the
  simulator calls the decoder and the conversion directly. Only the car run covers these.
- A real CarPlay recording.
- The simulator itself was written for this. Its only check is that TI's blob decodes correctly on it.
- How long GCC's own code can hold off interrupts. The loops of `kernels/` run with interrupts off for at most about 1,700
  cycles (TI's build allows itself 2,000).

## Running the tests

```bash
cd com/c64avc/gcc
docker run --rm -v "$PWD/../../..:/repo:ro" -v "$OUT:/out" c6x-gcc \
    python3 /repo/com/c64avc/gcc/sim/prepare.py gcc /out/dsp-2363004-c64avc /out/sim       # "ti" for a blob of TI's build
c++ -std=c++17 -O2 -w sim/decode.cpp sim/c64sim.cpp -o "$OUT/decode"
ffmpeg -f lavfi -i testsrc2=size=800x480 -frames:v 12 -c:v libx264 -bf 0 -pix_fmt yuv420p clip.264
ffmpeg -i clip.264 -pix_fmt yuv420p clip.yuv
"$OUT/decode" "$OUT/sim" clip.264 clip.yuv -c
python3 kernels/check.py kernels/kernels.s
```

- `sim/loops.cpp` compares the loops with the C: it takes a blob built with `-e C_LOOPS=1` (and another output directory) and a normal
  one, both prepared. `sim/kernels.cpp` and `sim/conv.cpp` compare the conversion of two blobs. All are compiled like `decode`.
- `layout.txt`: `decode SIM CLIP -T TRACE` for a few clips, then `layout ld.map 50 TRACE... > layout.txt`. The present one was
  made with the fork's build.
