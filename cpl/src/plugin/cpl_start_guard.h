/* The start guard: CarPlay stays off when the CIC keeps failing to start with it, so that a crash at every start cannot
 * lock the owner out of the install menu. The shim (CPPlugin.cpp, sh_guard_off) writes CPL_START_RUN before CarPlay
 * hooks anything, and takes it away once HmiMain has run for CPL_START_OK_MS, when Connect is pressed, or when HmiMain
 * ends the plugin in order. Still there at the next start: that start failed.
 *  - Another HmiMain.core since (cpl_auto_mark.h): HmiMain crashed. CPL_START_CRASHES of these: off. Off =
 *    CPL_START_OFF exists; the installer removes it.
 *  - No new one: a hang, or only the CIC switched off early, as when it wakes for an opened door. These look the same.
 *    After CPL_START_CUTS of these, one start goes without CarPlay and the counts start anew: a CIC that hangs with
 *    CarPlay then has a start every now and then in which the install menu can be reached.
 * Both are counted since the last good start.
 * Not covered: a crash while HmiMain loads CPPlugin.so (before cpl_create), one later than CPL_START_OK_MS, and a crash
 * before the HDD is there (the counts are on it).
 * The file names and the layout are those of the loop guard in gozmanyoni/bmw-cic-androidauto-carplay (PR 9), so a CIC
 * that changes between the two keeps its state.
 * Included after cpl_auto_mark.h, with open, read, write, fsync, close, rename, unlink and access declared. */
#ifndef CPL_START_GUARD_H
#define CPL_START_GUARD_H

#define START_MARK_MAGIC 0x31475043u /* "CPG1" */
#define START_MARK_BYTES 24
struct start_mark { unsigned magic, crashes, cut, core[3]; };
typedef char start_mark_must_be_24_bytes[sizeof(start_mark) == START_MARK_BYTES ? 1 : -1];

/* CarPlay may start, stays off for this start only, or stays off until it is installed again. */
enum { START_GO, START_SKIP, START_STOP };

/* The rule alone, no I/O. was: the mark found, of which `bytes` were read (-1: there was none). core: HmiMain.core now
 * (auto_core_id). now: this start's mark. */
static int start_judge(const start_mark* was, int bytes, const unsigned* core, start_mark* now) {
    now->magic = START_MARK_MAGIC; now->crashes = 0; now->cut = 0;
    now->core[0] = core[0]; now->core[1] = core[1]; now->core[2] = core[2];
    if (bytes < 0) return START_GO;   /* the last start was good, or left out */
    if (bytes != START_MARK_BYTES || was->magic != START_MARK_MAGIC) { now->cut = 1; return START_GO; }   /* unreadable: one failed start, never off for it */
    now->crashes = was->crashes; now->cut = was->cut;
    if (core[2] != 0 && (core[0] != was->core[0] || core[1] != was->core[1] || core[2] != was->core[2])) now->crashes += 1;
    else now->cut += 1;
    if (now->crashes >= CPL_START_CRASHES) return START_STOP;
    return now->cut >= CPL_START_CUTS ? START_SKIP : START_GO;
}

/* Judges the last start and marks this one. START_GO, START_SKIP or START_STOP. If the HDD takes no file, or keeps the
 * old mark when a start is to be left out, CarPlay starts unguarded; a START_STOP that cannot be written is found again
 * at the next start, as the old mark stays. */
static int start_guard_begin(start_mark* now) {
    start_mark was;
    unsigned core[3];
    int bytes = -1;
    now->crashes = 0; now->cut = 0;
    if (access(CPL_START_OFF, 0) == 0) return START_STOP;
    auto_core_id(core);
    int f = open(CPL_START_RUN, 0 /* O_RDONLY */);
    if (f >= 0) {
        bytes = read(f, &was, START_MARK_BYTES);
        close(f);
        if (bytes < 0) bytes = 0;
    }
    int go = start_judge(&was, bytes, core, now);
    if (go == START_SKIP) return unlink(CPL_START_RUN) == 0 ? START_SKIP : START_GO;   /* no mark: the next start is a first one */
    /* On the HDD before anything of CarPlay runs. By way of a new file, so a power cut keeps the old counts. */
    f = open(go == START_GO ? CPL_START_RUN_NEW : CPL_START_OFF, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (f < 0) return go;
    int ok = 0;
    if (write(f, now, START_MARK_BYTES) == START_MARK_BYTES && fsync(f) == 0) ok = 1;
    close(f);
    if (go == START_STOP) return START_STOP;
    if (ok == 0 || rename(CPL_START_RUN_NEW, CPL_START_RUN) != 0) unlink(CPL_START_RUN_NEW);
    return START_GO;
}
#endif
