#!/bin/sh
# make_repo.sh DIR - create a toy C project in DIR whose history has one
# commit per behaviour, each by a different author at a fixed date, so that
# commit hashes are reproducible. Every commit is tagged:
#
#   skeleton   Alice  initial skeleton (signal handler, exit code)
#   config     Bob    open("toy.conf")                       config.c
#   wip        Dave   broken build (missing semicolon)
#   fixbuild   Dave   fix build
#   telemetry  Carol  connect(127.0.0.1:$TOY_PORT)           net.c
#   helper     Erin   fork + execve("/bin/true")             helper.c
#   worker     Frank  thread doing open("toy.state", O_CREAT) worker.c
set -eu

dest=${1:?usage: make_repo.sh DIR}
mkdir -p "$dest"
cd "$dest"
git init -q -b main .

commit() { # NAME DATE MESSAGE TAG
    lower=$(printf '%s' "$1" | tr 'A-Z' 'a-z')
    git add -A
    GIT_AUTHOR_NAME=$1 GIT_AUTHOR_EMAIL=$lower@example.com GIT_AUTHOR_DATE=$2 \
    GIT_COMMITTER_NAME=$1 GIT_COMMITTER_EMAIL=$lower@example.com GIT_COMMITTER_DATE=$2 \
        git -c commit.gpgsign=false commit -q -m "$3"
    git tag "$4"
}

add_call() { # insert a call in main() before the end-of-features marker
    sed -i "/end of features/i\\    $1" main.c
}

add_decl() {
    sed -i "/endif/i\\$1" toy.h
}

# --- skeleton ---------------------------------------------------------
printf 'CC ?= cc\nCFLAGS ?= -g -O0\n\ntoy: *.c toy.h\n\t$(CC) $(CFLAGS) -pthread -o toy *.c\n' > Makefile
printf 'toy\ntoy.state\n' > .gitignore
cat > toy.h <<'EOF'
#ifndef TOY_H
#define TOY_H
#endif
EOF
cat > main.c <<'EOF'
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include "toy.h"

static volatile sig_atomic_t got_usr1;

static void on_usr1(int sig)
{
    (void)sig;
    got_usr1 = 1;
}

int main(void)
{
    signal(SIGUSR1, on_usr1);
    raise(SIGUSR1);
    if (!got_usr1)
        return 3; /* the signal was swallowed */
    /* end of features */
    puts("toy: done");
    const char *code = getenv("TOY_EXIT");
    return code ? atoi(code) : 0;
}
EOF
commit Alice "2024-01-10T09:00:00+01:00" "initial skeleton" skeleton

# --- config -----------------------------------------------------------
cat > config.c <<'EOF'
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include "toy.h"

void load_config(void)
{
    const char *path = getenv("TOY_CONF");
    int fd = open(path ? path : "toy.conf", O_RDONLY);
    if (fd >= 0)
        close(fd);
}
EOF
add_decl "void load_config(void);"
add_call "load_config();"
commit Bob "2024-03-02T14:30:00+01:00" "load config file" config

# --- broken build, then fixed ----------------------------------------
cat > reload.c <<'EOF'
#include "toy.h"

void reload_config(void)
{
    load_config()
}
EOF
commit Dave "2024-04-20T18:00:00+02:00" "WIP: config reload" wip
sed -i 's/load_config()$/load_config();/' reload.c
commit Dave "2024-04-21T10:00:00+02:00" "fix build" fixbuild

# --- telemetry --------------------------------------------------------
cat > net.c <<'EOF'
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "toy.h"

void send_metrics(void)
{
    const char *port = getenv("TOY_PORT");
    if (!port)
        return;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)atoi(port));
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&sa, sizeof sa) == 0)
        (void)!write(s, "metrics\n", 8);
    close(s);
}
EOF
add_decl "void send_metrics(void);"
add_call "send_metrics();"
commit Carol "2024-06-15T11:00:00+02:00" "add telemetry" telemetry

# --- helper process ---------------------------------------------------
cat > helper.c <<'EOF'
#include <sys/wait.h>
#include <unistd.h>

#include "toy.h"

void run_helper(void)
{
    pid_t pid = fork();
    if (pid == 0) {
        char *const args[] = {"true", "--from-toy", NULL};
        execv("/bin/true", args);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}
EOF
add_decl "void run_helper(void);"
add_call "run_helper();"
commit Erin "2024-09-01T08:15:00+02:00" "run helper in child" helper

# --- worker thread ----------------------------------------------------
cat > worker.c <<'EOF'
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include "toy.h"

static pthread_t worker;

static void *worker_main(void *arg)
{
    (void)arg;
    int fd = open("toy.state", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        (void)!write(fd, "ok\n", 3);
        close(fd);
    }
    return NULL;
}

void start_worker(void)
{
    pthread_create(&worker, NULL, worker_main, NULL);
}

void join_worker(void)
{
    pthread_join(worker, NULL);
}
EOF
add_decl "void start_worker(void);"
add_decl "void join_worker(void);"
add_call "start_worker();"
add_call "join_worker();"
commit Frank "2025-01-20T16:45:00+01:00" "background worker" worker
