/* blametrace - attribute a program's syscalls to the git commit that
 * introduced the code issuing them. */
#include <stdio.h>
#include <string.h>

#include "bisect.h"
#include "cli.h"
#include "common.h"
#include "diff.h"

int main(int argc, char **argv)
{
    bt_set_progname("blametrace");
    if (argc < 2) {
        bt_usage();
        return BT_EXIT_USAGE;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "run") == 0)
        return bt_cmd_run(argc - 1, argv + 1);
    if (strcmp(cmd, "diff") == 0)
        return bt_cmd_diff(argc - 1, argv + 1);
    if (strcmp(cmd, "bisect") == 0)
        return bt_cmd_bisect(argc - 1, argv + 1);
    if (strcmp(cmd, "__bisect-step") == 0)
        return bt_cmd_bisect_step(argc - 1, argv + 1);
    if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "help") == 0) {
        bt_usage();
        return 0;
    }
    bt_warn("unknown command '%s'", cmd);
    bt_usage();
    return BT_EXIT_USAGE;
}
