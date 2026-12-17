/* cli.h - command-line entry points of the subcommands. */
#ifndef BT_CLI_H
#define BT_CLI_H

/* Each returns the process exit status. argv[0] is the subcommand name. */
int bt_cmd_run(int argc, char **argv);

void bt_usage(void);

#endif
