/* event.h - the data model shared by every module: one traced syscall
 * (bt_event), its decoded arguments (bt_arg), the symbolized call stack
 * (bt_frame) and the git blame of the retained frame (bt_blame). */
#ifndef BT_EVENT_H
#define BT_EVENT_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#include "common.h"

/* Decoded socket address. */
typedef struct {
    int family;        /* AF_INET, AF_INET6, AF_UNIX, other */
    char addr[48];     /* textual IPv4/IPv6 address */
    uint16_t port;     /* host byte order */
    char path[110];    /* AF_UNIX path, without leading NUL if abstract */
    bool abstract;     /* AF_UNIX abstract namespace */
    bool unnamed;      /* AF_UNIX with no path */
    bool truncated;    /* fewer bytes than the family needs */
} bt_sockaddr;

typedef enum {
    BT_ARG_INT,        /* plain integer */
    BT_ARG_FD,         /* file descriptor (AT_FDCWD aware) */
    BT_ARG_PATH,       /* NUL-terminated string read from the tracee */
    BT_ARG_OPEN_FLAGS, /* open(2) flags */
    BT_ARG_MODE,       /* octal permission bits */
    BT_ARG_SOCKADDR,   /* struct sockaddr, length in another argument */
    BT_ARG_ARGV,       /* NULL-terminated char *[] (execve) */
    BT_ARG_HEX,        /* other flag words */
} bt_arg_kind;

typedef struct {
    const char *name;  /* static string from the syscall table */
    bt_arg_kind kind;
    uint64_t raw;      /* register value */
    bool hidden;       /* omitted by the compact text form (e.g. sockfd) */
    bool fault;        /* memory could not be read */
    bool truncated;    /* string/array cut at the length limit */
    char *str;         /* BT_ARG_PATH (NULL if raw == 0) */
    char **argv;       /* BT_ARG_ARGV, NULL-terminated */
    bt_sockaddr sa;    /* BT_ARG_SOCKADDR */
} bt_arg;

/* One frame of the call stack. Strings are owned by the symbolizer cache
 * (interned) and stay valid until the cache is destroyed. */
typedef struct {
    uint64_t pc;
    bool activation;   /* true for frame 0: pc is exact, not a return address */
    const char *module;
    const char *func;
    const char *file;  /* canonical (realpath) source file, or NULL */
    int line;          /* 0 if unknown */
} bt_frame;

/* Result of `git blame --porcelain` for one line. */
typedef struct {
    char commit[41];
    bool uncommitted;  /* "Not Committed Yet" */
    bool boundary;
    char *author;
    char *author_mail;
    int64_t author_time;
    char author_tz[8];
    char *summary;
    char *path;        /* path relative to the repository */
    int line;
} bt_blame;

#define BT_MAX_ARGS 6

enum {
    BT_EV_UNWIND_PARTIAL = 1u << 0, /* unwinding stopped early */
    BT_EV_NO_DEBUGINFO = 1u << 1,   /* a frame's module has no DWARF */
    BT_EV_NO_EXIT = 1u << 2,        /* task vanished before syscall exit */
    BT_EV_LAUNCHER = 1u << 3,       /* issued by blametrace's own fork before
                                       the traced program was exec'd */
};

typedef struct bt_event {
    uint64_t seq;          /* order of syscall entry */
    pid_t pid;             /* thread group id */
    pid_t tid;
    struct timespec ts;    /* CLOCK_REALTIME at entry */
    long nr;               /* syscall number */
    const char *name;
    int nargs;
    bt_arg args[BT_MAX_ARGS];
    bool has_ret;
    int64_t ret;           /* raw return value (-errno on failure) */
    bt_frame *frames;
    size_t nframes;
    int chosen;            /* index of the frame attributed, -1 if none */
    const bt_blame *blame; /* borrowed from the blame cache, may be NULL */
    unsigned flags;
} bt_event;

bt_event *bt_event_new(void);
void bt_event_free(bt_event *ev);

/* True if ret encodes an error (-4095 .. -1). */
bool bt_ret_is_error(int64_t ret);

/* Text form of the call, e.g. `openat("/etc/passwd", O_RDONLY)`.
 * With normalized=true, file descriptors are replaced by "<fd>" (and the
 * hidden ones dropped) so that the form is stable across runs. */
void bt_event_format_call(const bt_event *ev, bool normalized, strbuf *sb);
/* " = 3" or " = -1 ENOENT" or " = ?" */
void bt_event_format_ret(const bt_event *ev, strbuf *sb);

#endif
