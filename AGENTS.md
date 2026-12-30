# AGENTS.md

Notes for coding agents (and people) changing this repository: what the code runs on, what can be checked without
the car, and how changes get merged. Questions from users are answered in [FAQ.md](FAQ.md) and the READMEs.

## What is where

| Path | What it is |
|---|---|
| `cpl/` | CarPlay: `CPPlugin.so` (the plugin HmiMain loads), `libcicplay.so`, installer, stick settings, build |
| `com/c64avc/` | The H.264 decoder blob for the CIC's DM642 DSP |
| `com/instmenu/` | The install stick with an on-screen menu for both plugins |
| `com/wireless/realtek/` | Realtek's RTL8821CU firmware, unmodified |
| `aa/` | A copy of the Android Auto project: leave it as it is (see below) |

The submodules (mbed TLS under `aa/third_party/`, FAAD2, lwIP and Monocypher under `cpl/third_party/`) are never
edited: `cpl/tools/build.py` applies `cpl/patches/` to copies. opus and playfair are vendored with the changes listed in
`NOTICE`; a change to them or new third-party code goes into `NOTICE` too. `cpl/src/dsp/` (cicaalive, dspload) comes
from the Android Auto plugin and is under PolyForm Noncommercial, not GPL: licences are per directory, see `NOTICE`.

`build.py` compiles every `.c` in `cpl/src/{common,mfi,iap2,airplay,wired,net,bt,wireless,cic}`, and of FAAD2, lwIP,
Monocypher and playfair only the files listed in `cpl/third_party/sources.txt`. Anything else needs a change in
`build.py`. It compiles with paths relative to `cpl/` and stops if a host path ends up on the stick.

## The target

- The CIC HIGH runs QNX 6.3.2 on a little-endian SH4. Everything for it is built with `ntosh-gcc` / `ntosh-g++` 3.3.5
  from QNX Momentics 6.3.0 SP3 (Windows, not distributed). The DSP is a plain C64x core (DM642), built with TI C6000
  code generation tools 7.4.24.
- C is `-std=gnu99` (`-std=c99` for mbed TLS and dspload); c64avc's C is C89. C++ is gcc 3.3.5 with
  `-fno-exceptions -fno-rtti` and no C++ runtime headers. `cpl_hmi.cpp` uses no `new`/`delete` and no `bmw::` types.
- Not on the target: `<stdatomic.h>` and `__sync` builtins (use `cp_atomic.h`, and a mutex to hand data over),
  `memmem` (use `cp_memfind`), `/dev/random`, IPv6 and a CDC NCM driver (hence lwIP). A misaligned 32-bit access
  faults.
- Never let an `assert()` reach the CIC: it would take HmiMain down. FAAD2 and the DSP blob are built with
  `-DNDEBUG`, and lwIP's asserts only log. No `-fomit-frame-pointer` on FAAD2 or opus. The libgcc helper functions
  (`__sdivsi3_i4` and others) must be linked in, never imported: `build.py` stops if a `.so` imports one.
- The NOR flash (`/mnt/EFS_RO`) that holds `CPPlugin.so` and its manifest is nearly full; the menu XML already moved
  to the HDD for that reason. Keep `CPPlugin.so` a thin shim and put new code and texts into `libcicplay.so` on the
  HDD. The two talk through `cpl/src/cic/cpl_hmi_api.h`: bump `CPL_HMI_API_VERSION` when it changes. A new import of
  `CPPlugin.so` from HmiMain's libraries has to be listed in `cpl/tools/link_providers.json`.
- HmiMain calls the plugin on its HMI thread: never let that thread wait on the phone or the network, queue the work
  to libcicplay's thread (`cicplay.c`). Long background work runs at a priority below io-usb and HmiMain.
- Every retry loop needs its deadline and cancel check on each pass, also on a `continue`: a skipped check once
  switched an iPhone's USB configuration 1,695 times.
- Log through the part's own logger (`LOG*` from `cpl/src/common/cp_log.h` in libcicplay's C code, `clog` /
  `sh_clog` in the plugin's C++), only while `logs.on` exists, and never to HmiMain's stderr.
- CIC paths, switch files and limits are in `cpl/src/cic/cpl_paths.h`. An install never touches
  `/mnt/hbdebug/cpl/state` (pairing). CarPlay never changes Android Auto's files.

## Checking a change without the car

