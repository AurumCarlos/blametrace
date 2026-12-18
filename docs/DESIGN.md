# blametrace — design decisions

This document records the technical choices that had several reasonable
options, the option chosen, and why.

## Tracer

### Syscall entry and exit: `PTRACE_GET_SYSCALL_INFO`

Options:

1. Flip an "in a syscall" boolean per tid at each `SIGTRAP|0x80` stop, then
   read the registers with `PTRACE_GETREGS`.
2. Ask the kernel with `PTRACE_GET_SYSCALL_INFO` (Linux ≥ 5.3).

**Chosen: 2.** The kernel itself says whether the stop is an entry or an
exit. We therefore cannot get out of sync, for example after an `execve`,
an attachment in the middle of a syscall, or a restarted syscall. The same
call also gives the number, the six arguments, the return value and the
architecture (`AUDIT_ARCH_X86_64`). 32-bit (`int 0x80`) and x32 syscalls
are ignored, with a single warning. The structure is zeroed before the call
so that valgrind, which does not know this request, considers it
initialized.

### Stops filtered by seccomp-BPF (default mode)

With `PTRACE_SYSCALL`, the kernel stops the program twice per system call
(entry and exit), even for the `read` and `write` calls that we do not care
about. By default, the child therefore installs a seccomp-BPF filter just
before `execvp`. The filter returns:

- `SECCOMP_RET_TRACE` for the intercepted syscalls, for `io_uring_setup`,
  and for any call from another ABI;
- `SECCOMP_RET_ALLOW` for the rest, which runs without any stop.

**A single source of truth.** `bt_seccomp_build` generates the filter from
the table of `syscalls.c`, the one used by the decoder. Adding a call to
the table is enough. `unlink*` and `rename*` are in the filter only with
`--extra`.

**Other ABIs.** The filter checks `arch` before the number. i386 and x32
calls (same numbers with bit `0x40000000`) are never confused with x86-64
calls, and do not go by silently: they reach the tracer, which prints the
same warning as the old mode. They are not blocked, because a traced
program must behave as usual. A 32-bit program therefore still has one stop
per call.

**Tracer side.** Threads are resumed with `PTRACE_CONT`. On
`PTRACE_EVENT_SECCOMP`, the event is decoded and the stack unwound, then
the thread is resumed with `PTRACE_SYSCALL` to get the return value. The
rule is: `PTRACE_SYSCALL` as long as a call is waiting for its return,
`PTRACE_CONT` otherwise. It also covers the intermediate stops:
`PTRACE_EVENT_EXEC` of a successful `execve`, or a signal received during a
blocking `connect`. This assumes Linux ≥ 4.8, where the seccomp stop comes
after the entry stop; `PTRACE_GET_SYSCALL_INFO` already requires 5.3.

**Installation order.** The filter is set after the initial `SIGSTOP`,
hence after `PTRACE_O_TRACESECCOMP`. Without this option, a
`SECCOMP_RET_TRACE` would make the call fail with `ENOSYS`. If the
installation fails, blametrace stops with a message that suggests
`--no-seccomp`, rather than producing an empty trace.

**Consequence of `NO_NEW_PRIVS`.** An unprivileged process can install a
filter only after `prctl(PR_SET_NO_NEW_PRIVS, 1)`. This setting is
inherited and irreversible: **setuid or setgid binaries (`sudo`, `ping`,
`su`…) and file capabilities do not get their privileges under
blametrace.** For a normal user, nothing changes in practice, because the
kernel already refuses this elevation to a process traced by an
unprivileged tracer. The difference is visible when blametrace is run by
root: with `--no-seccomp`, a setuid binary keeps its effect. The traced
program can also observe `NoNewPrivs: 1` and `Seccomp: 2` in
`/proc/self/status`.

