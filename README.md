# blametrace

[![CI](https://github.com/AurumCarlos/blametrace/actions/workflows/ci.yml/badge.svg)](https://github.com/AurumCarlos/blametrace/actions/workflows/ci.yml)

**A `git blame` for the actions of a program.**

![blametrace-gui: opening a trace, the stack, source and blame of a connection, the commits, then the comparison with an older trace](docs/screenshots/gui-demo.gif)

`blametrace` runs a program under `ptrace` and intercepts its important
system calls: opening files, connecting to the network and starting
programs. For each call, it walks up the call stack with libdwfl and keeps
the first frame that belongs to your git repository. It then runs
`git blame` on that line. For each action of the program, you get the line
of code responsible for it and the last commit that changed this line.

```
$ blametrace run -- ./toy
openat("toy.conf", O_RDONLY) = 3  <- config.c:10 load_config()  <- 7f7897e "load config file" (Bob, 2024-03-02)
connect(127.0.0.1:40697) = 0  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
```

[`blametrace-gui`](#graphical-interface) shows the same traces in a window.

Two modes build on these traces:

- **`diff`** compares the *behaviour* of two runs (for example before and
  after a change) and shows, for each new action, the line responsible for
  it and its blame;
- **`bisect`** finds the commit that introduced a behaviour ("since when
  does this program connect to that server?") by driving `git bisect run`
  in a temporary worktree.

Platform: Linux x86-64. Language: C11. Only dependency: elfutils, plus GTK 4
and libadwaita for the optional graphical interface.

---

## Installation

On Arch Linux:

```sh
pacman -S elfutils            # libdw / libdwfl (the only dependency)
pacman -S --needed base-devel git   # gcc, make, pkg-config, git
make                          # builds build/blametrace
```

On Debian or Ubuntu, the packages are `libdw-dev`, `gcc`, `make`,
`pkg-config` and `git`.

The binary is self-contained. Copy `build/blametrace` to a directory of
your `PATH`.

The graphical interface is a separate program, which needs GTK 4 (4.10 or
later) and libadwaita (1.4 or later):

```sh
pacman -S gtk4 libadwaita     # Debian, Ubuntu: libgtk-4-dev libadwaita-1-dev
make gui                      # builds build/blametrace-gui
```

Copy it next to `blametrace`: it runs the one of its own directory, else
the one of the `PATH`.

Tests:

```sh
make check      # unit tests + integration tests
make asan       # same, rebuilt with -fsanitize=address,undefined
make valgrind   # same, with blametrace under valgrind (leaks, memory errors)
make check-gui  # drives the windows of the GUI
```

The tests never access the Internet: the network test connects to a small
server started on 127.0.0.1. `make valgrind` needs `valgrind`, and
`make check-gui` needs a display or `xvfb-run` (Arch package
`xorg-server-xvfb`). The other targets do not need GTK.

**ptrace.** With `kernel.yama.ptrace_scope` set to 0 or 1 (the default on
Arch), a process can trace its descendants, which is enough for
`blametrace`. With 2 or 3, tracing is reserved to root, or impossible.

**Debug information.** An action can only be attributed if the code of your
repository is compiled with `-g`. System libraries do not need symbols:
their frames are only walked through.

---

## Usage

![blametrace in a terminal: run, diff, then bisect](demo/demo.gif)

This demo, [`demo/demo.sh`](demo/demo.sh), plays `run`, `diff` and `bisect`
on a small repository that it rebuilds each time. Replay its recording with
`asciinema play demo/demo.cast`.

All the examples below are real output, obtained on the toy repository of
the tests (`sh tests/fixtures/make_repo.sh /tmp/demo/toy`). It contains
seven commits by five authors. The `toy` program reads a configuration
file, sends metrics to 127.0.0.1, starts a helper program in a child
process and writes a state file from a thread.

### `run`: trace and attribute

```
blametrace run [options] -- program [args...]
```

```
$ cd /tmp/demo/toy && make
$ blametrace run -- ./toy
execve("./toy", ["./toy"]) = 0  <- <no frame in repo>
openat("/etc/ld.so.cache", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
openat("/usr/lib/libc.so.6", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
openat("toy.conf", O_RDONLY) = 3  <- config.c:10 load_config()  <- 7f7897e "load config file" (Bob, 2024-03-02)
connect(127.0.0.1:40697) = 0  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
[pid 28410] execve("/bin/true", ["true", "--from-toy"]) = 0  <- helper.c:11 run_helper()  <- 6008d6e "run helper in child" (Erin, 2024-09-01)
[pid 28410] openat("/etc/ld.so.cache", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
[pid 28410] openat("/usr/lib/libc.so.6", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
[pid 28410] openat("/usr/lib/locale/locale-archive", O_RDONLY|O_CLOEXEC) = -1 ENOENT  <- <no frame in repo>
[pid 28410] openat("/usr/share/locale/locale.alias", O_RDONLY|O_CLOEXEC) = 3  <- <no frame in repo>
[pid 28410] openat("/usr/lib/locale/en_US.UTF-8/LC_IDENTIFICATION", O_RDONLY|O_CLOEXEC) = -1 ENOENT  <- <no frame in repo>
...
[tid 28412] openat("toy.state", O_WRONLY|O_CREAT|O_TRUNC, 0644) = 3  <- worker.c:12 worker_main()  <- ff728b1 "background worker" (Frank, 2025-01-20)
toy: done
```

Each line reads as follows: the decoded call, its result (with the errno
name if it failed), the first frame of the repository (`file:line
function()`), then the commit, its summary, the author and the date. The
`[pid N]` prefix marks a process other than the first one. Here, it is the
child that runs `/bin/true`, whose own actions all come from libc. The
`[tid N]` prefix marks another thread. `<no frame in repo>` means that no
frame of the stack comes from the repository: dynamic loader, libc, or
external program.

The exit status of `blametrace run` is that of the traced program, or
128+N if it was killed by signal N. Usage errors give 2, and internal
errors 255.

| option | effect |
|---|---|
| `--repo DIR` | repository to attribute to (default: that of the current directory) |
| `--rev REV` | revision to blame (default: `HEAD`) |
| `--no-blame` | trace without attribution |
| `--stack` | print the whole symbolized stack of each call |
| `--depth N` | maximum stack depth (default: 64) |
| `--extra` | also trace `unlink*` and `rename*` |
| `--no-seccomp` | stop the program at every system call instead of filtering with seccomp-BPF (slower, without `no_new_privs`) |
| `--json` | JSON Lines output |
| `-o FILE` | write the trace to a file |
| `--output-fd N` | write the trace to the descriptor `N`, already open (3 or more); the traced program does not inherit it |
| `--color auto\|always\|never` | colours (default: only to a terminal; `NO_COLOR` is honoured) |
| `--debuginfod` | let elfutils download symbols (off by default) |

**Full stack**, with `--stack`:

```
connect(127.0.0.1:57033) = 0  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
    #0  0x00007b4db3322cd0 connect (libc.so.6)
    #1  0x0000622de58c24b0 send_metrics at /tmp/demo/toy/net.c:23
    #2  0x0000622de58c23b4 main at /tmp/demo/toy/main.c:22
    #3  0x00007b4db3227781 ?? (libc.so.6)
    #4  0x00007b4db32278b9 __libc_start_main (libc.so.6)
    #5  0x0000622de58c2195 _start (toy)
```

Frame #0 is in libc, so the retained frame is #1, the first one that comes
from the repository.

**Modified work tree.** The blame applies to the current content of the
files (`git blame --contents`): a modified, uncommitted line is reported as
such, and lines that moved are still attributed to their original commit.

```
$ sed -i 's/toy.conf/toy.ini/' config.c && make
$ blametrace run -- ./toy
blametrace: warning: the work tree of /tmp/demo/toy differs from ff728b1: modified lines are reported as "Not Committed Yet"
openat("toy.ini", O_RDONLY) = -1 ENOENT  <- config.c:10 load_config()  <- Not Committed Yet
```

**Stripped binary.** The program is still traced, but its frames cannot be
attributed:

```
blametrace: warning: /tmp/demo/toy-stripped has no debug information (stripped?): its frames cannot be attributed
```

### JSON output

`--json` writes one object per line: a `meta` record at the start, an
`event` for each system call, and an `exit` at the end. Example (the stack
is shortened here):

```json
{"type":"meta","format":1,"argv":["./toy"],"repo":"/tmp/demo/toy","commit":"ff728b1c391db99953b61a32bdfda776d5a8d555","dirty":false,"start":"2026-12-17T22:57:16.132624Z"}
{"type":"event","seq":5,"time":"2026-12-17T22:57:16.141282Z","pid":28162,"tid":28162,"syscall":"connect","call":"connect(127.0.0.1:57033)","signature":"connect(127.0.0.1:57033)","args":[{"name":"sockfd","type":"fd","value":3},{"name":"addr","type":"sockaddr","value":{"family":"AF_INET","address":"127.0.0.1","port":57033}},{"name":"addrlen","type":"int","value":16}],"ret":0,"errno":null,"flags":[],"stack":[{"pc":"0x7f7acbd22cd0","module":"/usr/lib/libc.so.6","function":"connect","file":null,"line":null},{"pc":"0x64c8cc6174b0","module":"/tmp/demo/toy/toy","function":"send_metrics","file":"/tmp/demo/toy/net.c","line":23}, ...],"frame":1,"location":{"file":"net.c","line":23,"function":"send_metrics"},"blame":{"commit":"be2a798a51051e3cbee5c9cf521a2da9b14712bb","uncommitted":false,"boundary":false,"author":"Carol","author_mail":"<carol@example.com>","author_time":1718442000,"author_tz":"+0200","date":"2024-06-15","summary":"add telemetry","orig_file":"net.c","orig_line":23}}
{"type":"exit","status":0}
```

A path that is not valid UTF-8 keeps its bytes: an invalid byte `XX` is
written `\udcXX` ("surrogateescape"). The full format is described in
[docs/DESIGN.md](docs/DESIGN.md#json-lines-output).

### `diff`: what changed in the behaviour

```
blametrace diff [options] A.jsonl B.jsonl
```

Before the "add telemetry" commit (tag `fixbuild`) and on `main`:

```
$ git checkout fixbuild && make && blametrace run --json -o old.jsonl -- ./toy
$ git checkout main     && make && blametrace run --json -o new.jsonl -- ./toy
$ blametrace diff old.jsonl new.jsonl
+ connect(127.0.0.1:<eport>) = ok  <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
+ execve("/bin/true", ["true", "--from-toy"]) = ok  <- helper.c:11 run_helper()  <- 6008d6e "run helper in child" (Erin, 2024-09-01)
+ openat("/usr/lib/locale/locale-archive", O_RDONLY|O_CLOEXEC) = ENOENT  <- <no frame in repo>
+ openat("/usr/share/locale/locale.alias", O_RDONLY|O_CLOEXEC) = ok  <- <no frame in repo>
+ openat("/usr/lib/locale/en_US.UTF-8/LC_IDENTIFICATION", O_RDONLY|O_CLOEXEC) = ENOENT  <- <no frame in repo>
...
+ openat("toy.state", O_WRONLY|O_CREAT|O_TRUNC, 0644) = ok  <- worker.c:12 worker_main()  <- ff728b1 "background worker" (Frank, 2025-01-20)
11 added, 0 removed
```

Three behaviours are new: the connection, the start of `/bin/true` and the
state file. Each one is attributed to the commit of its line, from the
blame of trace B. This commit is not always the one that introduced the
behaviour: for that, use `bisect` (see [the curl
example](#real-world-example)). The `locale` lines come from `/bin/true`
itself, hence `<no frame in repo>`. Between `fixbuild` and `telemetry`, the
only difference is the `connect` (checked by the `t_diff.sh` test).

The two runs used different ports, but the `connect` appears only once: it
is **normalized**. Each event is reduced to a key, made of its normalized
signature and its result (`ok`, the errno name, or `?`). A different key is
a different behaviour. The order of the events and their number of
occurrences are not.

| default normalization | example |
|---|---|
| file descriptors (other than `AT_FDCWD`) | `openat(<fd>, "x", O_RDONLY)` |
| PIDs in `/proc` | `/proc/1234/status` → `/proc/<pid>/status` |
| names in `/tmp`, `/var/tmp` | `/tmp/tmp.Ab12Cd/x` → `/tmp/<tmp>/x` |
| ephemeral ports (32768–65535) in `connect` | `127.0.0.1:47523` → `127.0.0.1:<eport>` |

| option | effect |
|---|---|
| `--rule 'REGEX=>REMPL'` | additional rule (POSIX ERE, `\1`..`\9`), repeatable |
| `--rules FILE` | one rule per line, `#` for comments |
| `--no-default-rules` | turn off the default rules |
| `--ignore-result` | compare only the calls, not whether they succeed or fail |
| `--json` | one JSON line per difference |

Exit status: 0 if the behaviours are identical, 1 if there are differences,
2 on error. The summary is written to stderr.

### `bisect`: since when?

```
blametrace bisect --good REV --bad REV --match ERE [--build CMD] [options] -- program [args...]
```

```
$ blametrace bisect --good skeleton --bad main --build make --match '^connect\(' -- ./toy
bisect: checking --bad main and --good skeleton
bisect: ff728b1 present: connect(127.0.0.1:<eport>) = ok
bisect: 4fe68a4 absent
bisect: 997b69f absent
bisect: 6008d6e present: connect(127.0.0.1:<eport>) = ok
bisect: be2a798 present: connect(127.0.0.1:<eport>) = ok
first bad commit: be2a798a51051e3cbee5c9cf521a2da9b14712bb
    add telemetry
    Carol <carol@example.com>, 2024-06-15
behaviour: connect(127.0.0.1:57033)
    <- net.c:23 send_metrics()  <- be2a798 "add telemetry" (Carol, 2024-06-15)
```

`--match` is a POSIX extended regex, applied to the key used by `diff`, for
example `connect(127.0.0.1:<eport>) = ok`. A regex on the key can therefore
also target a failure: `'^openat\("toy\.conf".* = ENOENT$'`.

How it works:

1. `git worktree add` in a temporary directory. Your checkout, your HEAD
   and your uncommitted files are never touched.
2. Check of the bounds: the behaviour must occur at `--bad` and not at
   `--good`. Otherwise the exit status is 1, with a clear message.
3. `git bisect run blametrace __bisect-step CONFIG`. For each commit, the
   predicate runs `sh -c "$BUILD"` in the worktree (a failure returns
   **125**, and git skips the commit), then traces the program and searches
   for the regex. It returns 1 if the behaviour is present, 0 if it is
   absent.
4. The worktree and the temporary directory are **always** removed, even on
   Ctrl-C or SIGTERM. The processes it started (git, build, traced program)
   are stopped first.

The program is started from the directory of the worktree that corresponds
to the current directory. Exit status: 0 if the commit is found, 1 if there
is no answer (wrong bounds, or only commits that do not build), 2 for a
usage error.

---

## Graphical interface

```
blametrace-gui [TRACE.jsonl...]
```

It opens the traces written by `blametrace run --json -o FILE`:

- `blametrace-gui file.jsonl` opens one directly (several files: one window
  each);
- `Ctrl+O` asks for a file;
- a `.jsonl` file dragged from a file manager can be dropped on the window.

It can also run a program and show its events as they happen. It does not
trace anything itself: it starts `blametrace` and reads its JSON output.

- **Events** lists the system calls, with the arguments, the stack, the
  blame and the source of the selected one. The source is shown in the
  version the line number refers to, and its title says which. Search
  filters by text, system call, result and author; filters stay active when
  the search bar is closed, and the status bar says so.
- **Commits** lists the commits that the behaviours are attributed to,
  newest first. As in the text output, this is the last commit that changed
  the line, not always the one that introduced the behaviour. Activating a
  behaviour goes to its first event.
- **Diff** compares two traces as `blametrace diff` does, with the default
  normalizations.

A banner reports what makes a trace incomplete or its attribution
doubtful: io_uring, a modified work tree, a program without debug
information.

| shortcut | action |
|---|---|
| `Ctrl+O` | open a trace |
| `Ctrl+R` | run a program |
| `Ctrl+.` | stop the program |
| `Ctrl+F` | search and filter (`Esc` closes the bar) |
| `Alt+1`, `Alt+2`, `Alt+3` | Events, Commits, Diff |
| `Ctrl+?` | list of the shortcuts |
| `Ctrl+W` | close the window |

`bisect`, `--rule` and the other options of `run` are only available on the
command line. The trace of a program run from the GUI is not saved.

The recording at the top of this page is made by
[`demo/gui-demo.sh`](demo/gui-demo.sh), which needs `xvfb-run`, `xdotool` and
`ffmpeg`.

---

## Screenshots

Events, dark style:

![Events of a trace, with the stack, the blame and the source of the selected one (dark style)](docs/screenshots/events.png)

Commits, light style:

![Commits of a trace, with the behaviours attributed to each (light style)](docs/screenshots/commits.png)

---

## Real-world example

curl, built from its official repository (HTTP only, without TLS,
`-g -fno-omit-frame-pointer`), queries a local server. Extract of the trace
of **curl 8.24.0**, without the libraries and locales (the paths in the
commands are shortened):

```
$ blametrace run --repo ~/curl -- ./curl -s -o /tmp/out http://127.0.0.1:36293/
openat("/root/rw/home/.curlrc", O_RDONLY) = -1 ENOENT  <- src/tool_findfile.c:74 checkhome()  <- 9678ff5 "build: avoid overriding system `open` and `stat` symbols" (Viktor Szakats, 2025-09-30)
openat("/etc/passwd", O_RDONLY|O_CLOEXEC) = 3  <- src/tool_findfile.c:141 findfile()  <- 2be1aa6 "tool_findfile: search for a file in the homedir" (Daniel Stenberg, 2021-11-19)
connect(127.0.0.1:36293) = -1 EINPROGRESS  <- lib/cf-socket.c:1477 do_connect()  <- aa1a153 "lib: fix unity builds with BearSSL, MSH3, Quiche, OmniOS" (Viktor Szakats, 2024-09-06)
openat("/tmp/out", O_WRONLY|O_CREAT|O_TRUNC, 0666) = 7  <- src/tool_cb_wrt.c:88 tool_create_output_file()  <- 20142f5 "build: avoid overriding system symbols for fopen functions" (Viktor Szakats, 2025-09-14)
```

Between **curl 7.81.0 and 7.82.0**, there is a single difference in
behaviour: curl looks for one more configuration file.

```
$ blametrace diff 7_81_0.jsonl 7_82_0.jsonl
+ openat("/root/rw/home/.config/curlrc", O_RDONLY) = ENOENT  <- src/tool_findfile.c:77 checkhome()  <- 2be1aa6 "tool_findfile: search for a file in the homedir" (Daniel Stenberg, 2021-11-19)
1 added, 0 removed
$ blametrace bisect --good curl-7_81_0 --bad curl-7_82_0 --build "sh build.sh" \
    --match '^openat\(.*/\.config/' -- ./bld/src/curl -s -o /tmp/out http://127.0.0.1:36293/
...
first bad commit: 764e4f066d5719e68fa0d6b0b0d9efa0625c5c15
    tool_findfile: check ~/.config/curlrc too
...
```

The two answers differ, and this is expected. The blame names the last
commit that touched the line of the `open()`. That line did not change: it
is the list of paths to try that got longer. `bisect` finds the commit that
really introduced the behaviour (here in 1 min 52 s, with ten builds of
curl).

---

## Performance

`blametrace` installs a seccomp-BPF filter in the traced program: the
kernel stops it only on the traced calls, and the rest runs at normal
speed. `--no-seccomp` keeps the old mode, which stops the program at the
entry and exit of every system call. Both modes produce the same trace
(checked by `t_seccomp.sh`).

Measured with `make bench`: 200,000 `read` of 16 bytes, 200,000 `getpid`
and 100 `openat`, of which only the `openat` are traced.

| mode | median of 7 runs | relative to native |
|---|---|---|
| untraced | 35.9 ms | ×1.0 |
| `--no-seccomp` | 21,585.6 ms | ×602 |
| seccomp-BPF (default) | 56.0 ms | ×1.6 |

Conditions: i7-12650H, Arch Linux under **WSL2** (kernel 6.6.87.2), with
`--no-blame`. This program is an extreme case, because it does nothing but
system calls. The cost of a ptrace stop also depends a lot on the machine:
the ratios will be different on native Linux.

---

## Architecture

```
run:     program
           -> tracer        ptrace: syscall entries/exits, threads, fork, exec
           -> syscalls      table of traced calls + decode (memory of the traced process)
           -> unwind        call stack with libdwfl
           -> symbolize     address -> function, file:line (DWARF, cache)
           -> attrib        first frame whose file is in the repository
           -> blame         git blame --porcelain (fork/execvp, cache)
           -> output        text or JSON Lines

diff:    A.jsonl, B.jsonl -> json -> normalize -> sets of keys -> +/- (blame of B)

bisect:  temporary worktree -> git bisect run -> blametrace __bisect-step
                                                 (build, run --json, --match)

gui:     blametrace run --json --output-fd 3 -> pipe -> trace -> gui/core -> gui/ui
```

One `.h` per module in `include/`, the implementation in `src/`:

| module | role |
|---|---|
| `tracer` | `ptrace` loop: fork/TRACEME/exec, options, syscall entries/exits through `PTRACE_GET_SYSCALL_INFO`, threads, fork/vfork/clone, exec, signals |
| `syscalls` | table of the traced calls (open, openat, connect, execve, execveat; with `--extra`: unlink*, rename*) and description of their arguments |
| `seccomp` | seccomp-BPF filter generated from the table of `syscalls`, to stop only on the traced calls |
| `decode` | reading the memory of the traced process (`process_vm_readv`): strings, argv, IPv4/IPv6/unix `sockaddr`, `open` flags, errno names |
| `event` | event (arguments, return value, stack, blame), text and normalized forms |
| `unwind` | one libdwfl session per process (`dwfl_linux_proc_attach`), modules reloaded after an exec or a dlopen |
| `symbolize` | address → function, file, line; cache keyed by (build-id, address); canonical paths |
| `attrib` | choice of the first frame whose source file is in the repository |
| `blame` | `git blame --porcelain -L n,n --contents`, porcelain parser, cache, detection of a modified tree |
| `proc` | running `git` without a shell: `fork`/`execvp`, pipes, `poll`, process groups |
| `output` | text (colours, `--stack`) and JSON Lines rendering |
| `json` | JSON writer and reader (surrogateescape for non-UTF-8 bytes) |
| `normalize` | `REGEX=>REMPL` rules in POSIX ERE |
| `trace` | JSON Lines trace read piece by piece, in memory |
| `behaviour` | behaviour keys, sets of behaviours and their comparison |
| `diff` | the `diff` subcommand: reading, comparing, printing |
| `bisect` | worktree, predicate, check of the bounds, guaranteed cleanup |
| `cli`, `main` | options and subcommands |
| `common`, `strmap` | errors, allocation, dynamic strings, hash table |

The graphical interface is in `gui/`. `gui/core/` has what does not need
GTK (filters, grouping by commit, source excerpts, banner and descriptions)
and is tested by `make check`; `gui/ui/` has the widgets.

The technical choices, the rejected options and the reasons are in
[docs/DESIGN.md](docs/DESIGN.md).

**Security.** `blametrace` never goes through a shell for its own commands:
`git` is started with `fork` and `execvp`, and the arguments are passed as
they are. Revisions are checked with `rev-parse --verify --end-of-options`,
so a revision cannot look like an option. The only exception is
`bisect --build`, which is by definition a command line written by the
user, run with `sh -c`.

**Tests.**

- `tests/unit/`: decoding of arguments and `sockaddr`, memory reads, the
  seccomp filter, normalization, porcelain parser, dates, JSON, hash table
  and canonical paths of symbols.
- `tests/integration/`: tracing, stack unwinding (PIE, non-PIE, threads,
  stripped, symbolic links), attribution and blame (modified tree, other
  revision, other repository), JSON, seccomp and ptrace modes, io_uring
  warning, diff, bisect (including interruption), demo script.
- `tests/gui/`: the real windows under Xvfb, on traces of the toy
  repository; a GTK warning is a failure. `BT_SHOTS=DIR make check-gui`
  also writes screenshots in light and dark style.
- The CI runs `make check`, `make asan` and `make valgrind` on Ubuntu, and
  `make check` in an Arch Linux container. It builds and tests the GUI in
  an Arch Linux container and on Ubuntu 24.04.

---

## Known limits

- **x86-64 only.** 32-bit (`int 0x80`) and x32 calls are ignored, with a
  warning.
- **Debug information is required.** A stripped binary is traced, but its
  frames cannot be attributed: a warning says so. With `-O2`, an inlined
  function is attributed to the line of its body, but the name shown is
  that of the function that calls it. A frame may be missing after a tail
  call optimization.
- **Compiled languages only.** For Python, Node, the JVM, etc., the native
  stack shows the interpreter and not your code.
- **Traced calls.** Only `open`, `openat`, `connect`, `execve` and
  `execveat` are traced, plus `unlink*` and `rename*` with `--extra`.
  `openat2`, `sendto`, `bind`, `accept`, etc. are not.
- **io_uring.** I/O submitted through an io_uring ring (including opens and
  connections) escapes `ptrace`. blametrace reports it once per process, at
  the first `io_uring_setup`: a warning on stderr, and a `"type":"warning"`
  record in JSON.
- **Attribution heuristic.** The blamed frame is the repository frame
  closest to the call. If your code goes through an internal *wrapper* (for
  example `xopen()`), all the opens are attributed to the wrapper. There is
  no option to skip it yet.
- **Cost.** By default, a seccomp-BPF filter stops the program only on the
  traced calls (see [Performance](#performance)). Each traced call still
  costs two stops and one stack unwinding.
- **ptrace.** A program that is already traced, or that uses `ptrace`
  itself (debuggers, sandboxes), cannot be traced. The seccomp filter
  requires `no_new_privs`: setuid executables (`sudo`, `ping`…) do not get
  their privileges, even if blametrace is run by root (except with
  `--no-seccomp`). Without `PTRACE_SEIZE`, a `SIGSTOP` or a Ctrl-Z sent to
  the traced program does not really suspend it (see DESIGN.md).
- **Containers.** If a seccomp filter already in place (Docker's default
  profile, for example) refuses a call, that attempt does not appear in the
  trace. It does with `--no-seccomp`.
- **Blame and origin.** The blame gives the last commit that changed the
  line. After a rename or a style change, it is not the one that introduced
  the behaviour; `bisect` answers that question.
- **Blame.** The blame applies to the recorded revision (`HEAD` or `--rev`)
  and to the current content of the files. Code generated outside the
  repository, or compiled from another directory, is not attributed.
  Submodules are not supported: the blame runs in the main repository,
  which does not know their content line by line.
- **diff.** The comparison works on sets of keys: a simple reordering, or a
  call repeated more often, does not show up. The default normalizations
  cover only the common cases; a build directory that changes from one run
  to the next needs a `--rule`.
- **bisect.** Each commit is rebuilt in a worktree under `$TMPDIR`. The
  build must therefore work from a fresh checkout, and build time
  dominates. After a `kill -9` of blametrace, a worktree may remain:
  `git worktree prune` removes it once the temporary directory is deleted.
- **GUI.** A trace is kept in memory: about 0.9 GB for 100,000 events. It
  has only been tested under Xvfb.
- **debuginfod.** It is off by default, so that no network access happens
  silently. `--debuginfod` allows it, to symbolize system libraries without
  debug packages.

---

## Licence

[MIT](LICENSE).
