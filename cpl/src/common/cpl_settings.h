/* What the user chose, in one file: /mnt/hbdebug/cpl/settings.txt, "key=value" lines. Read from the disk each time, from
 * any thread. A key that is missing, or whose value is not one it can have, has its default. A line that is not one of
 * these keys stays where it is, so an older version keeps what a newer one wrote.
 *
 * Each setting used to be a file of its own (maxfps.txt, drive.txt, offdelay.txt, popups.on, dark.txt, name.txt). The
 * stick (CPLSET/, cpl_install.sh) and the install menu still set them that way: such a file on the CIC is a new choice, which
 * wins over settings.txt. The next read puts it into settings.txt, and deletes it only once settings.txt has been read
 * back from the disk with it.
 *
 * A new number setting is a line in the enum and in kDefs (cpl_settings.c). */
#ifndef CPL_SETTINGS_H
#define CPL_SETTINGS_H

#include "cpl_name.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CPL_SET_FPS,       /* fps: maxFPS offered to the phone */
    CPL_SET_DRIVE,     /* drive: the driver sits 0 left, 1 right (/info's rightHandDrive: iOS puts the dock on his side) */
    CPL_SET_OFF_DELAY, /* offdelay_s: from the car switched off to CarPlay's disconnect */
    CPL_SET_POPUPS,    /* popups: 1 the CIC's own popups show over CarPlay ("popups.on" in the code and the logs): the HMI
                          menu layer (cid 256) stays in the show list, above L1, instead of alpha 0 and the list
                          {CPL_L1_CID_NONE}, and page 410 is put in TUI full screen (cpl_hmi.cpp, fs_request) */
    CPL_SET_DARK,      /* dark: never, lights, night, always (DARK_*, plugin/dark_mode.h) */
    CPL_SET_KEYS
};

int cpl_settings_get(int key);              /* CPL_SET_*: always a value the key can have */
int cpl_settings_set(int key, int value);   /* 0 on the disk; -1 not saved, the old value still counts */
void cpl_settings_name(char out[CPL_NAME_MAX]);   /* name: the car's name on the phone */

void cpl_settings_dir(const char *dir);     /* host tests: another folder than CPL_DIR */

#ifdef __cplusplus
}
#endif

#endif
