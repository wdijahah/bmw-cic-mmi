# cpl: CarPlay for the BMW CIC

CPPlugin and libcicplay: wired and wireless Apple CarPlay on the CIC HIGH head unit (QNX 6.3.2, SH4), with its
installer and the stick's settings. It is installed by its own USB stick and leaves Android Auto (`../aa/`) alone.

## Getting the sources

```
git clone --recurse-submodules <this repo>      # or, after a plain clone: git submodule update --init --recursive
```

The build uses mbed TLS from `aa/third_party/mbedtls`, FAAD2, lwIP and Monocypher from `cpl/third_party/` (all git
submodules), the c64avc decoder from `com/c64avc/` and the RTL8821CU firmware from `com/wireless/realtek/`.

## What you need

- **QNX Momentics 6.3.0 SP3**, its SH4 GNU tools (`ntosh-gcc-3.3.5` ...): `QNX_HOST` / `QNX_TARGET` point at it.
  Only the GNU tools are run (no qcc, no licence check).
- **TI C6000 code generation tools 7.4.24** (the last release for the plain C64x): `TI_CGT` points at it.
- Python 3.9+, and Pillow for `cpl/tools/make_oem_icon.py`.
- An **MFi identity** (`certificate.p7b`, `identity.pk8`) in a directory of your own, outside the repo: `MFI_DIR`.
  Without it the stick is built without `MFI/`.

## Building the stick

From the repository's root:

```bash
python3 cpl/tools/make_oem_icon.py --out /path/to/icons      # once: the CarPlay OEM exit icons
QNX_HOST=... QNX_TARGET=... TI_CGT=... DSP_BUILD=/path/to/dsp-build \
MFI_DIR=/path/to/mfi ICONS_DIR=/path/to/icons \
    python3 cpl/tools/build.py --out /path/to/out
```

The stick is `out/usb/` (copy its contents to the root of a FAT32 stick); `out/cic_cpl-<version>.zip` is the same
without the MFi identity, `out/cic_cpl-recovery.zip` is a stick that uninstalls CarPlay, and `out/cic_cpl-fs0.zip`
is a read-only stick that dumps `/dev/fs0` (also buildable standalone with `cpl/tools/build_fs0_stick.py`). `--no-blob`
builds without the DSP decoder blobs (the TI tools are then not needed).

## Supported HmiMain builds

| HmiMain build                             | Date       | DSP image |
| ----------------------------------------- | ---------- | --------- |
| `CIC_L6_Release B1003-500-0947B` Build 51 | 2009/11/13 | 2026684   |
| `CIC_L6_1009 B1009-500-1019C` Build 91    | 2010/05/06 | 2356132   |
| `CIC_L6_1009 B1009-500-1023AJ` Build 100  | 2010/06/09 | 2356132   |
| `CIC_L6_1009 B1009-500-1023B` Build 103   | 2010/06/14 | 2362232   |
| `CIC_L6_1009 B1009-500-1023BJ` Build 106  | 2010/07/01 | 2356132   |
| `CIC_L6_1009 B1009-500-1023C` Build 107   | 2010/07/01 | 2362340   |
| `CIC_L6_1103 B1103-500-1048A` Build 43    | 2010/11/26 | 2363004   |
| `CIC_L6_1103 B1103-500-1049A` Build 44    | 2010/12/03 | 2363004   |
| `CIC_L6_1107 B1107-501-1121A` Build 11    | 2011/05/20 | 2363004   |
| `CIC_L6_1107 B1107-501-1123B` Build 14    | 2011/06/06 | 2363004   |
| `CIC_L6_1107 B1107-501-1123C` Build 15    | 2011/07/12 | 2363004   |
| `CIC_L6_1107 B1107-501-1123I` Build 23    | 2011/08/31 | 2363004   |
| `CIC_L6_1107 B1107-501-1123L` Build 32    | 2011/10/21 | 2363004   |
| `CIC_L6_1107 B1107-501-1123Q` Build 41    | 2012/01/12 | 2363004   |
| `CIC_L6_1107 B1107-501-1123S` Build 46    | 2012/04/05 | 2363004   |
| `CIC_L6_1203 B1203-490-1135A` Build 68    | 2011/08/31 | 2363004   |
| `CIC_L6_1203 B1203-490-1143A` Build 72    | 2011/10/21 | 2363004   |
| `CIC_L6_1203 B1203-490-1215A` Build 105   | 2012/04/05 | 2363004   |
| `CIC_L5_1107 B1107-501-1121A` Build 12    | 2011/05/20 | 2363004   |
| `CIC_L5_1203 B1203-490-1207A` Build 77    | 2012/02/09 | 2363004   |

