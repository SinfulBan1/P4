#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <signal.h>
#include <errno.h>

#include "nfsd.h"

void *client_thread(void *arg);

static int open_listener(int port)
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);

    if (sock < 0) {
        perror("socket");
        exit(1);
    }

    int yes = 1;

    if (setsockopt(sock,
                   SOL_SOCKET,
                   SO_REUSEADDR,
                   &yes,
                   sizeof yes) < 0) {
        perror("setsockopt");
        close(sock);
        exit(1);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);

    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((unsigned short)port);

    if (bind(sock,
             (struct sockaddr *)&addr,
             sizeof addr) < 0) {

        perror("bind");
        close(sock);
        exit(1);
    }

    if (listen(sock, 16) < 0) {
        perror("listen");
        close(sock);
        exit(1);
    }

    return sock;
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);

    if (argc != 3) {
        fprintf(stderr,
                "usage: %s port directory\n",
                argv[0]);
        return 1;
    }

    char *end;
    errno = 0;

    long port_value = strtol(argv[1],
                             &end,
                             10);

    if (errno != 0 ||
        *argv[1] == '\0' ||
        *end != '\0' ||
        port_value < 1 ||
        port_value > 65535) {

        fprintf(stderr,
                "invalid port: %s\n",
                argv[1]);

        return 1;
    }

    int port = (int)port_value;

    files_init(argv[2]);

    int listener = open_listener(port);

    for (;;) {

        int client = accept(listener,
                            NULL,
                            NULL);

        if (client < 0) {

            if (errno == EINTR) {
                continue;
            }

            perror("accept");
            continue;
        }

        int *arg = malloc(sizeof *arg);

        if (!arg) {
            perror("malloc");
            close(client);
            continue;
        }

        *arg = client;

        pthread_t tid;

        int err = pthread_create(&tid,
                                 NULL,
                                 client_thread,
                                 arg);

        if (err != 0) {

            fprintf(stderr,
                    "pthread_create: %s\n",
                    strerror(err));

            close(client);
            free(arg);

            continue;
        }

        err = pthread_detach(tid);

        if (err != 0) {
            fprintf(stderr,
                    "pthread_detach: %s\n",
                    strerror(err));
        }
    }

    close(listener);

    return 0;
}
