#ifndef NFSD_H
#define NFSD_H

#include <stddef.h>

/* ---------- Requests ---------- */

typedef enum { REQ_LI, REQ_OP, REQ_CL, REQ_RE, REQ_WR } req_type;

typedef struct {
    req_type type;
    char     mode;      /* OP: 'R' or 'W' */
    int      fd;        /* OP, CL, RE, WR: the client-chosen descriptor */
    size_t   count;     /* RE: number of bytes requested */
    char    *name;      /* OP: file name (NUL-terminated, malloc'd) */
    char    *data;      /* WR: the bytes to write (malloc'd, may contain '|' or '\n') */
    size_t   data_len;  /* WR: length of data */
} request;

void request_free(request *req);   /* frees name and data; */

/* ---------- Responses ---------- */

typedef struct {
    char  *data;        /* complete, ready-to-send message, e.g. "OK|" (malloc'd) */
    size_t len;         /* length in bytes; don't use strlen, TX data may hold anything */
} response;

/* ---------- Parser ---------- */

#define PARSE_OK          1
#define PARSE_INCOMPLETE  0
#define PARSE_BAD        -1

/* Try to parse one request from the front of buf[0..len).
   On PARSE_OK: fills *req and sets *used to the bytes the message occupied.
   The caller must request_free(req) when done. */
int parse_request(const char *buf, size_t len, request *req, size_t *used);

/* ---------- File service ---------- */

typedef struct client_files client_files;   /* opaque */

/* Call once at startup, before any threads exist. dir is the served directory. */
void files_init(const char *dir);

/* Call when a client connects / disconnects.
   files_client_free MUST close all of that client's open files and release
   their read/write locks. */
client_files *files_client_new(void);
void          files_client_free(client_files *cf);

/* Execute one request. Fills *resp (caller frees resp->data).
   Handles all error codes except 01 (malformed), which the parser reports. */
void handle_request(client_files *cf, const request *req, response *resp);

/* ---------- Networking helpers ---------- */

/* Build "ER|<code>|" for the parser to use on malformed input. */
void make_error(response *resp, const char *code);

#endif