**Stacked filters.** When several seccomp filters apply, the kernel keeps
the most restrictive answer, and `ERRNO` wins over `TRACE`. If a filter set
before blametrace (Docker's default profile, systemd, a sandbox) refuses a
call, the tracer is therefore not told: that attempt is missing from the
trace. With `--no-seccomp`, the stop happens before the filters and the
attempt is visible. `t_uring.sh` checks this case when it occurs, which it
does in the CI container. `ptrace` itself needs no additional privilege in
a Docker container: the default profile has allowed it since Linux 4.8.

**Equivalence.** `--no-seccomp` keeps the old mode. `t_seccomp.sh` compares
the JSON traces of the two modes byte for byte, after neutralizing what
changes at each run: timestamps, pid/tid numbers and addresses (ASLR).

### `PTRACE_TRACEME` rather than `PTRACE_SEIZE`

This is required by the specification. The child does `PTRACE_TRACEME`,
then `raise(SIGSTOP)` before `execvp`, so that the tracer sets its options
(`TRACESYSGOOD | TRACEEXEC | TRACECLONE | TRACEFORK | TRACEVFORK | EXITKILL`)
before the exec. Otherwise, the exec would produce a plain `SIGTRAP` and
the first threads would not be followed.

**Known limit:** without `SEIZE`, a *group-stop* (for example a `SIGSTOP`
or a Ctrl-Z sent to the traced program) is not maintained. It is detected
(`PTRACE_GETSIGINFO` fails with `EINVAL`), but the only possible action is
to resume the thread. `PTRACE_SEIZE` + `PTRACE_LISTEN` would fix this.

### io_uring: a reported blind spot

A program that uses io_uring puts its requests (`openat`, `connect`,
`read`…) in memory shared with the kernel, which executes them without a
corresponding system call. Neither `ptrace` nor seccomp sees them. For such
a program, a trace without `connect` therefore proves nothing.

blametrace cannot close this gap, but it reports it: the first
`io_uring_setup` of each process triggers a warning on stderr and, in JSON,
`{"type":"warning","time","pid","tid","kind":"io_uring","message"}`.
`kind` is stable, `message` is meant for humans.

- The warning is emitted at the entry of the call. It is therefore also
  emitted if the kernel then refuses to create the ring (io_uring disabled
  by sysctl, for example): one warning too many is better than a silent
  blind spot. Exception: an outer seccomp filter that refuses the call (see
  above). The ring then does not exist, and there is nothing to report.
- A process that uses a ring inherited from its parent does not call
  `io_uring_setup`: only the parent is reported.
- `diff` and `bisect` ignore these records, which are not comparable
  behaviours.

### New threads and processes

An auto-attached task (clone/fork/vfork) starts with a `SIGSTOP` stop. This
first stop can arrive *before* the `PTRACE_EVENT_CLONE` event of the
parent. Any unknown tid returned by `waitpid(-1, __WALL)` is therefore
registered on the fly, and its first `SIGSTOP` is consumed. The tgid of
each task is read from `/proc/<tid>/status`. It is not deduced from the
type of event, because `clone()` without `CLONE_THREAD` can produce a
`PTRACE_EVENT_CLONE` for a new process.

### `execve` from a thread that is not the leader

The thread that does the exec takes the tid of the leader.
`PTRACE_GETEVENTMSG` on `PTRACE_EVENT_EXEC` gives the old tid. The pending
`execve` event is moved to the tid of the leader. The syscall that the
leader had in progress will never end: it is emitted with the
`BT_EV_NO_EXIT` flag (shown as `= ?`).

### Signals

* Signal-delivery stop: the signal is reinjected as is when the thread is
  resumed. Only the `SIGTRAP`s produced by ptrace (syscall stops and
  events) and the initial `SIGSTOP` of auto-attached tasks are absorbed.
* For `SIGINT` and `SIGQUIT`, blametrace installs a handler that does
  nothing, rather than `SIG_IGN`. A Ctrl-C is meant for the traced program,
  which is in the same process group. `SIG_IGN` would be inherited through
  `execve`, whereas a handler is reset: the traced program therefore keeps
  its default dispositions.
* The exit status of `blametrace run` is that of the traced program, or
  128 + signal if it was killed, as in a shell. Errors of blametrace itself
  give 255, and usage errors give 2.

### Reading the memory of the traced program

`process_vm_readv` fails as a whole if an iovec overlaps an unmapped page.
Reads are therefore done page by page: a string that ends just before an
unmapped page can still be read. An unterminated string is returned
truncated and marked as such. Strings are limited to 4096 bytes and `argv`
to 64 entries.

### `open` flags

The values are those of the x86-64 kernel, hard-coded. On 64 bits, glibc
defines `O_LARGEFILE` as 0, which would hide the bit if it is present in
the raw argument. Composite values (`O_TMPFILE`, `O_SYNC`) are tested
before their components. The mode is shown only if `O_CREAT` or `O_TMPFILE`
is present, because otherwise the register contains a meaningless value.

### Compact form of the calls

The text form follows the example of the specification:
`connect(127.0.0.1:8080)` hides the socket descriptor, and `AT_FDCWD` is
omitted. The "normalized" form, used later by `diff` and `bisect`, replaces
any other descriptor with `<fd>`.

## Unwinding and symbolization

### One `Dwfl` per process, attached without ptrace

Each traced process (tgid) has its own `Dwfl`, created lazily at the first
event. We call `dwfl_linux_proc_report`, then
`dwfl_linux_proc_attach(dwfl, pid, true)`: blametrace is already the tracer
and the thread is stopped at the entry of the syscall, so libdwfl must
neither attach nor detach. The `Dwfl` is destroyed after a successful
`execve` (`PTRACE_EVENT_EXEC`) and when the last thread of the process
disappears.

### Thread created during the unwinding

Options:

1. Suspend the whole process during the unwinding.
2. Unwind only the stopped thread.

**Chosen: 2.** We only call `dwfl_getthread_frames(dwfl, tid)` on the
thread stopped at the syscall, never `dwfl_getthreads`. To find this tid,
libdwfl may walk `/proc/<pid>/task`. A thread created during this walk may
or may not appear in it, but it is never touched: only the registers and
the memory of the stopped tid are read. The new thread will be known
through `PTRACE_EVENT_CLONE` (or through its first stop if that comes
first). The other threads keep running. The stack of the stopped thread
cannot change under our feet, unless another thread deliberately writes to
it, which is a pathological and accepted case.

### Stale module list

The `Dwfl` of a process is created at its first event, often an `openat`
issued by ld.so, before libc is mapped. Later, a `dlopen` also adds
modules. When a frame falls outside any known module, the list is read
again from `/proc/<pid>/maps` and the stack is unwound again, only once per
event. We do a full report (`dwfl_report_begin`) rather than an addition
(`dwfl_report_begin_add`), so that unmapped modules disappear. Otherwise, a
new mapping at a recycled address would conflict with a stale module.

### Events of the launcher

Between the `fork` and the `execve` of the program, the root process is
still running blametrace's own code. Its events (the initial `execve`) are
marked `BT_EV_LAUNCHER` and are not unwound. Otherwise, they would be
attributed to the sources of blametrace.

### Symbol cache key and PIE/ASLR

The key is "module path + build-id + address relative to the start of the
module". It therefore does not depend on the load address: a PIE executable
loaded at another address, or a forked process, reuses the entries. A
binary rebuilt at the same path gets a new build-id and does not reuse old
entries. Return addresses (all the frames except the first) are looked up
at `pc - 1`, the `call` instruction, otherwise we would get the line that
follows the call.

### Canonical source paths

The file of a DWARF line is joined to `DW_AT_comp_dir` if it is relative,
then passed to `realpath`, with a cache. A project built through a symbolic
link (gcc then records `$PWD` as `comp_dir`) therefore gives the same paths
as a project built directly. This is what makes attribution by repository
prefix reliable.

### debuginfod off by default

libdwfl downloads missing debug information if `DEBUGINFOD_URLS` is set,
which is the default on Arch. So that a trace never makes an implicit
network access, blametrace removes this variable from its own environment
before creating the first `Dwfl`. This is done after the `fork` of the
traced program, which therefore keeps the user's environment. The
`--debuginfod` option turns the download back on: the libc frames then get
their internal names, but attribution, which depends only on the sources of
the repository, does not need it.

### Stripped binaries

If the executable of the traced program has no DWARF, blametrace prints a
single warning. It does not warn about the system tools that the program
starts (`/bin/true`, `sh`…), which are almost always stripped. The events
are traced normally, but cannot be attributed.

## Attribution and blame

### Retained frame

We keep the innermost frame whose canonical source file (after `realpath`)
is under the canonical root of the repository
(`git rev-parse --show-toplevel`, then `realpath`) and that has a line
number. The comparison requires a separator: `/a/repo` does not match
`/a/repo2/x.c`. If no frame matches, the output shows `<no frame in repo>`.
This is the case for the loads done by ld.so and for the initial `execve`
of the launcher.

### Revision and uncommitted lines: `--contents`

The specification asks both for a blame on the `HEAD` recorded at startup
and for "Not Committed Yet" on uncommitted lines. `git blame <rev> -- f`
cannot do both: it annotates the committed version of `f`, while the DWARF
line numbers are those of the compiled file, that is, of the work tree.

Options:

1. `git blame <HEAD> -- f`: wrong numbers as soon as an uncommitted change
   shifts the lines, and never "Not Committed Yet".
2. `git blame -- f` (work tree, without a revision): the numbers are right,
   but the history starts from the current `HEAD`, which may have moved
   during the run.
3. `git blame --porcelain -L n,n --contents <f> <recorded HEAD> -- <f>`.

**Chosen: 3.** We annotate the file as it is on disk, going back through
the history from the recorded revision (validated by
`git rev-parse --verify --end-of-options <rev>^{commit}`). Lines shifted by
an uncommitted change keep their original commit. Modified lines come back
with the null commit. With `--contents`, git names their author
`External file (--contents)`: blametrace presents them like an ordinary
`git blame`, `Not Committed Yet`. A file that does not exist in the
revision (new, untracked) gives `no such path`: all its lines are
uncommitted. `--rev` selects another revision.

If the tracked files differ from the revision (`git diff --quiet <rev>`), a
warning is printed at startup.

**Limit:** blametrace cannot know whether the binary was built from the
current version of the sources. A stale binary gives line numbers that no
longer match.

### Running git

A single module (`proc`) starts external programs: `fork`, `execvp` with an
array of arguments, stdin on `/dev/null`, stdout and stderr read together
with `poll`, so that no full pipe can block. An `O_CLOEXEC` pipe reports
the errno of a failed `execvp`. `LC_ALL=C` is set in the child so that
git's messages can be parsed. There is never a shell: a file name or a
revision cannot be interpreted. Paths come after `--`, and revisions after
`--end-of-options`.

The call is synchronous in the tracer loop, and the git child is reaped by
its own `waitpid(pid)` before returning. The `waitpid(-1, __WALL)` of the
tracer therefore cannot steal it. Results are cached by (file, line),
including failures, with a single warning per file.

### Without a repository

If the current directory is not a git repository, blametrace prints a
warning and traces without attribution. An explicit but invalid `--repo` or
`--rev` is a usage error (status 2). `--no-blame` turns git off completely,
for a faster raw trace.

## JSON Lines output

### Format

The file contains one JSON object per line. The first line is
`{"type":"meta",...}` (format, argv, repository, recorded commit, whether
the tree is modified, start time). Each syscall gives an
`{"type":"event",...}`. The last line is `{"type":"exit","status":N}`.
Consumers, including `diff`, ignore the types they do not know.

An event contains: `seq`, `time` (ISO 8601 UTC, in microseconds), `pid`,
`tid`, `syscall`, `call` (text form), `signature` (normalized form, with
`<fd>` descriptors), `args` (objects with `name`, `type`, `value`, and
`raw` for integers and flags; `sockaddr` is structured), `ret`, `errno`,
`flags` (`launcher`, `no_exit`, `unwind_partial`, `no_debuginfo`), `stack`
(`pc`, `module`, `function`, `file`, `line`), `frame` (index of the
retained frame), `location` (path relative to the repository, line,
function) and `blame` (`commit`, `uncommitted`, `boundary`, `author`,
`author_mail`, `author_time`, `author_tz`, `date`, `summary`, `orig_file`,
`orig_line`). A missing value is `null`, and the key is always present.

### Trace on a descriptor (`--output-fd N`)

The GUI starts `blametrace` and reads its trace through a pipe. Standard
output cannot carry it, since the traced program writes there too, and
`-o /dev/fd/N` would leave the descriptor open in the traced program, which
could then write into its own trace or keep the pipe open after the end.
`--output-fd` makes the descriptor close-on-exec before anything is started:
neither git nor the traced program gets it. `t_json.sh` checks this by
listing `/proc/self/fd` from the traced program. Descriptors 0 to 2 are
refused: they belong to the program.

### Paths that are not UTF-8

A Linux path is a sequence of bytes, while a JSON string must be UTF-8.

Options:

1. Replace invalid bytes with U+FFFD: two different paths can then become
   identical, which distorts `diff`.
2. `\u00XX`: ambiguous, because the byte 0xE9 can no longer be told from
   the character "é".
3. *surrogateescape* (like Python): an invalid byte `XX` is written
   `\udcXX`, a lone surrogate that valid UTF-8 cannot produce.

**Chosen: 3.** The round trip is exact with blametrace's parser, and
tolerant parsers such as `jq` replace these characters instead of failing.

### Parser

The parser is written by hand, as a recursive descent, with a depth limited
to 64. `\u0000` is refused, because the strings are C strings. Integers are
kept exactly in an `int64_t`. It is used by `diff`, and by the
`jsonl_query` test helper, which validates each line and extracts fields
from it for the shell tests. This way we need neither `jq` nor Python.

## diff

### What a "behaviour" is

Each event of a trace is reduced to a **key**: its normalized `signature`,
followed by ` = ok`, ` = ERRNO` or ` = ?` (no return observed). Each trace
becomes a set of keys. Occurrences are counted, but only displayed
(`[xN]`).

Rejected options:

- **Including the stack in the key.** A simple refactoring (a renamed
  function, moved lines) would then show "changes of behaviour" that are
  not. The stack and the blame remain displayed information, not comparison
  criteria.
- **Comparing sequences** (an ordered diff, LCS-like). With threads and
  processes, the order of the syscalls varies from one run to the next, so
  an ordered diff would be noisy. Comparing sets is stable; simple
  reorderings are not seen, which is intended.
- **Including the number of occurrences in the key.** A loop that does one
  more iteration must not count as a new behaviour.

The exact return value is not part of the key: fd 3 or 4 does not matter,
only success or the error does. `--ignore-result` removes this distinction
too.

### Normalization

The rules are `REGEX=>REPLACEMENT` pairs in POSIX ERE (`<regex.h>` from
libc, so without a dependency). They are applied in order, each one to all
the occurrences, with the semantics of `sed s///g`, including empty
matches. In the replacement, `\1`..`\9` and `\\` are recognized. A
reference to a group that does not exist is refused at load time.

Default rules (turned off with `--no-default-rules`):

| pattern | becomes |
|---|---|
| `/proc/1234/...` | `/proc/<pid>/...` |
| `/tmp/xxx`, `/var/tmp/xxx` (first component) | `/tmp/<tmp>` |
| port 32768–65535 at the end of a `connect(...)` | `<eport>` |

File descriptors are already `<fd>` in the `signature`, which is produced
by `run`. The port is normalized only in `connect`, and at the end of the
signature: a file name such as `a:40000)` is not touched. User rules come
after the default ones (`--rule`, repeatable; `--rules FILE`, one rule per
line, `#` for comments).

### Output

Additions are listed in the order of their first appearance in B, with the
location and the **blame of B**, that is, the last commit that changed the
line. It is not necessarily the one that introduced the behaviour: if an
unchanged call receives a new argument, only `bisect` finds the origin.
Removals come next, in the order of A, with only their location in A. Exit
status: 0 if the behaviours are identical, 1 if there are differences, 2 on
error, like `diff(1)`. The "N added, M removed" summary is written to
stderr so that stdout remains usable by other programs. `--json` produces
one line
`{"change","key","syscall","call","errno","count","location","blame"}` per
difference.

## bisect

### Isolation: a temporary worktree

`git bisect` in the user's checkout would move its HEAD and could overwrite
uncommitted files. A temporary `git clone` would be isolated but expensive,
and would not see the unpushed commits of other branches. **Chosen:**
`git worktree add --detach` in
`$TMPDIR/blametrace-bisect.XXXXXX/worktree` (`mkdtemp`). The objects are
shared, the creation is almost instantaneous, and the bisect state
(`refs/bisect/*`, `BISECT_LOG`) is private to the worktree: the user's
checkout and HEAD do not move, which the test checks.

The program is started from the directory of the worktree that corresponds
to the current directory. An absolute path to a file of the repository is
mapped to the worktree, so as not to trace the binary of the main checkout.

### The predicate

`git bisect run` starts `blametrace __bisect-step CONFIG` on each commit.
CONFIG is a JSON file in the temporary directory, which contains the build,
the regex, the argv, the normalization rules and the original `LC_ALL`.
This avoids passing these data through the command line that git hands to
its shell. git quotes each argument (`sq_quote`), and our arguments are our
own paths.

The predicate:

1. runs the build with `sh -c CMD`. This is **the only exception** to the
   "no shell" rule: `--build` is a command line written by the user for
   their own build (`make -j8 && …`). Running it through `sh` is the
   contract of the option, as `git bisect run` itself does. Nothing else
   (revisions, paths, regex) goes through a shell. If the build fails →
   **125** (git skips the commit);
2. traces the program by calling `run --json` in the same process. The
   output of the program goes to a log, so as not to pollute git's;
3. computes the `diff` key of each event
   (`normalized signature = ok|ERRNO|?`) and applies `--match` (POSIX ERE)
   to it. If there is a match → **1** (bad), and the event is saved for the
   report; otherwise → **0** (good). If the trace is incomplete, or on an
   internal error → **128**, which makes `git bisect run` abort.

`git` is started with `LC_ALL=C` (`proc.c`), and the predicate inherits
this environment. It therefore restores the user's `LC_ALL` before the
build and the trace: without this, the observed behaviour could change, for
example with the opening of `locale-archive`.

### Checked bounds

Before bisecting, the predicate is run on `--bad` (the behaviour must occur
there) then on `--good` (it must not occur there). Without this check, a
wrong regex or swapped bounds would give a meaningless answer. The cost is
two more builds. If a bound is wrong or does not build, the exit status is
1, with an explicit message.

### Reading the result

The text printed by git changes between versions: "is the first bad commit"
in 2.4x, "is the first 'bad' commit" in 2.5x. The first bad commit is
therefore read from `refs/bisect/bad` of the worktree, once
`git bisect run` has ended successfully. Only the "there are only skipped
commits left" case depends on the text, to print the list of candidates
(exit status 1).

### Guaranteed cleanup

The cleanup (`git worktree remove --force`, or failing that `rm -rf`
through `nftw` then `git worktree prune`, then removal of the temporary
directory) is done on all the exit paths. On a signal:

- SIGINT, SIGTERM, SIGHUP and SIGQUIT are caught during the whole lifetime
  of the worktree;
- the children (git, and through it the predicate, `make` and the traced
  program) are started in **their own process group**. The handler sends
  SIGTERM to the whole group, which leaves no orphan build writing to a
  worktree that is being deleted. The tracer uses `PTRACE_O_EXITKILL`, so
  the traced program dies with it. Signals are blocked between `fork()` and
  the publication of the group, so that no signal slips in between;
- after the cleanup, blametrace terminates with the same signal (`raise`),
  as the calling shell expects. The status is 128+N.

A `kill -9` cannot be caught. In that case, the worktree stays in
`$TMPDIR`, and `git worktree prune` removes it once the directory is
deleted.

## Graphical interface

### A separate program

`blametrace-gui` is another binary, so that `blametrace` still depends only
on elfutils, and the Makefile asks pkg-config about GTK only when a GUI
target is built. It shares the trace reader and the comparison of
behaviours with `blametrace` through a static library, `libblametrace.a`,
which contains neither ptrace nor libdw code.

It does not trace: it starts `blametrace run --json --output-fd 3` and
reads the pipe asynchronously. A crash of the interface cannot corrupt a
trace, and what it shows is exactly what the command line records. Stopping
a program sends SIGTERM to `blametrace`; the kernel then kills the traced
processes (`PTRACE_O_EXITKILL`). SIGINT and SIGTERM close the windows of the
GUI, so that the program does not outlive it.

### What is tested, and where

Filters, grouping by commit, excerpts and messages are plain C in
`gui/core/`, covered by `make check` without GTK. `make check-gui` drives the
real widgets under Xvfb. GTK criticals are fatal there and GTK warnings are
failures: a child that does not fit in the smallest window is one.

### Versions

The code targets GTK 4.10 and libadwaita 1.4. `GDK_VERSION_MIN_REQUIRED`
and its libadwaita equivalent silence the deprecations that came later, so
that `-Werror` stays on. Two things depend on the version, at compile time:

- shortcuts: `AdwShortcutsDialog` from libadwaita 1.8, `GtkShortcutsWindow`
  before. `-DBT_OLD_SHORTCUTS` builds the second one with a recent
  libadwaita, to test it;
- scrolling a list to a row, and Tab leaving a list: GTK 4.12.

### Which version of the source

The line number of an event is only right in one version of the file:

- clean work tree: the recorded revision;
- modified work tree: the blamed commit, with the line it had there, since
  local changes may have shifted the lines;
- uncommitted line: the file on disk, the only one that has it.

The title of the excerpt always says which one is shown.

### "Attributed", not "introduced"

The Commits page says that a behaviour is attributed to a commit. The blame
gives the last commit that changed the line, which is not always the one
that introduced the behaviour: only `bisect` can tell.

### File dialogs

`GtkFileDialog` asks the desktop portal when there is one. What GTK 4.24
does when that goes wrong, as observed under Xvfb:

| portal | effect |
|---|---|
| absent, or unable to start | GTK shows its own dialog |
| on another display than the window | the dialog opens there; GTK answers when it is closed |
| refuses the request | GTK never answers |
| reports a failure | same error as when the user closes the dialog |
| does not respond | the window is blocked for 25 s, then GTK shows its own dialog |

An error other than "dismissed" is shown in a toast. **Known limit:** in
the second and third cases the GUI gets no error, and nothing seems to
happen. A timeout would not help: a portal that will never answer cannot be
told from a user who takes their time. Giving the trace on the command line
or dropping it on the window does not use the portal, and
`GDK_DEBUG=no-portals` makes GTK show its own dialog.

### Keyboard focus after loading

When a trace is complete, its first row is selected and gets the focus, so
that the arrow keys work at once. Opening a file shows the Events page. At
the end of a program being run, the page, an event already selected and a
search being typed are left alone.

### Layout

The detail goes below the list when the window is narrower than 1080 px:
this is what the columns, with whole dates, need next to the narrowest
detail. Colours are the named ones of libadwaita, and only mark errors,
added and removed behaviours, the retained frame and the current line. The
style sheet only has the last one.

A hash comes from the trace, which is a file like any other: it is checked
to be hexadecimal before it becomes an argument of git.
