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
#include <stdint.h>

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

static pthread_mutex_t files_mutex =
    PTHREAD_MUTEX_INITIALIZER;


/* ---------- Response helpers ---------- */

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

    snprintf(resp->data,
             7,
             "ER|%s|",
             code);

    resp->len = 6;
}

static void set_text(response *resp,
                     const char *data,
                     size_t len)
{
    char header[64];

    int header_len =
        snprintf(header,
                 sizeof header,
                 "TX|%zu|",
                 len);

    if (header_len < 0) {
        set_error(resp, "00");
        return;
    }

    resp->len =
        (size_t)header_len +
        len +
        1;

    resp->data =
        malloc(resp->len);

    if (!resp->data) {
        perror("malloc");
        exit(1);
    }

    memcpy(resp->data,
           header,
           (size_t)header_len);

    if (len > 0) {
        memcpy(resp->data + header_len,
               data,
               len);
    }

    resp->data[header_len + len] = '|';
}


/* ---------- Path helpers ---------- */

static char *make_path(const char *name)
{
    size_t dlen = strlen(served_dir);
    size_t nlen = strlen(name);

    int need_slash =
        dlen > 0 &&
        served_dir[dlen - 1] != '/';

    if (dlen > SIZE_MAX - nlen - 2) {
        fprintf(stderr,
                "path too long\n");
        exit(1);
    }

    char *path =
        malloc(dlen +
               (size_t)need_slash +
               nlen +
               1);

    if (!path) {
        perror("malloc");
        exit(1);
    }

    memcpy(path,
           served_dir,
           dlen);

    size_t pos = dlen;

    if (need_slash) {
        path[pos++] = '/';
    }

    memcpy(path + pos,
           name,
           nlen);

    path[pos + nlen] = '\0';

    return path;
}


/* ---------- Per-client file helpers ---------- */

static open_file *find_client_file(client_files *cf,
                                   int client_fd)
{
    for (open_file *f = cf->head;
         f != NULL;
         f = f->next) {

        if (f->client_fd == client_fd) {
            return f;
        }
    }

    return NULL;
}

static int append_client_file(client_files *cf,
                              int client_fd,
                              int real_fd,
                              char mode,
                              const char *name)
{
    open_file *f =
        malloc(sizeof *f);

    if (!f) {
        return -1;
    }

    f->name = strdup(name);

    if (!f->name) {
        free(f);
        return -1;
    }

    f->client_fd = client_fd;
    f->real_fd = real_fd;
    f->mode = mode;

    f->next = cf->head;
    cf->head = f;

    return 0;
}


/* ---------- Global file-state helpers ---------- */

static file_state *find_state_locked(const char *name)
{
    for (file_state *s = global_files;
         s != NULL;
         s = s->next) {

        if (strcmp(s->name,
                   name) == 0) {
            return s;
        }
    }

    return NULL;
}

static file_state *get_state_locked(const char *name)
{
    file_state *s =
        find_state_locked(name);

    if (s != NULL) {
        return s;
    }

    s = calloc(1,
               sizeof *s);

    if (!s) {
        perror("calloc");
        exit(1);
    }

    s->name =
        strdup(name);

    if (!s->name) {
        perror("strdup");
        free(s);
        exit(1);
    }

    s->next =
        global_files;

    global_files = s;

    return s;
}

static void release_state_locked(const char *name,
                                 char mode)
{
    file_state **link =
        &global_files;

    while (*link != NULL &&
           strcmp((*link)->name,
                  name) != 0) {

        link =
            &(*link)->next;
    }

    if (*link == NULL) {
        return;
    }

    file_state *s =
        *link;

    if (mode == 'R') {

        if (s->readers > 0) {
            s->readers--;
        }

    } else if (mode == 'W') {

        s->writer = 0;
    }

    if (s->readers == 0 &&
        !s->writer) {

        *link = s->next;

        free(s->name);
        free(s);
    }
}


/* ---------- OPEN ---------- */

