# bmw-cic-mmi: Android Auto and CarPlay for the BMW CIC head unit

Two plugins for the BMW CIC HIGH head unit, each installed by its own USB stick or both from one stick with an
on-screen menu, and the libraries they share.
Each plugin's README says how to build it.

The [releases](https://github.com/wdijahah/bmw-cic-mmi/releases) here carry CarPlay. Android Auto has its own stick, from
[bmw-cic-androidauto](https://github.com/josemalm32/bmw-cic-androidauto/releases).

> [!IMPORTANT]
> **Before opening an issue, read the [FAQ](FAQ.md).**

| Path                                  | What                                                    |
| ------------------------------------- | ------------------------------------------------------- |
| [`aa/`](aa/README.md)                 | AAPlugin: Android Auto (a copy of version 1.1.2)        |
| [`cpl/`](cpl/README.md)               | CPPlugin: Apple CarPlay                                 |
| [`com/c64avc/`](com/c64avc/README.md) | H.264 High-profile decoder blob for the CIC's DM642 DSP |
| [`com/wireless/realtek/`](com/wireless/realtek) | Realtek's RTL8821CU Wi-Fi and Bluetooth firmware        |
| [`com/instmenu/`](com/instmenu/README.md) | One stick for both plugins, chosen with the iDrive knob |

Clone with `--recurse-submodules` (or run `git submodule update --init --recursive` after a plain clone).

## Required CIC coding

Code the CIC, then the Combox or MULF2 if the car has one (e.g. with NCS Expert on E-series or E-Sys on F-series), and
restart the CIC:

| Component             | Field           | Set to                                                                 |
| --------------------- | --------------- | ---------------------------------------------------------------------- |
| CIC (`CIC`/`HU_CIC`)  | `REMOTE_HMI`    | `aktiv`                                                                |
| CIC                   | `SVS`           | `aktiv`                                                                |
| CIC                   | `MIC_OVER_MOST` | `aktiv` (`nicht_aktiv` if the microphone is wired directly to the CIC) |
| Combox                | `BT_EIN_AUS`    | `aktiv`                                                                |
| MULF2 High, no TCU    | `MIC_SOURCE`    | `mic_from_wire` (not confirmed on a car yet)                           |
| MULF2 High with a TCU | `MIC_SOURCE`    | `mic_from_most_or_no_mic` (not confirmed on a car yet)                 |
| MULF2 basic           | nothing to code |                                                                        |
| TCU                   | nothing to code |                                                                        |

Without `REMOTE_HMI` the plugins do not appear in Multimedia. The other fields are for voice/call audio and the
microphone: [Troubleshoot CarPlay](cpl/README.md#troubleshooting).

Licences are per directory: [`aa/`](aa/LICENSE.md), [`cpl/`](cpl/LICENSE) except [`cpl/src/dsp/`](cpl/src/dsp/LICENSE.md),
[`com/c64avc/`](com/c64avc/LICENSE), [`com/instmenu/`](com/instmenu/LICENSE.md) and
[`com/wireless/realtek/`](com/wireless/realtek/LICENCE.rtlwifi-firmware.txt). [`NOTICE`](NOTICE) lists the third-party
components.
