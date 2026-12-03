#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "nfsd.h"
#include <signal.h>

void *client_thread(void *arg);   /* defined in net.c */

static int open_listener(int port)
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) { perror("socket"); exit(1); }

    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port);

    if (bind(sock, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind"); exit(1);
    }
    if (listen(sock, 16) < 0) { perror("listen"); exit(1); }
    return sock;
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    
    if (argc != 3) {
        fprintf(stderr, "usage: %s port directory\n", argv[0]);
        return 1;
    }
    int port = atoi(argv[1]);
    files_init(argv[2]);

    int listener = open_listener(port);

    for (;;) {
        int client = accept(listener, NULL, NULL);
        if (client < 0) { perror("accept"); continue; }

        int *arg = malloc(sizeof *arg);
        *arg = client;

        pthread_t tid;
        if (pthread_create(&tid, NULL, client_thread, arg) != 0) {
            perror("pthread_create");
            close(client);
            free(arg);
            continue;
        }
        pthread_detach(tid);
    }
}