static void handle_open(client_files *cf,
                        const request *req,
                        response *resp)
{
    if (find_client_file(cf,
                         req->fd) != NULL) {

        set_error(resp, "10");
        return;
    }

    char *path =
        make_path(req->name);

    pthread_mutex_lock(&files_mutex);

    file_state *state =
        get_state_locked(req->name);

    if (req->mode == 'R') {

        if (state->writer) {

            pthread_mutex_unlock(&files_mutex);

            free(path);

            set_error(resp, "14");

            return;
        }

        int fd =
            open(path,
                 O_RDONLY);

        if (fd < 0) {

            int saved =
                errno;

            release_state_locked(req->name,
                                 'R');

            pthread_mutex_unlock(&files_mutex);

            free(path);

            if (saved == ENOENT) {
                set_error(resp, "11");
            } else {
                set_error(resp, "10");
            }

            return;
        }

        if (append_client_file(cf,
                               req->fd,
                               fd,
                               'R',
                               req->name) < 0) {

            close(fd);

            release_state_locked(req->name,
                                 'R');

            pthread_mutex_unlock(&files_mutex);

            free(path);

            set_error(resp, "00");

            return;
        }

        state->readers++;

    } else if (req->mode == 'W') {

        if (state->writer) {

            pthread_mutex_unlock(&files_mutex);

            free(path);

            set_error(resp, "14");

            return;
        }

        if (state->readers > 0) {

            pthread_mutex_unlock(&files_mutex);

            free(path);

            set_error(resp, "13");

            return;
        }

        int fd =
            open(path,
                 O_WRONLY |
                 O_CREAT |
                 O_TRUNC,
                 0644);

        if (fd < 0) {

            release_state_locked(req->name,
                                 'W');

            pthread_mutex_unlock(&files_mutex);

            free(path);

            set_error(resp, "10");

            return;
        }

        if (append_client_file(cf,
                               req->fd,
                               fd,
                               'W',
                               req->name) < 0) {

            close(fd);

            release_state_locked(req->name,
                                 'W');

            pthread_mutex_unlock(&files_mutex);

            free(path);

            set_error(resp, "00");

            return;
        }

        state->writer = 1;

    } else {

        release_state_locked(req->name,
                             req->mode);

        pthread_mutex_unlock(&files_mutex);

        free(path);

        set_error(resp, "01");

        return;
    }

    pthread_mutex_unlock(&files_mutex);

    free(path);

    set_ok(resp);
}


/* ---------- CLOSE ---------- */

static void handle_close(client_files *cf,
                         const request *req,
                         response *resp)
{
    open_file **link =
        &cf->head;

    while (*link != NULL &&
           (*link)->client_fd != req->fd) {

        link =
            &(*link)->next;
    }

    if (*link == NULL) {
        set_error(resp, "12");
        return;
    }

    open_file *f =
        *link;

    *link =
        f->next;

    int close_result =
        close(f->real_fd);

    pthread_mutex_lock(&files_mutex);

    release_state_locked(f->name,
                         f->mode);

    pthread_mutex_unlock(&files_mutex);

    free(f->name);
    free(f);

    if (close_result < 0) {
        set_error(resp, "10");
    } else {
        set_ok(resp);
    }
}


/* ---------- READ ---------- */

static void handle_read(client_files *cf,
                        const request *req,
                        response *resp)
{
    open_file *f =
        find_client_file(cf,
                         req->fd);

    if (!f ||
        f->mode != 'R') {

        set_error(resp, "12");
        return;
    }

    char *buf = NULL;

    if (req->count > 0) {

        buf =
            malloc(req->count);

        if (!buf) {
            set_error(resp, "00");
            return;
        }
    }

    ssize_t n;

    do {

        n =
            read(f->real_fd,
                 buf,
                 req->count);

    } while (n < 0 &&
             errno == EINTR);

    if (n < 0) {

        free(buf);

        set_error(resp, "10");

        return;
    }

    set_text(resp,
             buf,
             (size_t)n);

    free(buf);
}


/* ---------- WRITE ---------- */

static void handle_write(client_files *cf,
                         const request *req,
                         response *resp)
{
    open_file *f =
        find_client_file(cf,
                         req->fd);

    if (!f ||
        f->mode != 'W') {

        set_error(resp, "12");

        return;
    }

    size_t written = 0;

    while (written <
           req->data_len) {

        ssize_t n =
            write(f->real_fd,
                  req->data + written,
                  req->data_len - written);

        if (n < 0) {

            if (errno == EINTR) {
                continue;
            }

            set_error(resp, "10");

            return;
        }

        if (n == 0) {

            set_error(resp, "10");

            return;
        }

        written +=
            (size_t)n;
    }

    set_ok(resp);
}


