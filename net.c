#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "nfsd.h"
#include <errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <string.h>

typedef struct {
    char  *data;    /* heap storage */
    size_t len;     /* bytes currently stored */
    size_t cap;     /* bytes allocated */
} buffer;

static int send_all(int sock, const char *buf, size_t len);
static void buf_init(buffer *b);
static void buf_free(buffer *b);
static void buf_append(buffer *b, const char *src, size_t n);
static void buf_consume(buffer *b, size_t n);
void make_error(response *resp, const char *code);

static void buf_init(buffer *b)
{
    b->cap  = 4096;
    b->len  = 0;
    b->data = malloc(b->cap);
    if (!b->data) { perror("malloc"); exit(1); }
}

static void buf_free(buffer *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

/* Append n bytes, growing if needed. */
static void buf_append(buffer *b, const char *src, size_t n)
{
    if (b->len + n > b->cap) {
        while (b->len + n > b->cap)
            b->cap *= 2;
        char *p = realloc(b->data, b->cap);
        if (!p) { perror("realloc"); exit(1); }
        b->data = p;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

/* Remove the first n bytes (they've been consumed), shifting the rest down. */
static void buf_consume(buffer *b, size_t n)
{
    memmove(b->data, b->data + n, b->len - n);
    b->len -= n;
}

/* Send exactly len bytes. Returns 0 on success, -1 on error. */
static int send_all(int sock, const char *buf, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(sock, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;   /* interrupted by a signal: retry */
            return -1;                      /* real error (client gone, etc.) */
        }
        sent += n;
    }
    return 0;
}

void make_error(response *resp, const char *code)
{
    /* "ER|" + 2-digit code + "|" = 6 bytes */
    resp->data = malloc(7);
    if (!resp->data) { perror("malloc"); exit(1); }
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

    while (!bad && !send_failed && (n = read(sock, chunk, sizeof chunk)) > 0) {
        buf_append(&in, chunk, n);

        for (;;) {
            request req;
            size_t used;
            int r = parse_request(in.data, in.len, &req, &used);

            if (r == PARSE_INCOMPLETE) break;

            if (r == PARSE_BAD) {
                response resp;
                make_error(&resp, "01");
                send_all(sock, resp.data, resp.len);
                free(resp.data);
                bad = 1;
                break;
            }

            /* PARSE_OK: hand it to the file service */
            response resp;
            handle_request(cf, &req, &resp);
            if (send_all(sock, resp.data, resp.len) < 0)
                send_failed = 1;
            free(resp.data);

            request_free(&req);
            buf_consume(&in, used);

            if (send_failed) break;
        }
    }

    files_client_free(cf);    /* release every lock this client held */
    buf_free(&in);
    close(sock);
    return NULL;
}