Few contributors have the QNX toolchain, and nobody has every car. Say in the pull request what you could not build
or test. On a Mac or Linux host:

- Protocol code compiles with the host compiler, for example
  `xcrun clang -std=gnu99 -fsyntax-only -Icpl/src -Icpl/src/common -Icpl/src/cic -Icpl/src/lwip_port FILE.c` (add the
  submodule include folders for files that use lwIP, mbed TLS or Monocypher). macOS has no
  `pthread_condattr_setclock`, so the files that call it fail there (Linux has it), and `com/instmenu/src/instmenu.c`
  needs QNX headers.
- `python3 cpl/tools/verify_sh4_chacha.py --self-test` runs without the toolchain.
- Shell scripts: `ksh -n`, and run the changed part with stand-ins in `sh`, `ksh` and `dash`. A Mac's ksh is ksh93,
  not the CIC's ksh, so keep to what the scripts already use.
- The code has host hooks (`#ifndef __QNX__`, `CPL_HMI_HOST_TEST`) for your own harnesses. Keep harnesses and test
  setups out of the repository: it holds only the code needed to build the plugin.
- The CarPlay build is in [cpl/README.md](cpl/README.md#building-the-stick) (`--no-blob` skips the TI tools). The
  install menu's stick build is not in the repository (`instmenu.c` needs `-DIM_VERSION`), so say when it was not
  built.

## Scripts that run on the CIC

These are `cpl/installer/*.plain.sh`, `cpl/installer/cpl_install.sh` and `com/instmenu/installer/*.plain.sh`. They run
under the CIC's `/bin/ksh`.

- Edit the `.plain.sh` files. `build.py` encodes cpl's two into the stick's `copie_scr.sh` and the recovery script
  with `aa/tools/encdec_sh.py`; no encoded script is committed. `cpl_install.sh` is sourced as it is.
- Use only what the scripts already use: `cp`, `mv`, `rm`, `chmod`, `mkdir` (one level), `mount`, `sync`, `ls`,
  `df`, `cat`, `echo`, `sleep`, `kill`, `wait`, `read`, `sloginfo`, `pidin`, `uname`, `ifconfig`, `[ ]`, `$(( ))`
  and parameter expansion. Byte compares and the reboot go through dspload (`verify`, `sysreboot`). The CIC
  has no `sed`, `expr` or `rmdir`, the scripts use no `grep`, `date` cannot be relied on, and `mkdir -p` fails
  across `/mnt` (make one level at a time).
- The stick's folder comes in as `$1` (or `INST_STICK` from the menu) and is mounted under `/mnt/umass*`. Never
  assume `/fs/usb0`; only the Android Auto installer does.
- Copy with `inst` (it copies only what differs, verifies and renames) and reboot once, only when something changed,
  so a stick never loops.
- People edit stick files on Windows: expect CRLF line ends in anything read from the stick.
- Write what happened into the stick's report (`CPLINSTALL.TXT`, `INSTALL.TXT`, `INSTMENU.TXT`): it is all a reporter
  can send back.

## HmiMain builds and DSP images

- A build is supported by its row in `kIbaProfiles` (`cpl/src/plugin/iba_profiles.h`), made with
  `aa/tools/hmi_profile.py` from that build's HmiMain (steps in [aa/README.md](aa/README.md#other-hmimain-builds)),
  and its `IbaCurrentPU` address in `kPuAddrs` (`cpl/src/plugin/CPPlugin.cpp`). Optional rows: `kCamBuilds` (without
  one there is no camera guard), `kDarkBuilds`, `kTuiVideoBuilds`, `kGpsRawBuilds` (`cpl_hmi.cpp`) and `kMetaBuilds`
  (`cpl_meta_hmi.cpp`).
- `iba_firmware.h` and `iba_marshal.h` are generated: do not edit them by hand. The install menu includes the iba
  headers from C, so they have to stay valid C.
- The install menu's Extract FS0 writes `CICVER/fs0.img`; `cpl/tools/extract_fs0.py` takes `HmiMain` and
  `dvd_dm642.bin` out of it. The maintainer often adds a build from those two files shared in an issue.
- Add the build to the table in [cpl/README.md](cpl/README.md#supported-hmimain-builds): 🟢 from B1107 on, 🟡 before
  that (older USB host driver). 🟢 becomes ✅ only after someone reports it working in a car, and the pull request links
  that report.
- A new DSP image touches `com/c64avc/scripts/dsp_build.sh`, `blob_patch.py`, `shim_image_<size>.h` and
  `shim_image.h`, `DSP_IMAGES` in `build.py`, `cpl_dsp` in `cpl_install.sh`, `dspload.c`, and the image lists in
  `com/c64avc/README.md` and `cpl/README.md`.

## Texts, languages and the UI

- English texts are in `cpl/src/cic/cpl_messages.h`, their translations in `cpl/src/cic/cpl_i18n.h` (UTF-8 without
  BOM, keep every `%s`). A changed English text shows in English until its row there is updated. The button labels
  and the idle status (`kCplWords`) are also in `CPPlugin.so` on the flash. `plugin.log` stays English.
- HmiMain numbers its languages in more than one way. Take a language's number from a CIC's log, not from a list.
- The install menu's font has only `A-Z a-z 0-9 . , : - % / ( ) _ > ! +` and space; anything else is drawn blank.
- Use the CIC's own UI components, listed in
  [cic-plugin-framework](https://github.com/josemalm32/cic-plugin-framework/blob/main/docs/research/cic-components.md).

## Settings

- A setting people rarely change goes on the stick (`cpl/stick/CPLSET/`) or into the install menu's Config. The
  Settings page on the CIC is for what people switch often.
- Prefer a line in an existing file (like `buttons.txt`) to a new file, and a fixed value to a switch when one value
  works for everyone. No settings for passwords or keys.
- Document a new setting in `cpl/README.md`.

## Privacy

- No log line may hold what the phone says about its owner (streets, destinations, callers, what is playing), names,
  serial numbers, MAC or IPv6 addresses, pairing identifiers, keys or passwords. Log a length with `cp_log_len()`
  instead.
- Never commit `fs0.img` (it holds the VIN and owner data), HmiMain, DSP images or other BMW software, or an Apple
  MFi certificate or key, and never attach `fs0.img` or MFi files anywhere. HmiMain and `dvd_dm642.bin` are shared in
  an issue only to add a build. `.gitignore` only knows their usual names, so check what you stage.
- Logs and files attached to issues can hold private data: use them locally, never re-post or commit them. If
  someone posts `fs0.img` or their VIN, tell them to delete it.

## `aa/` and the Android Auto project

- `aa/` stays unchanged until this repository is merged back into josemalm32's project. Send Android Auto changes to
  [josemalm32/bmw-cic-androidauto](https://github.com/josemalm32/bmw-cic-androidauto).
- Much of `cpl/` and `com/` began as a copy of it (`cpl/src/dsp/`, the iba headers, the installers, the install
  menu's screen code), and that project has since taken c64avc from here. After a fix in one of these, it helps to
  check whether that project's current `main` has the same bug (`aa/` here is older) and send it a twin pull
  request, each linking the other.

## Pull requests

- Send fixes as pull requests.
- Before you start, search the open pull requests, `git log` of `milestone` and the newest pre-release: the
  maintainer often has the same change already, released or on its way.
- Base the branch on `milestone` and open the pull request against it. `main` only receives releases. The exception
  is a file GitHub reads from the default branch, like the issue forms.
- `milestone` can be untested, or briefly not build, between pre-releases.
- One topic per pull request, only the commits that belong to it, conflicts resolved by you. Keep the diff small:
  use the parameter or file that already exists.
- Pull requests are usually squash merged, so the title becomes the commit subject: `<area>: <plain sentence>`, for
  example `cpl: the iAP2 log leaves out the iPhone's serial number and Bluetooth address`. Areas in use: `cpl:`,
  `docs:`, `instmenu:`, `wireless:`, `github:`.
- In the description say what changes and why, link the issue, and say what was tested where. Descriptions here
  often name the car and the HmiMain build, and for phone-side changes the phone, iOS version and wired or wireless.
  If it was not tested in a car, say so.
- Keep documentation short. Answers for users go into the FAQ.
- Releases, tags, `CPL_VERSION` and the labels are the maintainer's.
- Report security problems privately (the repository's Security tab, Report a vulnerability), not in a public issue
  or pull request.

## Answering issues

Point to the FAQ first: [What do I put in an issue?](FAQ.md#what-do-i-put-in-an-issue) lists the details and logs
to ask for. Many reports come down to the coding (`REMOTE_HMI` not aktiv), an unsupported build, or a bug fixed in
a newer release.
