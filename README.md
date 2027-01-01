# bmw-cic-mmi: Android Auto and CarPlay for the BMW CIC head unit

Two plugins for the BMW CIC HIGH head unit, each installed by its own USB stick or both from one stick with an
on-screen menu, and the libraries they share.
Each plugin's README says how to build it.

> [!IMPORTANT]
> **Before opening an issue, read the [FAQ](FAQ.md).**

| Path                                  | What                                                    |
| ------------------------------------- | ------------------------------------------------------- |
| [`aa/`](aa/README.md)                 | AAPlugin: Android Auto                                  |
| [`cpl/`](cpl/README.md)               | CPPlugin: Apple CarPlay                                 |
| [`com/c64avc/`](com/c64avc/README.md) | H.264 High-profile decoder blob for the CIC's DM642 DSP |
| `com/wireless/realtek/`               | Realtek's RTL8821CU Wi-Fi and Bluetooth firmware        |
| [`com/instmenu/`](com/instmenu/README.md) | One stick for both plugins, chosen with the iDrive knob |

Clone with `--recurse-submodules` (or run `git submodule update --init --recursive` after a plain clone).

## Installing CarPlay

1. Check that you have a [CIC HIGH](FAQ.md#which-head-units-work), then code it as [below](#required-cic-coding).
2. Unzip the newest [release](https://github.com/wdijahah/bmw-cic-mmi/releases) to the root of a FAT32 stick (partitioned as
   MBR), not into a folder.
3. Put the `MFI/` folder with the two [MFi files](FAQ.md#where-do-i-get-the-carplay-mfi-files) next to `CPLSET/`.
4. Wait until the CIC has fully started, then plug the stick into the **glovebox** port.
5. Choose **Install CarPlay** with the iDrive knob. The CIC restarts once. Then take the stick out.
6. Open **CD/Multimedia > Apple CarPlay**. Wired: plug the iPhone into the glovebox port, unlock it and tap Trust.
   If nothing happens, press **Connect**. Wireless: plug the [dongle](FAQ.md#which-wi-fi-adapter-do-i-need-for-wireless)
   into that port, choose **Phones > Add a phone** and follow the steps on the screen.

If something goes wrong, look up [the message on the CarPlay page](FAQ.md#what-does-the-message-on-the-carplay-page-mean).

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
microphone, see the [FAQ](FAQ.md#why-is-there-no-microphone-in-siri-or-calls).

Licences are per directory: `aa/LICENSE.md`, `cpl/LICENSE`, `com/c64avc/LICENSE`, `com/instmenu/LICENSE.md`,
`com/wireless/realtek/LICENCE.rtlwifi-firmware.txt`; `NOTICE` lists the third-party components.
