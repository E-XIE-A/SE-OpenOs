/* Shared by lab.c (the load and the counting) and lab_user.c (somebody at the screen). */
#ifndef SE_OPENOS_LAB_H
#define SE_OPENOS_LAB_H
#include "app.h"
#include "blk.h"
#include "file.h"
#include "fs.h"

extern bool proc_laboratory;                /* proc.c: may lab_work, lab_net and lab_rights be started? */
uint64_t lab_below(uint64_t n);             /* random, from the seed: 0 to n - 1 */
void lab_expect(bool ok, const char *what, long value);     /* prints LAB-FAIL and ends the run if not ok */

/* lab_user.c: opens, moves, resizes, types into and closes windows, as the screen thread would do for a real
 * keyboard and pointer. tame: never does anything that could change a file it did not make itself. */
void lab_user_act(bool wild);
void lab_user_close_all(void);              /* the way a user does it, and only then by force */
void lab_user_picture(void);                /* the screen shows exactly what drawing everything again gives */
void lab_user_trace(void);                  /* what it did last, for a failure */
extern unsigned long lab_user_acts, lab_user_opened;
#endif
