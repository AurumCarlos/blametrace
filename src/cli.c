#include "cli.h"

#include <getopt.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "attrib.h"
#include "blame.h"
#include "common.h"
#include "output.h"
#include "symbolize.h"
#include "tracer.h"
#include "unwind.h"

void bt_usage(void)
{
    fprintf(stderr,
            "usage: blametrace run [options] -- program [args...]\n"
            "       blametrace diff [options] A.jsonl B.jsonl   (diff --help)\n"
            "       blametrace bisect --good REV --bad REV --match ERE [--build CMD] -- program [args...]\n"
            "                                                   (bisect --help)\n"
            "\n"
            "run options:\n"
            "      --repo DIR        git repository to attribute to (default: .)\n"
            "      --rev REV         revision to blame against (default: HEAD at start)\n"
            "      --no-blame        raw trace: no attribution, no git\n"
            "      --json            JSON Lines output: one object per event\n"
            "  -o, --output FILE     write the trace to FILE instead of stdout\n"
            "      --output-fd N     write the trace to the open descriptor N (3 or more)\n"
            "      --color WHEN      auto (default), always or never\n"
            "      --depth N         maximum stack depth (default %d)\n"
            "      --stack           print the whole symbolized stack of each event\n"
            "      --extra           also trace unlink/unlinkat/rename/renameat/renameat2\n"
            "      --no-seccomp      stop on every syscall (PTRACE_SYSCALL) instead of\n"
            "                        filtering with seccomp-BPF (slower; no no_new_privs)\n"
            "      --debuginfod      let libdwfl download missing debug info\n"
            "  -h, --help            show this help\n",
            BT_DEFAULT_DEPTH);
}

typedef struct {
    bt_output *out;
    bt_unwinder *unwinder;
    bt_blamer *blamer; /* NULL: attribution disabled */
} run_ctx;

static void attribute(run_ctx *c, bt_event *ev)
{
    if (!c->blamer)
        return;
    const char *root = bt_blamer_root(c->blamer);
    ev->chosen = bt_attrib_choose(ev, root);
    if (ev->chosen >= 0) {
        const bt_frame *f = &ev->frames[ev->chosen];
        ev->blame = bt_blamer_line(c->blamer, bt_attrib_relpath(root, f->file), f->line);
    }
}

static void on_entry(bt_event *ev, void *p)
{
    run_ctx *c = p;
    bt_unwind_event(c->unwinder, ev);
}

static void on_event(bt_event *ev, void *p)
{
    run_ctx *c = p;
    attribute(c, ev);
    bt_output_event(c->out, ev);
}

static void on_exec(pid_t pid, void *p)
{
    run_ctx *c = p;
    bt_unwinder_forget(c->unwinder, pid);
}

static void on_io_uring(pid_t pid, pid_t tid, void *p)
{
    static const char message[] = "I/O going through io_uring is not visible";
    run_ctx *c = p;
    bt_warn("warning: process %d uses io_uring: %s", (int)pid, message);
    bt_output_warning(c->out, pid, tid, "io_uring", message);
}

static void on_process_exit(pid_t pid, void *p)
{
    run_ctx *c = p;
    bt_unwinder_forget(c->unwinder, pid);
}

