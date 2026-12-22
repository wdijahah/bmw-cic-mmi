/*
 * "BMW Status": the car's last known values as a small page, http://192.168.50.1/ (cp_logpage.c serves it), while
 * wireless CarPlay runs. Made for a phone shortcut that fetches and keeps it when the car is left, so no script and
 * nothing from outside in it. A value the car has not told is shown as a dash, never guessed.
 *
 * The setters are called from the HMI thread; the last value stays until a new one comes.
 */
#ifndef CP_CARSTATUS_H
#define CP_CARSTATUS_H

#include <stddef.h>
#include <time.h>

#include "cic/cpl_paths.h"          /* enum cp_car_value */

#define CP_CARSTATUS_MAX 6144        /* the page always fits */

/* v < 0: not known. Out of any sensible range counts as not known too. */
void cp_carstatus_set(enum cp_car_value what, int v);
/* In CIC units: signed 32 bits, 2^32 = 360 degrees. */
void cp_carstatus_location(int lat, int lon);
/* The page, NUL-terminated. Returns its length. */
size_t cp_carstatus_page(char *out, size_t cap, const struct tm *now);

#endif
