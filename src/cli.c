#include "cli.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "output.h"
#include "tracer.h"

void bt_usage(void)
{
    fprintf(stderr,
            "usage: blametrace run [options] -- program [args...]\n"
            "\n"
            "run options:\n"
            "  -o, --output FILE     write the trace to FILE instead of stdout\n"
            "      --color WHEN      auto (default), always or never\n"
            "      --extra           also trace unlink/unlinkat/rename/renameat/renameat2\n"
            "  -h, --help            show this help\n");
}

typedef struct {
    bt_output *out;
} run_ctx;

static void on_event(bt_event *ev, void *p)
{
    run_ctx *c = p;
    bt_output_event(c->out, ev);
}

int bt_cmd_run(int argc, char **argv)
{
    enum { OPT_COLOR = 256, OPT_EXTRA };
    static const struct option longopts[] = {
        {"output", required_argument, NULL, 'o'},
        {"color", required_argument, NULL, OPT_COLOR},
        {"extra", no_argument, NULL, OPT_EXTRA},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    const char *outpath = NULL;
    bt_color_mode color = BT_COLOR_AUTO;
    bt_tracer_opts topts;
    memset(&topts, 0, sizeof topts);

    optind = 1;
    int c;
    /* '+': stop at the first non-option, which is the traced program. */
    while ((c = getopt_long(argc, argv, "+o:h", longopts, NULL)) != -1) {
        switch (c) {
        case 'o':
            outpath = optarg;
            break;
        case OPT_COLOR:
            if (bt_color_mode_parse(optarg, &color) < 0) {
                bt_warn("invalid --color value '%s'", optarg);
                return BT_EXIT_USAGE;
            }
            break;
        case OPT_EXTRA:
            topts.file_ops = true;
            break;
        case 'h':
            bt_usage();
            return 0;
        default:
            bt_usage();
            return BT_EXIT_USAGE;
        }
    }
    if (optind >= argc) {
        bt_warn("run: missing program to trace");
        bt_usage();
        return BT_EXIT_USAGE;
    }

    run_ctx ctx;
    ctx.out = bt_output_open(outpath, BT_FMT_TEXT, color);
    if (!ctx.out)
        return BT_EXIT_INTERNAL;
    topts.on_event = on_event;
    topts.ctx = &ctx;

    int wstatus = 0;
    int rc = bt_trace_run(argv + optind, &topts, &wstatus);
    int oc = bt_output_close(ctx.out);
    if (rc < 0 || oc < 0)
        return BT_EXIT_INTERNAL;
    return bt_wstatus_to_exit(wstatus);
}
