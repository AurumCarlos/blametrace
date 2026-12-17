#include "cli.h"

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "output.h"
#include "symbolize.h"
#include "tracer.h"
#include "unwind.h"

void bt_usage(void)
{
    fprintf(stderr,
            "usage: blametrace run [options] -- program [args...]\n"
            "\n"
            "run options:\n"
            "  -o, --output FILE     write the trace to FILE instead of stdout\n"
            "      --color WHEN      auto (default), always or never\n"
            "      --depth N         maximum stack depth (default %d)\n"
            "      --stack           print the whole symbolized stack of each event\n"
            "      --extra           also trace unlink/unlinkat/rename/renameat/renameat2\n"
            "      --debuginfod      let libdwfl download missing debug info\n"
            "  -h, --help            show this help\n",
            BT_DEFAULT_DEPTH);
}

typedef struct {
    bt_output *out;
    bt_unwinder *unwinder;
} run_ctx;

static void on_entry(bt_event *ev, void *p)
{
    run_ctx *c = p;
    bt_unwind_event(c->unwinder, ev);
}

static void on_event(bt_event *ev, void *p)
{
    run_ctx *c = p;
    bt_output_event(c->out, ev);
}

static void on_exec(pid_t pid, void *p)
{
    run_ctx *c = p;
    bt_unwinder_forget(c->unwinder, pid);
}

static void on_process_exit(pid_t pid, void *p)
{
    run_ctx *c = p;
    bt_unwinder_forget(c->unwinder, pid);
}

int bt_cmd_run(int argc, char **argv)
{
    enum { OPT_COLOR = 256, OPT_EXTRA, OPT_DEPTH, OPT_STACK, OPT_DEBUGINFOD };
    static const struct option longopts[] = {
        {"output", required_argument, NULL, 'o'},
        {"color", required_argument, NULL, OPT_COLOR},
        {"depth", required_argument, NULL, OPT_DEPTH},
        {"stack", no_argument, NULL, OPT_STACK},
        {"extra", no_argument, NULL, OPT_EXTRA},
        {"debuginfod", no_argument, NULL, OPT_DEBUGINFOD},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    const char *outpath = NULL;
    bt_color_mode color = BT_COLOR_AUTO;
    long depth = BT_DEFAULT_DEPTH;
    bool show_stack = false, debuginfod = false;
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
        case OPT_DEPTH:
            if (bt_parse_long(optarg, 1, 4096, &depth) < 0) {
                bt_warn("invalid --depth value '%s' (1..4096)", optarg);
                return BT_EXIT_USAGE;
            }
            break;
        case OPT_STACK:
            show_stack = true;
            break;
        case OPT_EXTRA:
            topts.file_ops = true;
            break;
        case OPT_DEBUGINFOD:
            debuginfod = true;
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
    bt_output_set_stack(ctx.out, show_stack);
    bt_symbolizer *sym = bt_symbolizer_new();
    ctx.unwinder = bt_unwinder_new((int)depth, debuginfod, sym);

    topts.on_entry = on_entry;
    topts.on_event = on_event;
    topts.on_exec = on_exec;
    topts.on_process_exit = on_process_exit;
    topts.ctx = &ctx;

    int wstatus = 0;
    int rc = bt_trace_run(argv + optind, &topts, &wstatus);
    int oc = bt_output_close(ctx.out);
    bt_unwinder_free(ctx.unwinder);
    bt_symbolizer_free(sym);
    if (rc < 0 || oc < 0)
        return BT_EXIT_INTERNAL;
    return bt_wstatus_to_exit(wstatus);
}