If your HmiMain or DSP image is not listed:

1. Copy the contents of `cic_cpl-fs0.zip` (built by `cpl/tools/build.py` or `cpl/tools/build_fs0_stick.py`) to the root
   of a FAT32 USB stick and plug it into the running CIC. It is read-only on the CIC and writes `CICVER/fs0.img`
   (raw copy of `/dev/fs0`), then reboots once when done.
2. On a PC, extract `HmiMain` and `dvd_dm642.bin` from the dump:

   ```bash
   python3 cpl/tools/extract_fs0.py CICVER/fs0.img
   ```

3. Open an issue with `HmiMain`, `dvd_dm642.bin`, `CICVER.TXT`, and your `plugin.log`. Do not share `fs0.img` itself:
   it contains private vehicle and owner data.

## Wireless

Wireless CarPlay needs a USB Wi-Fi + Bluetooth dongle with the Realtek **RTL8821CU** chip. Tested: TP-Link Archer
T2UB Nano. Other RTL8821CU Wi-Fi + Bluetooth dongles should work but are untested. Dongles with other Realtek chips
(RTL8811CU, RTL8812BU, RTL8188 and so on) are not supported.

While wireless CarPlay runs, the logs can be fetched without the stick: open `http://192.168.50.1/logs` in the phone's
browser. They contain the CarPlay Wi-Fi password and the phone's identifiers.

### Pairing code and Wi-Fi password (2027.1.36, from wdijahah's 2026.12.19)
- A new iPhone pairing over Bluetooth opens a "Bluetooth pairing" page on the CIC with a 6-digit code and Yes / No.
  The iPhone shows the same code: confirm on both. Without an answer in 30 s the pairing is refused. Phones paired
  before keep their key and connect without a code.
- Each new pairing gets a new Wi-Fi password, instead of one kept for ever.
- The logs no longer hold the phone's Bluetooth or Wi-Fi address or its UDID.

### Car switched off (2027.1.36, from wdijahah's 2026.12.19)
- CarPlay disconnects 5 s after the car is switched off (Clamp R off), as BMW's own Bluetooth does; in a call it waits
  for the call to end. Switched on again within the 5 s, CarPlay stays. Switched on later, CarPlay connects again by
  itself when Auto-open is on.
- `CPLSET/offdelay.txt`: the seconds, 0 to 30 in steps of 5. `CPLSET/clamp.off`: CarPlay stays connected as before.
- Unlike wdijahah's, the phone is not paused during the delay.

## Button remapping (`CPLSET/buttons.txt`)

See [`CPLSET/buttons.txt`](stick/CPLSET/buttons.txt) on the USB stick. Defaults:

