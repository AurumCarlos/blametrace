/* diff.h - compare the behaviour recorded in two JSON Lines traces:
 * events are reduced to a normalized key (signature + outcome), and the
 * keys present in only one trace are reported, with the blame of the
 * added ones taken from the second trace. */
#ifndef BT_DIFF_H
#define BT_DIFF_H

#include <stdbool.h>

#include "json.h"
#include "normalize.h"

/* Key of an event record: normalized signature, " = ", then "ok", the
 * errno name, or "?" (no exit seen). With ignore_result, the signature
 * only. NULL if the record has no signature. */
char *bt_diff_key(const jv *event, const bt_normalizer *n, bool ignore_result);

/* `blametrace diff [options] A.jsonl B.jsonl`; exit 0 (same behaviour),
 * 1 (differences) or 2 (error). */
int bt_cmd_diff(int argc, char **argv);

#endif
