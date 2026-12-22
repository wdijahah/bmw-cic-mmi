#!/bin/ksh
# Flash (fs0) extractor stick for the BMW CIC HIGH (encoded as /fs/usb0/copie_scr.sh).
# Built by cpl/tools/build_fs0_stick.py (or cpl/tools/build.py as cic_cpl-fs0.zip).
#
#  - Read-only on the CIC; writes only to the USB stick and /tmp (RAM). No remount, no delete.
#  - CICVER.TXT: the version files' contents and the copied file sizes.
#  - CICVER/: L6Version.txt, hbdata.version, starter.cfg, HmiMain*.core (crash dumps in
#    /mnt/hbdebug/core), and fs0.img (raw copy of /dev/fs0). Extract HmiMain and dvd_dm642.bin
#    from fs0.img on a PC with cpl/tools/extract_fs0.py; do not share fs0.img itself (it holds
#    private vehicle/owner data).
#  - Reboots the CIC once when done (the sign the stick can be pulled), using dspload from
#    CICTOOLS/dspload (or /mnt/hbdebug/cpl/dspload if already installed). CICVER/DONE stops a
#    second run; delete CICVER/ on a PC for a fresh dump.
PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/bin:/mnt/EFS_RO/opt/bin:/mnt/EFS_RO/bin:/proc/boot
export PATH
USB=/fs/usb0
I="$USB/CICVER.TXT"
O="$USB/CICVER"
DONE="$O/DONE"
[ -f "$DONE" ] && exit 0
echo "CIC fs0 extractor stick (read-only)" > "$I" || exit 80
exec >> "$I" 2>&1
flush() { /bin/sync 2>/dev/null; sync 2>/dev/null; }
echo "STARTED"; flush
mkdir -p "$O"
echo "== /etc/L6Version.txt"; cat /etc/L6Version.txt; echo
echo "== /mnt/hbdata/.version"; cat /mnt/hbdata/.version; echo
echo "== memifs2 in starter.cfg"; grep -n memifs2 /etc/starter.cfg
cp /etc/L6Version.txt "$O/L6Version.txt"
cp /mnt/hbdata/.version "$O/hbdata.version"
cp /etc/starter.cfg "$O/starter.cfg"
for C in /mnt/hbdebug/core/HmiMain*.core; do
 [ -f "$C" ] && cp "$C" "$O/" && echo "CORE_COPIED $C"
done
flush
echo "== flash"; ls -l /dev/fs0*
cp /dev/fs0 "$O/fs0.img" && echo "FS0_COPIED" || echo "FS0_COPY_FAILED"
ls -l "$O"
echo "VER_DONE"
echo "done" > "$DONE"
flush
T=/tmp/fs0_dspload
REBOOT_BIN=
for H in "$USB/CICTOOLS/dspload" /mnt/hbdebug/cpl/dspload; do
 [ -f "$H" ] || continue
 if cp "$H" "$T" && chmod 755 "$T" && "$T" verify "$T" "$H"; then
  REBOOT_BIN="$T"
  echo "REBOOT_HELPER $H"
  break
 fi
 rm -f "$T"
done
if [ -z "$REBOOT_BIN" ]; then
 echo "NO_REBOOT_NO_HELPER (CICTOOLS/dspload missing)"
elif [ -f "$DONE" ]; then
 echo "REBOOTING"; flush
 "$REBOOT_BIN" sysreboot
 echo "NO_REBOOT_SYSREBOOT_FAILED rc=$?"
else
 echo "NO_REBOOT_NO_DONE_MARKER"
fi
rm -f "$T"
flush
exit 0