- **iDrive hardkeys** (active while CarPlay is on screen and not under camera/PDC): `menu` (default `home`), `option` (`cic_home`), `media` / `cd` (`now_playing`), `radio` (`stock`), `tel` (`phone`), `nav` (`maps`).
- **NAV outside CarPlay**: `nav_outside` (default `stock`) is the NAV hardkey while a CarPlay session runs but CarPlay is not on screen (CIC menus, radio, ...): `maps`, `now_playing`, `phone` or `music` opens that CarPlay screen in place of BMW navigation; `stock` keeps BMW navigation. Inside BMW navigation NAV stays BMW's (map / menu), not under camera/PDC either, and without a session NAV is always BMW's. On other screens the plugin finds, in HmiMain's own code, the two calls the main menu's NAV function makes to open the navigation, and takes only those (`nav_outside (main menu)` in the log; if they are not found NAV stays BMW's).
- **Steering wheel / center stack**: `mfl_voice` / `ptt` (`siri`), `mfl_tel` (`call`), `mfl_skip` (`skip`), `panel_skip` (`skip`), `mfl_wheel` / `wheel` (F-series steering-wheel scroll wheel turned, `list` = BMW's track list in the cluster, previous / song title / next, turn to choose and push to do it; `skip` = one track a flick, `mfl_wheel_inverted=1` swaps up and down, default `0`; or `stock`), `mfl_wheel_press` / `wheel_press` (its short push, on the release: `play_pause` or any single-button action). While CarPlay audio is the source, the skip keys and the scroll wheel are CarPlay's alone (the car does not react to them, and a long push of the scroll wheel does nothing); on any other source they are the car's. A scroll wheel push set to a non-media action (e.g. `select`) is CarPlay's whenever that action is, like the other steering-wheel buttons.
- **Actions**: `stock` (pass through to CIC), `home`, `back`, `select` (the knob's push), `cic_home` (leave CarPlay to CIC Main Menu), `maps`, `now_playing`, `phone`, `music`, `siri`, `play_pause`, `play`, `pause`, `next`, `prev`, `call` (answer/end active call even when hidden, else CarPlay Phone), `call_only` (answer/end calls, else stock CIC), `call_accept`, `call_end`, `mute`, `skip` (`mfl_skip` / `panel_skip` / `mfl_wheel` only), and `list` (`mfl_wheel` only).

If `CHmiApplicationManager` cannot be resolved at runtime, `menu` and any `cic_home` binding stay stock CIC so you cannot be stranded without a CIC Main Menu button.

## Dark mode

**Apple CarPlay > Day/Night** (the button shows the choice) sets when CarPlay is dark. A choice applies at once; only in a session that began with "Never" CarPlay reconnects by itself for it. It is kept in `/mnt/hbdebug/cpl/dark.txt`, which the installer never touches.

**Apple CarPlay > Phones** lists the phones paired for wireless CarPlay, in the order they are called: the main phone (if one is chosen), then the one used last, then the rest. Press a phone to connect it now, make it the main phone or remove it; "Add a phone" calls nobody until a new one has paired. A phone that is removed must also forget the car before it can pair again. The list is `/mnt/hbdebug/cpl/state/bt_bonds.txt`. By cable the phone that is plugged in is used.

- **Never**: CarPlay looks as it did without this setting.
- **Automatic (car lights)** (default here; upstream: "Never"): while the dipped beam is on, also in daylight when it rains.
- **Automatic (day / night)**: by the car's own day / night signal, which the CIC's map follows when its colours are automatic. A car that does not send it gets "Automatic (car lights)".
- **Always**.

Both automatic choices need the car's signals, read so far in `B1107-501-1123B` (tested in a car by m-zeb, who wrote this) and `B1107-501-1123S`. The line under the choices shows what the car says now.

## Music in the instrument cluster

The instrument cluster shows what CarPlay plays. With CarPlay the car's source is AUX, for which the
cluster's entertainment list (the one the steering-wheel scroll wheel opens) only says "AUX active / Steer. wheel switch
controls inactive!". While CarPlay plays, those lines are the track's title, artist and album instead. Nothing to set, and
it works with every app that tells iOS what it plays. The code in HmiMain that sends this list is found from its vtable
and compared with the code of `B1107-501-1123B`, where it was read and tested: a build with the same code gets the track
info, any other is left alone (`plugin.log`: `cluster track hook`). A line shows about 21 characters (a longer title is broken over two), in the letters the cluster's font has.

With `mfl_wheel=list` in `buttons.txt` and the switch `CPLSET/queue.on` the same list becomes the phone's playback queue
(where the code that sends the list's position and style is that of `B1107-501-1123B` too, and the two are found beside
the list in the car's memory; `plugin.log` says so: `cluster track: the queue as a list`, `cluster list: position and style`), in
the look of the car's own track lists: the scroll wheel moves the mark, a push plays the marked track, and the track that
plays has the tick. Left alone for a few seconds, the list goes back to the track's three lines. `queue.on` makes CarPlay
ask the phone for its queue and offer to set its position (iAP2 `0x5003`); a phone that refuses the identification with
that gets it again without, and where an app has no queue, or the checks above do not hold, the wheel skips as with
`mfl_wheel=skip`. Both parts are tested in `B1107-501-1123B` only; reports from other builds are welcome.

What the apps give (iPhone 16 Pro Max, iOS 27.2.1, December 2026):

| App | Title, artist, album | Queue as a list | Play an entry |
| --- | --- | --- | --- |
| Apple Music: album or playlist | yes | yes | yes |
| Apple Music: autoplay or a station | yes | the list it came from, then previous / this / next | within that list; then one step |
| Spotify | yes | the songs heard (see below) | a song heard: by "previous" |
| foobar2000 | yes | the songs heard | a song heard: by "previous" |
| VLC | yes | the songs heard | a song heard: by "previous" |

- Apple Music sends the list a moment after an album begins; until then a track without a title is "Track 3".
- A track picked among those autoplay added turns the queue into a station, for which the phone sends no list and no
  position. It plays on in the order of the list it was picked from, so that list stays until its end; after that the
  list is "Previous track", the track that plays and "Next track".
- **The songs heard** (`np_history.h`): where the app tells iOS no queue (Spotify, YouTube Music, VLC: "0 of 0"), or the
  phone may not be asked for an entry (no `queue.on`), the list is the songs heard since CarPlay began, oldest first (at
  most 25), then the one that plays and "Next track". Going back to a song takes it off the list, as the app's own way back
  does; another app starts a new list. A push on a song heard presses "previous" until that title plays (one press at a
  time, about 1.3 s apart, at most the steps back plus two, never during a call or Siri); on "Next track" it skips.
  Nothing upcoming is known for these apps. Titles are not logged (`plugin.log`: `recent list: ...`).
- A queue may also come as ids without titles. The titles could only be had by reading all of the phone's music library,
  which is not done: the tracks that have played have their titles, the others their number.

## Settings and Cluster pages

Every setting works at once. Max FPS, screen mirroring and the steering wheel's side are only told to the phone when it
connects, so CarPlay reconnects by itself about 4 seconds after such a change (not during a call).

The settings stay as they are after a restart and after an update from a stick: the installer sets them from `CPLSET/`
only in a car that has none yet. To set them all from the stick again, put an empty file `settings-from-stick.on` into
`CPLSET/`.

When a message of the CIC's (Check Control, "Select gear") takes the screen from CarPlay, CarPlay comes back once the
message is gone. This reads HmiMain's window list, whose place is known only in `B1107-501-1123S`; other builds behave as
before.

**BMW Bluetooth: off in CarPlay** takes the iPhone off BMW's own Bluetooth when CarPlay starts, so that calls and Siri stay in
CarPlay. The iPhone asks for this itself at each start; the plugin passes it on to HmiMain the way its phone menu does. The
pairing stays, other phones stay connected, and nothing happens during a call. `B1107-501-1123S` only. "stays on"
(`/mnt/hbdebug/cpl/bmw-bt.keep`) leaves it connected.

## Turn arrows in the instrument cluster

With the switch `CPLSET/arrows.on` (an empty file) the instrument cluster shows the next turn of the phone's route: an
arrow, the distance and its unit, in the place where BMW's own navigation shows its arrow. The phone sends the route as
iAP2 route guidance; nothing is read from the picture. Tested with Apple Maps only, in one car (F11, CIC with
Professional navigation, HmiMain `B1107-501-1123B`, the standard instrument cluster, left-hand traffic).

![The arrows: one picture for each maneuver kind of the phone](docs/cluster-arrows.png)

The colour is the cluster's own (the same colour number as BMW's arrows); the orange of the picture is an example.

- The phone names each maneuver by a kind (0 to 53: left, keep right, off ramp, roundabout exit 3, ...). The kind
  decides the picture and its side. The angle the phone sends with it is used at roundabouts only, because it can point
  to the other side of the kind.
- BMW's navigation goes first: while its own guidance is on, nothing is drawn.
- The arrows are sent through HmiMain to the cluster's drawing terminal (MOST FBlock `0x82`), into the areas BMW's
  navigation made there.

The feature checks the car before it does anything, and stays off if a check fails. No version name is asked for:

1. The code of HmiMain that it calls or wraps (12 functions) must be the same bytes as in `B1107-501-1123B`, where it
   was read. Each address is first compared with the limits of HmiMain's code, so nothing outside of it is read.
2. BMW's navigation program must be the build this was read from, and must have made the cluster's areas: their numbers
   are read from it at each Connect. Without them nothing is drawn.
3. The channel to the cluster must be connected.

`plugin.log` says what was found (`cluster arrows ready`, `cluster arrows: areas from this cluster`, `cluster arrows:
off, ...`). In practice the checks hold in `B1107-501-1123B` and in a build with the same code at the same places;
reports and logs from other builds and other instrument clusters are welcome. With `CPLSET/arrows-test.on` every picture shows
for 5 seconds after the first Connect, numbered in the distance's place, and then the countdown bar runs from full to
empty: a demo without a route, only while the car stands.

The Cluster page switches the street name, the lanes and the countdown bar. The bar is the cluster's own (BMW's
`Bargraph` area, function 0x227): full at half a mile in town or a mile at speed, empty at the turn.

## CIC messages over CarPlay

An empty file `popups.on` in `CPLSET/` on the stick lets the CIC's own popups (Check Control messages, "Ignition
switched on!", an incoming call) show over CarPlay. It is a switch like `mirror.on`: the installer copies it to
`/mnt/hbdebug/cpl/` and removes it from there when the stick no longer has it. Off by default. While it is on and a
CarPlay session is on screen:

- HmiMain's menu layer stays shown above the CarPlay picture, so its popups draw over it.
- Page 410 is put in the stock TerminalUI's whole-screen mode (`TERMINALUI_FULLSCREEN`, RHMI property 13 of the
  terminalUI component), so HmiMain draws no left column, title, status bar or split-screen tab around it.
- In that mode the stock TerminalUI background (`CPeerL6ToolTUIBackground`) would draw two side panels over CarPlay.
  The plugin hooks that class's vtable in HmiMain's writable data (no code is patched) so that it neither loads nor
  paints them. HmiMain calls these methods through the class's second base, so both parts of the vtable group are
  hooked; before writing, the plugin checks every entry and the thunks' targets, and leaves everything as it is if
  one does not match. Tried in a car on B1107-501-1121A; the layout is the same in B1107-501-1123C, B1107-501-1123S,
  B1203-490-1135A and B1203-490-1215A.
- MENU then reaches the page too and does what `buttons.txt` says (default `home`); `option` (`cic_home`) leaves.

Known: the picture may flicker once just after it appears. Off, none of this runs and nothing of HmiMain is hooked.

## Languages

The CarPlay page follows the language set on the CIC: the button labels, the settings line under them and the status
line are shown in English, German, French, Italian, Spanish, Dutch, Portuguese, Polish or Russian (any other language: English).
CPPlugin.so reads the CIC's RHMI data model `mmi.language` the same way it reads `vehicle.location`, so no HmiMain
addresses are involved and every supported build gets it; a language change shows up while the page is open. Texts go
to the CIC as UTF-16, so accents and Polish letters come out right.

The English texts are in `src/cic/cpl_messages.h`, their translations in `src/cic/cpl_i18n.h`. CPPlugin.so (NOR flash)
holds only the button labels and the settings words; every other text is translated by libcicplay.so, so a status
shown before libcicplay.so is loaded (for example "Corrupt Install") stays English. `plugin.log` is always English and
records the CIC's language number (`mmi.language=`).

## Android Auto on the same CIC

CarPlay and Android Auto (`../aa/`, installed by its own stick) can be used one after the other without a CIC reboot.
Only CarPlay does anything for this; Android Auto is used as it is. Each plugin links its own patched DSP image over
the car's `dvd_dm642.bin` (a link in RAM, `dspload on`), and both hook the same steering-wheel keys.

- **DSP image.** CarPlay's `dspload on` removes Android Auto's link before it links its own image (the DSP is then
  rebooted, as in the first session of a boot). When Android Auto is installed (`/mnt/hbdebug/aap/dvd_dm642_aa.bin`
  exists), every CarPlay session removes its own link when it ends (`dspload release`, no DSP reboot), because
  Android Auto's `dspload on` links only over the stock image. So with both installed, each CarPlay session starts
  with a DSP reboot; with CarPlay alone the link stays for the whole boot, as before.
- **Steering-wheel keys.** CarPlay hooks its keys when a session starts and gives them back when it ends; Android
  Auto hooks the skip keys and the voice key at its first Connect of a boot and keeps them. A CarPlay session that
  finds Android Auto's hook goes in front of it: what CarPlay does not take goes on to Android Auto's hook (which
  gives it to the CIC), and at the end of the session the key goes back to Android Auto's hook. For the voice key
  CarPlay needs the CIC's own handler, which it remembers in `/mnt/hbdebug/cpl/ptt_stock.bin`: CPPlugin.so reads it
  when it is loaded at boot (before Android Auto's autoconnect can hook the key) and any session that finds it free
  writes it too.
- **Video and the stop file.** CarPlay has its own ring `/cpl_live` and stop file `/dev/shmem/cpl.live.stop`; Android
  Auto's `/cicaa_live` is only looked at. CarPlay does not start its `cicaalive` or relink the DSP while Android Auto's
  `cicaalive` reads `/cicaa_live`.

Known limitations (Android Auto itself does not check for CarPlay):

- Do not start Android Auto while a CarPlay session runs (e.g. wireless CarPlay and an Android phone plugged in):
  Android Auto would find CarPlay's DSP link and the video route in use. End the CarPlay session first (Disconnect, or
  the phone gone).
- If Android Auto's first Connect of a boot falls inside a CarPlay session, Android Auto has no steering-wheel keys
  until the next CIC reboot (it tries to hook them only once).
- The voice key goes to Siri while Android Auto's hook is in the entry only if the CIC's handler is remembered
  (normally from the boot itself, see above; `plugin.log`: `voice key: HmiMain's handler remembered`). If it is not,
  the voice key starts BMW voice control during CarPlay in that boot. The skip keys do not need this.

## Troubleshooting

- **No call or Siri audio (voice connection refused):** Create an empty file named `nosvs.on` inside `CPLSET/` on the USB stick
  and reinstall.

## Turn-by-turn data

CarPlay's next maneuver (direction, distance, road) is decoded by `src/iap2/iap2_guidance.c`. For now it is only written
to the log (`guidance: ...`, without road names); nothing is sent to the HUD or the instrument cluster yet. Its tests run
on any PC: `cpl/tests/run.sh`.

Lanes (which ones to be in) are asked for only when switched on (Cluster page, or `lanes.on` in `CPLSET/`), because that changes what the CIC declares to
the phone. It takes effect at the next Connect.

With `cluster.on` in `CPLSET/` (and logs on) the plugin looks, from the first CarPlay picture on, whether the instrument
cluster's display can be reached, and writes it to `plugin.log` (`CLUSTER...`). It only reads: nothing is drawn or sent.
Only on HmiMain B1107-501-1123S; worked in a first car. What the lines mean: `CLUSTER_NOTES.md`.

TEST, not tried in a car: with `clusterdraw.on` as well, one arrow is drawn in the instrument cluster for 20 s while the car
stands still. This one does send to the cluster. Read `CLUSTER_NOTES.md` first; a normal stick must not carry it.

## Licence

GPL-3.0 (`LICENSE`), except `src/dsp/` (cicaalive, dspload and cplsplash, AAPlugin's code with our changes: PolyForm
Noncommercial 1.0.0, `src/dsp/LICENSE.md`). The third-party components are in `../NOTICE`.

## References

- [DiPlay](https://github.com/shihabal3amri/DiPlay) (GPL-3.0): CarPlay for BYD Android head units. The AirPlay
  pairing (`src/airplay/ap_pairing.c`, `ap_crypto.c`), the timing channel (`ap_ntp.c`), the audio streams
  (`ap_audio.c`), the receiver identity (`ap_identity.c`) and the local MFi authentication (`src/mfi/mfi_local.c`)
  follow its implementation.