int bt_cmd_run(int argc, char **argv)
{
    enum { OPT_COLOR = 256, OPT_EXTRA, OPT_DEPTH, OPT_STACK, OPT_DEBUGINFOD, OPT_REPO, OPT_REV, OPT_NO_BLAME,
           OPT_JSON, OPT_NO_SECCOMP, OPT_OUTPUT_FD };
    static const struct option longopts[] = {
        {"json", no_argument, NULL, OPT_JSON},
        {"no-blame", no_argument, NULL, OPT_NO_BLAME},
        {"repo", required_argument, NULL, OPT_REPO},
        {"rev", required_argument, NULL, OPT_REV},
        {"output", required_argument, NULL, 'o'},
        {"output-fd", required_argument, NULL, OPT_OUTPUT_FD},
        {"color", required_argument, NULL, OPT_COLOR},
        {"depth", required_argument, NULL, OPT_DEPTH},
        {"stack", no_argument, NULL, OPT_STACK},
        {"extra", no_argument, NULL, OPT_EXTRA},
        {"debuginfod", no_argument, NULL, OPT_DEBUGINFOD},
        {"no-seccomp", no_argument, NULL, OPT_NO_SECCOMP},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    const char *outpath = NULL;
    const char *repo = NULL, *rev = NULL;
    bt_color_mode color = BT_COLOR_AUTO;
    long depth = BT_DEFAULT_DEPTH, outfd = -1;
    bool show_stack = false, debuginfod = false, no_blame = false;
    bt_format fmt = BT_FMT_TEXT;
    bt_tracer_opts topts;
    memset(&topts, 0, sizeof topts);
    topts.use_seccomp = true;

    optind = 1;
    int c;
    /* '+': stop at the first non-option, which is the traced program. */
    while ((c = getopt_long(argc, argv, "+o:h", longopts, NULL)) != -1) {
        switch (c) {
        case 'o':
            outpath = optarg;
            break;
        case OPT_OUTPUT_FD:
            if (bt_parse_long(optarg, 3, INT_MAX, &outfd) < 0) {
                bt_warn("invalid --output-fd value '%s' (3 or more)", optarg);
                return BT_EXIT_USAGE;
            }
            break;
        case OPT_REPO:
            repo = optarg;
            break;
        case OPT_REV:
            rev = optarg;
            break;
        case OPT_NO_BLAME:
            no_blame = true;
            break;
        case OPT_JSON:
            fmt = BT_FMT_JSON;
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
        case OPT_NO_SECCOMP:
            topts.use_seccomp = false;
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
    memset(&ctx, 0, sizeof ctx);
    /* The revision is resolved once, before the program runs: commits
     * made while it runs do not change the attribution. */
    if (no_blame && (repo || rev)) {
        bt_warn("--no-blame cannot be combined with --repo or --rev");
        return BT_EXIT_USAGE;
    }
    if (outpath && outfd >= 0) {
        bt_warn("--output cannot be combined with --output-fd");
        return BT_EXIT_USAGE;
    }
    if (!no_blame) {
        char *err = NULL;
        ctx.blamer = bt_blamer_open(repo ? repo : ".", rev, &err);
        if (!ctx.blamer) {
            if (repo || rev) {
                bt_warn("%s", err);
                free(err);
                return BT_EXIT_USAGE;
            }
            bt_warn("warning: %s; events will not be attributed (use --repo)", err);
            free(err);
        } else if (bt_blamer_dirty(ctx.blamer)) {
            bt_warn("warning: the work tree of %s differs from %.7s: modified lines are "
                    "reported as \"" BT_NOT_COMMITTED "\"",
                    bt_blamer_root(ctx.blamer), bt_blamer_commit(ctx.blamer));
        }
    }

    ctx.out = outfd >= 0 ? bt_output_open_fd((int)outfd, fmt, color) : bt_output_open(outpath, fmt, color);
    if (!ctx.out) {
        bt_blamer_free(ctx.blamer);
        return BT_EXIT_INTERNAL;
    }
    bt_output_set_stack(ctx.out, show_stack);
    if (ctx.blamer)
        bt_output_set_repo(ctx.out, bt_blamer_root(ctx.blamer));
    bt_output_meta(ctx.out, argv + optind, ctx.blamer ? bt_blamer_root(ctx.blamer) : NULL,
                   ctx.blamer ? bt_blamer_commit(ctx.blamer) : NULL,
                   ctx.blamer && bt_blamer_dirty(ctx.blamer));
    bt_symbolizer *sym = bt_symbolizer_new();
    ctx.unwinder = bt_unwinder_new((int)depth, debuginfod, sym);

    topts.on_entry = on_entry;
    topts.on_event = on_event;
    topts.on_exec = on_exec;
    topts.on_io_uring = on_io_uring;
    topts.on_process_exit = on_process_exit;
    topts.ctx = &ctx;

    int wstatus = 0;
    int rc = bt_trace_run(argv + optind, &topts, &wstatus);
    if (rc == 0)
        bt_output_exit(ctx.out, bt_wstatus_to_exit(wstatus));
    int oc = bt_output_close(ctx.out);
    bt_unwinder_free(ctx.unwinder);
    bt_symbolizer_free(sym);
    bt_blamer_free(ctx.blamer);
    if (rc < 0 || oc < 0)
        return BT_EXIT_INTERNAL;
    return bt_wstatus_to_exit(wstatus);
}
