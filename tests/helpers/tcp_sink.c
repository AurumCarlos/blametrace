/* tcp_sink PORTFILE - listen on 127.0.0.1 (ephemeral port), write the port
 * number to PORTFILE, then accept and drain connections until killed.
 * Used by the integration tests: the toy program connects here, so the
 * tests never touch the network beyond the loopback interface. */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: tcp_sink PORTFILE\n");
        return 2;
    }
    alarm(300); /* never outlive a stuck test run */
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof sa;
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(s, 16) < 0 ||
        getsockname(s, (struct sockaddr *)&sa, &len) < 0) {
        perror("bind/listen");
        return 1;
    }
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s.tmp", argv[1]);
    FILE *f = fopen(tmp, "w");
    if (!f || fprintf(f, "%u\n", (unsigned)ntohs(sa.sin_port)) < 0 || fclose(f) != 0 ||
        rename(tmp, argv[1]) < 0) {
        perror("portfile");
        return 1;
    }
    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) {
            if (errno == EINTR)
                continue;
            perror("accept");
            return 1;
        }
        char buf[256];
        while (read(c, buf, sizeof buf) > 0)
            ;
        close(c);
    }
}
