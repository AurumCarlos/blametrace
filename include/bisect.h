/* bisect.h - find the commit that introduced a behaviour: `git bisect run`
 * in a temporary worktree, with blametrace itself as the predicate (build,
 * trace, look for an event matching a regex). */
#ifndef BT_BISECT_H
#define BT_BISECT_H

/* Exit statuses of the predicate, as `git bisect run` understands them. */
enum {
    BT_STEP_ABSENT = 0,    /* good */
    BT_STEP_PRESENT = 1,   /* bad */
    BT_STEP_SKIP = 125,    /* the build failed: cannot test this commit */
    BT_STEP_ERROR = 128,   /* aborts the bisection */
};

/* `blametrace bisect --good REV --bad REV [--build CMD] --match ERE
 *  [options] -- program [args...]`. Exit 0 (first bad commit found),
 * 1 (no answer: wrong endpoints, only skipped commits left), 2 (usage),
 * 255 (internal error), 128+N (interrupted by signal N). */
int bt_cmd_bisect(int argc, char **argv);

/* Hidden `blametrace __bisect-step CONFIG`: the predicate run by git. */
int bt_cmd_bisect_step(int argc, char **argv);

#endif
