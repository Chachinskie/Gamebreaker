/* Save folder, backups, write guard, log file and fatal-error message
 * (gb_save.c). */
#ifndef GB_SAVE_H
#define GB_SAVE_H

void gb_log_init(void);                     /* main.c, once in the folder holding game_files */
const char *gb_log_path(void);              /* "" when the log goes nowhere known */
#define GB_LOG_OWN_FILE   0                 /* game.log, or no log at all */
#define GB_LOG_FILE_GIVEN 1                 /* a file, by whoever started the program */
#define GB_LOG_LIVE       2                 /* a pipe or a console */
int gb_log_redirected(void);                /* where stderr went: one of the three */

void gb_save_init(void);                    /* main.c, before xbox_path_init */
const char *gb_save_root(void);             /* the folder holding UDATA */
int gb_save_backup_tagged(const char *why); /* backups\<date time>_<why>\; 0 when there is no save */

void gb_save_write_begin(void);             /* the save writer's wrapper (recomp_manual.c) */
void gb_save_write_end(void);
int  gb_save_writing(void);                 /* 1 while the save writer runs */
void gb_save_wait_idle(unsigned long ms);   /* wait that long at most for it; takes no lock */
void gb_save_before_exit(const char *why);  /* a window is about to end the process */

void gb_fatal_report(const char *text);     /* the game's fatal error: log it, show the box */

#endif
