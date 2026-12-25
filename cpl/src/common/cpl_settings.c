#include "cpl_settings.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../cic/cpl_paths.h"

#define SET_FILE "settings.txt"
#define TEXT_MAX 4096   /* a longer settings.txt is not ours: damaged */

static const char *const kDark[] = {"never", "lights", "night", "always"};
/* The keys: a value between two steps is rounded down; words: the file has kDark's words, not numbers. old: the file it
 * had before settings.txt. */
static const struct { const char *key, *old; int def, min, max, step; const char *const *words; } kDefs[CPL_SET_KEYS] = {
    {"fps", "maxfps.txt", CPL_FPS, 5, 60, 1, NULL},
    {"drive", "drive.txt", 0, 0, 1, 1, NULL},
    {"offdelay_s", "offdelay.txt", CPL_OFF_DELAY_DEFAULT_S, 0, CPL_OFF_DELAY_MAX_S, 5, NULL},
    {"popups", "popups.on", 0, 0, 1, 1, NULL},
    {"dark", "dark.txt", 0, 0, 3, 1, kDark},
};
#define NAME_KEY "name"
#define NAME_OLD "name.txt"

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;   /* all below */
static const char *g_dir = CPL_DIR;
static char g_text[TEXT_MAX], g_new[TEXT_MAX], g_back[TEXT_MAX];

/* ---------------- the text ---------------- */

static int blank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

/* The first "key=" line at or after text: its start, *v and *n its value without the blanks around it, *next the line
 * after it; NULL if there is none. */
static const char *find(const char *text, const char *key, const char **v, size_t *n, const char **next)
{
    size_t klen = strlen(key);
    const char *line, *e;
    for (line = text; *line; line = *next) {
        const char *p = line;
        e = line + strcspn(line, "\n");
        *next = *e ? e + 1 : e;
        while (blank(*p))
            p++;
        if (strncmp(p, key, klen) != 0)
            continue;
        p += klen;
        while (blank(*p))
            p++;
        if (*p++ != '=')
            continue;
        while (p < e && blank(*p))
            p++;
        while (e > p && blank(e[-1]))
            e--;
        *v = p;
        *n = (size_t)(e - p);
        return line;
    }
    return NULL;
}

