#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <string.h>
#include "nfsd.h"

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} buffer;

static int send_all(int sock, const char *buf, size_t len);
static void buf_init(buffer *b);
static void buf_free(buffer *b);
static void buf_append(buffer *b, const char *src, size_t n);
static void buf_consume(buffer *b, size_t n);

void make_error(response *resp, const char *code);

static void buf_init(buffer *b)
{
    b->cap = 4096;
    b->len = 0;
    b->data = malloc(b->cap);

    if (!b->data) {
        perror("malloc");
        exit(1);
    }
}

static void buf_free(buffer *b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void buf_append(buffer *b, const char *src, size_t n)
{
    if (n > SIZE_MAX - b->len) {
        fprintf(stderr, "input buffer too large\n");
        exit(1);
    }

    size_t needed = b->len + n;

    if (needed > b->cap) {
        while (b->cap < needed) {

            if (b->cap > SIZE_MAX / 2) {
                b->cap = needed;
                break;
            }

            b->cap *= 2;
        }

        char *p = realloc(b->data, b->cap);

        if (!p) {
            perror("realloc");
            exit(1);
        }

        b->data = p;
    }

    memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void buf_consume(buffer *b, size_t n)
{
    if (n > b->len) {
        n = b->len;
    }

    memmove(b->data, b->data + n, b->len - n);
    b->len -= n;
}

static int send_all(int sock, const char *buf, size_t len)
{
    size_t sent = 0;

    while (sent < len) {

        ssize_t n = send(sock,
                         buf + sent,
                         len - sent,
                         MSG_NOSIGNAL);

        if (n < 0) {

            if (errno == EINTR) {
                continue;
            }

            return -1;
        }

        if (n == 0) {
            return -1;
        }

        sent += (size_t)n;
    }

    return 0;
}

void make_error(response *resp, const char *code)
{
    resp->data = malloc(7);

    if (!resp->data) {
        perror("malloc");
        exit(1);
    }

    snprintf(resp->data, 7, "ER|%s|", code);
    resp->len = 6;
}

void *client_thread(void *arg)
{
    int sock = *(int *)arg;
    free(arg);

    buffer in;
    buf_init(&in);

    client_files *cf = files_client_new();

    int bad = 0;
    int send_failed = 0;

    char chunk[4096];
    ssize_t n;

    while (!bad && !send_failed) {

        n = read(sock, chunk, sizeof chunk);

        if (n < 0) {

            if (errno == EINTR) {
                continue;
            }

            break;
        }

        if (n == 0) {
            break;
        }

        buf_append(&in, chunk, (size_t)n);

        for (;;) {

            request req;
            size_t used;

            int r = parse_request(in.data,
                                  in.len,
                                  &req,
                                  &used);

            if (r == PARSE_INCOMPLETE) {
                break;
            }

            if (r == PARSE_BAD) {

                response resp;

                make_error(&resp, "01");

                if (send_all(sock,
                             resp.data,
                             resp.len) < 0) {
                    send_failed = 1;
                }

                free(resp.data);

                bad = 1;
                break;
            }

            response resp;

            handle_request(cf,
                           &req,
                           &resp);

            if (send_all(sock,
                         resp.data,
                         resp.len) < 0) {
                send_failed = 1;
            }

            free(resp.data);

            request_free(&req);

            buf_consume(&in, used);

            if (send_failed) {
                break;
            }
        }
    }

    files_client_free(cf);

    buf_free(&in);

    close(sock);

    return NULL;
}
