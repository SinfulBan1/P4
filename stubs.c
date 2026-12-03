#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
#include "nfsd.h"

typedef struct open_file {
    int client_fd;
    int real_fd;
    char mode;
    char *name;
    struct open_file *next;
} open_file;

typedef struct file_state {
    char *name;
    int readers;
    int writer;
    struct file_state *next;
} file_state;

struct client_files {
    open_file *head;
};

static char *served_dir = NULL;
static file_state *global_files = NULL;
static pthread_mutex_t files_mutex = PTHREAD_MUTEX_INITIALIZER;

static void set_ok(response *resp)
{
    resp->data = strdup("OK|");
    if (!resp->data) {
        perror("strdup");
        exit(1);
    }
    resp->len = 3;
}

static void set_error(response *resp, const char *code)
{
    resp->data = malloc(7);
    if (!resp->data) {
        perror("malloc");
        exit(1);
    }

    snprintf(resp->data, 7, "ER|%s|", code);
    resp->len = 6;
}

static void set_text(response *resp, const char *data, size_t len)
{
    char header[64];
    int header_len = snprintf(header, sizeof header, "TX|%zu|", len);

    if (header_len < 0) {
        set_error(resp, "00");
        return;
    }

    resp->len = (size_t)header_len + len + 1;
    resp->data = malloc(resp->len);
    if (!resp->data) {
        perror("malloc");
        exit(1);
    }

    memcpy(resp->data, header, (size_t)header_len);
    if (len > 0) {
        memcpy(resp->data + header_len, data, len);
    }
    resp->data[header_len + len] = '|';
}

static char *make_path(const char *name)
{
    size_t dlen = strlen(served_dir);
    size_t nlen = strlen(name);
    int need_slash = dlen > 0 && served_dir[dlen - 1] != '/';

    char *path = malloc(dlen + (size_t)need_slash + nlen + 1);
    if (!path) {
        perror("malloc");
        exit(1);
    }

    memcpy(path, served_dir, dlen);
    size_t pos = dlen;
