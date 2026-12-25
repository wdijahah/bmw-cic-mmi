"""Compile the settings store (src/common/cpl_settings.c) and run it on a folder of the host."""
from pathlib import Path
import subprocess
import tempfile

src = Path(__file__).resolve().parents[1] / "src"
code = r"""
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "cpl_settings.h"
static char dir[200];
static const char *at(const char *f) { static char p[300]; snprintf(p, sizeof p, "%s/%s", dir, f); return p; }
static void put(const char *f, const char *s) { FILE *h = fopen(at(f), "w"); assert(h); fputs(s, h); fclose(h); }
static int there(const char *f) { return access(at(f), F_OK) == 0; }
static int is(const char *s) {
    char b[8192]; FILE *h = fopen(at("settings.txt"), "r"); size_t n;
    if (!h) return 0;
    n = fread(b, 1, sizeof b - 1, h); b[n] = 0; fclose(h);
    if (strcmp(b, s)) printf("settings.txt: <%s>\n        want: <%s>\n", b, s);
    return !strcmp(b, s);
}
static void fresh(const char *root, const char *name) {
    snprintf(dir, sizeof dir, "%s/%s", root, name); assert(mkdir(dir, 0755) == 0); cpl_settings_dir(dir);
}
static int named(const char *s) { char n[CPL_NAME_MAX]; cpl_settings_name(n); return !strcmp(n, s); }
#define GET(k) cpl_settings_get(CPL_SET_##k)
#define SET(k, v) cpl_settings_set(CPL_SET_##k, v)
static void defaults(void) {
    assert(GET(FPS) == 10 && GET(DRIVE) == 0 && GET(OFF_DELAY) == 5 && GET(POPUPS) == 0 && GET(DARK) == 0 && named("BMW CIC"));
}
/* what an old file's text gives: the value now, the file gone, and the same value at the next read */
static int old(const char *file, const char *text, int key) {
    int v; unlink(at("settings.txt")); put(file, text); v = cpl_settings_get(key);
    assert(!there(file) && cpl_settings_get(key) == v); return v;
}
int main(int argc, char **argv) {
    const char *root = argv[1]; int i; (void)argc;

    fresh(root, "empty"); defaults(); assert(!there("settings.txt"));

    /* unknown lines stay, in their places; a key's second line goes */
    fresh(root, "parse");
    put("settings.txt", "# note\r\n fps = 30 \r\ndrive=1\ndrive_x=0\nfuture=a b\nname= My Car \ndark=night\nfps=12");
    assert(GET(FPS) == 30 && GET(DRIVE) == 1 && GET(DARK) == 2 && GET(OFF_DELAY) == 5 && named("My Car"));
    assert(SET(FPS, 25) == 0 && SET(DARK, 3) == 0 && SET(POPUPS, 1) == 0);
    assert(is("# note\r\nfps=25\ndrive=1\ndrive_x=0\nfuture=a b\nname= My Car \ndark=always\npopups=1\n"));
    assert(SET(DRIVE, 2) != 0 && SET(FPS, 4) != 0 && SET(DARK, 4) != 0 && GET(DRIVE) == 1 && GET(POPUPS) == 1);

    /* a value it cannot have: the default; between two steps: rounded down */
    fresh(root, "bad");
    put("settings.txt", "fps=4\ndrive=2\noffdelay_s=35\npopups=\ndark=off\nname=\x01\n"); defaults();
    put("settings.txt", "fps=61\ndrive=1x\noffdelay_s=-5\npopups=99999\ndark=\nname\n"); defaults();
    put("settings.txt", "offdelay_s=14\n"); assert(GET(OFF_DELAY) == 10);

    /* the old files: taken over, then gone; a file on the CIC is newer than settings.txt (a stick, the install menu) */
    fresh(root, "old");
    put("maxfps.txt", "25\n"); put("drive.txt", "1\n"); put("offdelay.txt", "20\r\n"); put("popups.on", ""); put("dark.txt", "lights\n");
    put("name.txt", "My BMW\r\n"); put("settings.txt", "drive=0\n"); put("buttons.txt", "x"); put("logs.on", "");
    assert(GET(FPS) == 25);
    assert(is("drive=1\nfps=25\noffdelay_s=20\npopups=1\ndark=lights\nname=My BMW\n"));
    { static const char *f[] = {"maxfps.txt", "drive.txt", "offdelay.txt", "popups.on", "dark.txt", "name.txt", "settings.txt.new"};
      for (i = 0; i < 7; i++) assert(!there(f[i])); }
    assert(there("buttons.txt") && there("logs.on"));
    /* the choice taken back (cpl_install.sh): the default */
    put("maxfps.txt", "\n"); put("popups.on", "off\n"); assert(GET(FPS) == 10 && GET(POPUPS) == 0);
    assert(is("drive=1\noffdelay_s=20\npopups=0\ndark=lights\nname=My BMW\n"));

    /* each old file read as the version before did */
    fresh(root, "as");
    assert(old("maxfps.txt", " 30 fps\n", CPL_SET_FPS) == 30 && old("maxfps.txt", "4\n", CPL_SET_FPS) == 10 && old("maxfps.txt", "60", CPL_SET_FPS) == 60);
    assert(old("maxfps.txt", "61", CPL_SET_FPS) == 10 && old("maxfps.txt", "fast", CPL_SET_FPS) == 10 && old("maxfps.txt", "", CPL_SET_FPS) == 10);
    assert(old("drive.txt", "1 RHD", CPL_SET_DRIVE) == 1 && old("drive.txt", "2", CPL_SET_DRIVE) == 0 && old("drive.txt", "-1", CPL_SET_DRIVE) == 0);
    assert(old("offdelay.txt", " 14 \r\n", CPL_SET_OFF_DELAY) == 10 && old("offdelay.txt", "0", CPL_SET_OFF_DELAY) == 0);
    assert(old("offdelay.txt", "31", CPL_SET_OFF_DELAY) == 5 && old("offdelay.txt", "5 s", CPL_SET_OFF_DELAY) == 5);
    assert(old("popups.on", "1\n", CPL_SET_POPUPS) == 1 && old("popups.on", "0", CPL_SET_POPUPS) == 1);
    assert(old("dark.txt", "night\r\n", CPL_SET_DARK) == 2 && old("dark.txt", "always x", CPL_SET_DARK) == 3 && old("dark.txt", "nightly", CPL_SET_DARK) == 0);
    unlink(at("settings.txt")); put("name.txt", "  E90 \nsecond line\n"); assert(named("E90"));
    put("name.txt", "\xc3\xa4\n"); assert(named("BMW CIC"));

    /* the hard disk comes later */
    snprintf(dir, sizeof dir, "%s/late", root); cpl_settings_dir(dir);
    defaults(); assert(SET(DRIVE, 1) != 0);
    assert(mkdir(dir, 0755) == 0); put("drive.txt", "1"); assert(GET(DRIVE) == 1 && !there("drive.txt"));

    /* not saved: the old files still count and stay, and nothing is written over */
    fresh(root, "full"); put("maxfps.txt", "15"); put("settings.txt", "drive=1\n"); assert(mkdir(at("settings.txt.new"), 0755) == 0);
    assert(GET(FPS) == 15 && there("maxfps.txt") && is("drive=1\n"));
    assert(SET(DRIVE, 0) != 0 && GET(DRIVE) == 1 && SET(FPS, 20) != 0 && GET(FPS) == 15);
    assert(rmdir(at("settings.txt.new")) == 0 && GET(FPS) == 15 && !there("maxfps.txt") && is("drive=1\nfps=15\n"));
    /* saved, but the old file cannot be deleted: it would win over a change, so none is taken */
    fresh(root, "ro"); put("maxfps.txt", "15"); put("settings.txt", "fps=15\n"); assert(chmod(dir, 0555) == 0);
    if (access(dir, W_OK) != 0) assert(SET(FPS, 20) != 0 && GET(FPS) == 15);
    assert(chmod(dir, 0755) == 0);

    /* a power cut while settings.txt is written: half a settings.txt.new beside the old one, which counts */
    fresh(root, "cut"); put("settings.txt", "drive=1\n"); put("settings.txt.new", "drive=0\nfp"); put("maxfps.txt", "25");
    assert(GET(DRIVE) == 1 && GET(FPS) == 25 && is("drive=1\nfps=25\n") && !there("settings.txt.new"));
    /* and one between settings.txt written and the old files deleted: taken over again, the same */
    put("maxfps.txt", "25"); assert(GET(FPS) == 25 && is("drive=1\nfps=25\n") && !there("maxfps.txt"));

    /* damaged (NUL bytes, or longer than ours): the defaults, old files still taken, the next change replaces it */
    fresh(root, "damaged");
    { FILE *h = fopen(at("settings.txt"), "w"); fwrite("drive=1\n\0\0\n", 1, 11, h); fclose(h); }
    defaults(); assert(SET(OFF_DELAY, 10) == 0 && is("offdelay_s=10\n"));
    { FILE *h = fopen(at("settings.txt"), "w"); fputs("drive=1\n", h); for (i = 0; i < 6000; i++) fputc('#', h); fclose(h); }
    put("name.txt", "E90"); assert(named("E90") && GET(DRIVE) == 0 && is("name=E90\n"));
    /* never written so long that it would be damaged */
    { FILE *h = fopen(at("settings.txt"), "w"); for (i = 0; i < 4080; i++) fputc('#', h); fputc('\n', h); fclose(h); }
    assert(SET(DRIVE, 1) == 0 && GET(DRIVE) == 1 && SET(POPUPS, 1) != 0 && GET(DRIVE) == 1);
    /* a real read error: not written over */
    fresh(root, "error"); assert(mkdir(at("settings.txt"), 0755) == 0);
    defaults(); assert(SET(DRIVE, 1) != 0);
    puts("ok"); return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    main = Path(tmp) / "main.c"
    main.write_text(code)
    exe = Path(tmp) / "test"
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-pthread",
                    f"-I{src / 'common'}", main, src / "common/cpl_settings.c", src / "common/cpl_name.c", "-o", exe],
                   check=True)
    root = Path(tmp) / "disk"
    root.mkdir()
    subprocess.run([exe, root], check=True)
