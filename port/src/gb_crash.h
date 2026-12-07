/* gb_crash.h - the crash report (gb_crash.c). */
#ifndef GB_CRASH_H
#define GB_CRASH_H

/* main.c, once, on the game's main thread, after the log is open and before
 * anything else can fault. */
void gb_crash_arm(void);

/* gb_d3d11.c, after every picture, with Present's result (0 when it was not
 * shown): ends the program with a report when the graphics device is lost.
 * `executor` is 1 on the thread that draws the game's pictures. */
struct ID3D11Device;
void gb_crash_frame(long hr, struct ID3D11Device *device, int executor);

/* A thread's name in reports: called once, on that thread. */
#define GB_THREAD_WINDOW 1
void gb_crash_name_thread(int which);

/* Write a report for a fault that raised no exception and end the program
 * with `code`. `what` is a short name for it in lower case, such as
 * "program abort". Any thread; never returns. */
void gb_crash_report_now(unsigned long code, const char *what);

#endif