/* ---------- LIST buffer ---------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} text_buffer;

static void text_init(text_buffer *b)
{
    b->cap = 256;
    b->len = 0;

    b->data =
        malloc(b->cap);

    if (!b->data) {
        perror("malloc");
        exit(1);
    }
}

static void text_append(text_buffer *b,
                        const char *src,
                        size_t n)
{
    if (n > SIZE_MAX - b->len) {
        fprintf(stderr,
                "listing too large\n");
        exit(1);
    }

    size_t needed =
        b->len + n;

    if (needed > b->cap) {

        while (b->cap < needed) {

            if (b->cap >
                SIZE_MAX / 2) {

                b->cap =
                    needed;

                break;
            }

            b->cap *= 2;
        }

        char *p =
            realloc(b->data,
                    b->cap);

        if (!p) {
            perror("realloc");
            exit(1);
        }

        b->data = p;
    }

    memcpy(b->data + b->len,
           src,
           n);

    b->len += n;
}


/* ---------- LIST ---------- */

static void handle_list(response *resp)
{
    DIR *dir =
        opendir(served_dir);

    if (!dir) {
        set_error(resp, "10");
        return;
    }

    text_buffer body;

    text_init(&body);

    pthread_mutex_lock(&files_mutex);

    struct dirent *de;

    while ((de =
                readdir(dir)) != NULL) {

        if (strcmp(de->d_name,
                   ".") == 0 ||
            strcmp(de->d_name,
                   "..") == 0) {

            continue;
        }

        char *path =
            make_path(de->d_name);

        struct stat st;

        int sr =
            stat(path,
                 &st);

        free(path);

        if (sr < 0 ||
            !S_ISREG(st.st_mode)) {

            continue;
        }

        char status = '-';

        file_state *state =
            find_state_locked(de->d_name);

        if (state != NULL) {

            if (state->writer) {
                status = 'w';
            } else if (state->readers > 0) {
                status = 'r';
            }
        }

        char prefix[2];

        prefix[0] = status;
        prefix[1] = ' ';

        text_append(&body,
                    prefix,
                    2);

        text_append(&body,
                    de->d_name,
                    strlen(de->d_name));

        text_append(&body,
                    "\n",
                    1);
    }

    pthread_mutex_unlock(&files_mutex);

    closedir(dir);

    set_text(resp,
             body.data,
             body.len);

    free(body.data);
}


/* ---------- Startup ---------- */

void files_init(const char *dir)
{
    served_dir =
        strdup(dir);

    if (!served_dir) {
        perror("strdup");
        exit(1);
    }

    DIR *test =
        opendir(served_dir);

    if (!test) {
        perror(served_dir);
        free(served_dir);
        served_dir = NULL;
        exit(1);
    }

    closedir(test);
}


/* ---------- Client setup/cleanup ---------- */

client_files *files_client_new(void)
{
    client_files *cf =
        calloc(1,
               sizeof *cf);

    if (!cf) {
        perror("calloc");
        exit(1);
    }

    return cf;
}

void files_client_free(client_files *cf)
{
    if (!cf) {
        return;
    }

    open_file *f =
        cf->head;

    while (f != NULL) {

        open_file *next =
            f->next;

        close(f->real_fd);

        pthread_mutex_lock(&files_mutex);

        release_state_locked(f->name,
                             f->mode);

        pthread_mutex_unlock(&files_mutex);

        free(f->name);
        free(f);

        f = next;
    }

    free(cf);
}


/* ---------- Request dispatcher ---------- */

void handle_request(client_files *cf,
                    const request *req,
                    response *resp)
{
    switch (req->type) {

        case REQ_LI:
            handle_list(resp);
            break;

        case REQ_OP:
            handle_open(cf,
                        req,
                        resp);
            break;

        case REQ_CL:
            handle_close(cf,
                         req,
                         resp);
            break;

        case REQ_RE:
            handle_read(cf,
                        req,
                        resp);
            break;

        case REQ_WR:
            handle_write(cf,
                         req,
                         resp);
            break;

        default:
            set_error(resp, "00");
            break;
    }
}
