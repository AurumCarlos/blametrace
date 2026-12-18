/* diff.h - `blametrace diff`: command line and output. The comparison
 * itself is in behaviour.h. */
#ifndef BT_DIFF_H
#define BT_DIFF_H

/* `blametrace diff [options] A.jsonl B.jsonl`; exit 0 (same behaviour),
 * 1 (differences) or 2 (error). */
int bt_cmd_diff(int argc, char **argv);

#endif