/* The value in n characters as the key can have it, else -1. */
static int check(int key, const char *s, size_t n)
{
    int v = 0;
    size_t i;
    if (kDefs[key].words) {
        for (v = kDefs[key].min; v <= kDefs[key].max; v++)
            if (strlen(kDefs[key].words[v]) == n && memcmp(kDefs[key].words[v], s, n) == 0)
                return v;
        return -1;
    }
    if (n < 1 || n > 4)
        return -1;
    for (i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v < kDefs[key].min || v > kDefs[key].max ? -1 : v - v % kDefs[key].step;
}

static int value_of(const char *text, int key)
{
    const char *v, *next;
    size_t n;
    int r = find(text, kDefs[key].key, &v, &n, &next) ? check(key, v, n) : -1;
    return r < 0 ? kDefs[key].def : r;
}

static void name_of(const char *text, char out[CPL_NAME_MAX])
{
    const char *v, *next;
    size_t n, i;
    int ok = find(text, NAME_KEY, &v, &n, &next) && n > 0 && n < CPL_NAME_MAX;
    for (i = 0; ok && i < n; i++)
        ok = v[i] >= 0x20 && v[i] <= 0x7e;
    snprintf(out, CPL_NAME_MAX, "%.*s", ok ? (int)n : CPL_NAME_MAX, ok ? v : CPL_NAME);
}

/* g_new = g_text with "key=value" in the place of its first line of that key (further ones go), or at its end; value NULL:
 * without that key. Everything else as it was. 0, or -1 if it gets too long. */
static int put(const char *key, const char *value)
{
    const char *at = g_text, *line, *v, *next = NULL;
    size_t o = 0, n;
    do {
        line = find(at, key, &v, &n, &next);
        n = line ? (size_t)(line - at) : strlen(at);
        if (o + n + 1 + (value ? strlen(key) + strlen(value) + 3 : 0) >= sizeof(g_new))
            return -1;
        memcpy(g_new + o, at, n);
        o += n;
        if (value) {
            if (o && g_new[o - 1] != '\n')
                g_new[o++] = '\n';
            o += (size_t)snprintf(g_new + o, sizeof(g_new) - o, "%s=%s\n", key, value);
            value = NULL;
        }
        at = next;
    } while (line);
    g_new[o] = 0;
    return 0;
}

/* The same with a value the key can have; anything else: without the key. */
static int put_int(int key, int value)
{
    char num[12];
    if (value < kDefs[key].min || value > kDefs[key].max)
        return put(kDefs[key].key, NULL);
    snprintf(num, sizeof(num), "%d", value);
    return put(kDefs[key].key, kDefs[key].words ? kDefs[key].words[value] : num);
}

/* ---------------- the files ---------------- */

static void path_of(char *out, size_t cap, const char *file, const char *end)
{
    snprintf(out, cap, "%s/%s%s", g_dir, file, end);
}

/* The file's text: its length, -1 not there, -2 not readable, -3 a NUL in it or cap - 1 bytes and more (out: its start). */
static int read_text(const char *file, char *out, size_t cap)
{
    char path[160];
    size_t n = 0;
    ssize_t r;
    int fd;
    out[0] = 0;
    path_of(path, sizeof(path), file, "");
    if ((fd = open(path, O_RDONLY)) < 0)
        return errno == ENOENT ? -1 : -2;
    while (n < cap - 1 && (r = read(fd, out + n, cap - 1 - n)) != 0) {
        if (r < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            out[0] = 0;
            return -2;
        }
        n += (size_t)r;
    }
    close(fd);
    out[n] = 0;
    return n < cap - 1 && strlen(out) == n ? (int)n : -3;
}

/* g_new becomes settings.txt and g_text. Beside the old one first: a power cut leaves one or the other. 0 once it has been
 * read back. */
static int save(void)
{
    char tmp[160], path[160];
    size_t len = strlen(g_new), n = 0;
    int fd, ok = 1;
    path_of(tmp, sizeof(tmp), SET_FILE, ".new");
    path_of(path, sizeof(path), SET_FILE, "");
    if ((fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0)
        return -1;
    while (ok && n < len) {
        ssize_t w = write(fd, g_new + n, len - n);
        if (w > 0)
            n += (size_t)w;
        else if (w == 0 || errno != EINTR)
            ok = 0;
    }
    ok = ok && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    if (read_text(SET_FILE, g_back, sizeof(g_back)) != (int)len || strcmp(g_back, g_new) != 0)
        return -1;
    memcpy(g_text, g_new, len + 1);
    return 0;
}

/* The value in an old file's text, read as the versions that used the file did; -1: none it can have, so the default. */
static int old_value(int key, const char *s)
{
    size_t n;
    int v = -1;
    switch (key) {
    case CPL_SET_POPUPS:                /* the file alone was on; the installer writes "off" to take the choice back */
        return strncmp(s, "off", 3) != 0;
    case CPL_SET_FPS:
    case CPL_SET_DRIVE:
        return sscanf(s, "%d", &v) == 1 ? v : -1;
    case CPL_SET_DARK:
        return check(key, s, strcspn(s, " \r\n"));
    default:
        while (blank(*s))
            s++;
        for (n = strlen(s); n > 0 && (blank(s[n - 1]) || s[n - 1] == '\n'); n--) {}
        return check(key, s, n);
    }
}

/* g_text as the disk has it, with the choices the old files on the CIC bring. *left: a bit for each key whose old file is
 * still there. 0, or -1: settings.txt could not be read, and must not be written over. */
static int load(unsigned *left)
{
    char text[160], path[160], name[CPL_NAME_MAX];
    unsigned seen = 0;
    int changed = 0, i, rc = read_text(SET_FILE, g_text, sizeof(g_text));
    *left = 0;
    if (rc == -3)
        g_text[0] = 0;                  /* damaged: nothing of it counts, and the next change replaces it */
    if (rc == -2)
        return -1;
    for (i = 0; i <= CPL_SET_KEYS; i++) {               /* CPL_SET_KEYS: the name */
        const char *file = i < CPL_SET_KEYS ? kDefs[i].old : NAME_OLD;
        int n = read_text(file, text, sizeof(text));
        if (n == -1)
            continue;
        *left |= 1u << i;
        if (n == -2)
            continue;
        path_of(path, sizeof(path), file, "");
        if ((i < CPL_SET_KEYS ? put_int(i, old_value(i, text))
                              : put(NAME_KEY, cpl_name_read(path, "", name, sizeof(name)) ? name : NULL)) != 0)
            continue;
        seen |= 1u << i;
        if (strcmp(g_new, g_text) != 0) {
            strcpy(g_text, g_new);
            changed = 1;
        }
    }
    if (changed) {
        strcpy(g_new, g_text);
        if (save() != 0)
            return 0;                   /* the old files stay and count: tried again at the next read */
    }
    for (i = 0; i <= CPL_SET_KEYS; i++) {
        if (!(seen & 1u << i))
            continue;
        path_of(path, sizeof(path), i < CPL_SET_KEYS ? kDefs[i].old : NAME_OLD, "");
        if (unlink(path) == 0 || errno == ENOENT)
            *left &= ~(1u << i);
    }
    return 0;
}

/* ---------------- for the others ---------------- */

int cpl_settings_get(int key)
{
    unsigned left;
    int v;
    pthread_mutex_lock(&g_mx);
    (void)load(&left);
    v = value_of(g_text, key);
    pthread_mutex_unlock(&g_mx);
    return v;
}

int cpl_settings_set(int key, int value)
{
    unsigned left;
    int rc = -1;
    if (value < kDefs[key].min || value > kDefs[key].max)
        return -1;
    pthread_mutex_lock(&g_mx);
    if (load(&left) == 0 && !(left & 1u << key) && put_int(key, value) == 0)   /* an old file left would win over it */
        rc = save();
    pthread_mutex_unlock(&g_mx);
    return rc;
}

void cpl_settings_name(char out[CPL_NAME_MAX])
{
    unsigned left;
    pthread_mutex_lock(&g_mx);
    (void)load(&left);
    name_of(g_text, out);
    pthread_mutex_unlock(&g_mx);
}

void cpl_settings_dir(const char *dir)
{
    pthread_mutex_lock(&g_mx);
    g_dir = dir;
    pthread_mutex_unlock(&g_mx);
}
