#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include "nfsd.h"
#include <stdint.h>

#define MAX_WRITE_LEN ((size_t)1 << 26)   /* 64 MB cap on a single WR */

void request_free(request *req)
{
    free(req->name);
    free(req->data);
    req->name = NULL;
    req->data = NULL;
}

/* Find the next '|' at or after pos. Returns 1 and sets *end, or 0 if none yet. */
static int find_bar(const char *buf, size_t len, size_t pos, size_t *end)
{
    for (size_t i = pos; i < len; i++) {
        if (buf[i] == '|') { *end = i; return 1; }
    }
    return 0;
}

/* Parse s[0..n) as a decimal number (leading zeros OK). Returns 1 on success. */
static int parse_uint(const char *s, size_t n, size_t *out)
{
    if (n == 0) return 0;
    size_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        size_t d = s[i] - '0';
        if (v > (SIZE_MAX - d) / 10) return 0;     /* overflow */
        v = v * 10 + d;
    }
    *out = v;
    return 1;
}

/* Parse the field starting at *pos as an int descriptor. Advances *pos past the bar.
   Returns PARSE_OK, PARSE_INCOMPLETE, or PARSE_BAD. */
static int parse_fd_field(const char *buf, size_t len, size_t *pos, int *fd)
{
    size_t end, v;
    if (!find_bar(buf, len, *pos, &end)) return PARSE_INCOMPLETE;
    if (!parse_uint(buf + *pos, end - *pos, &v) || v > INT_MAX) return PARSE_BAD;
    *fd  = (int)v;
    *pos = end + 1;
    return PARSE_OK;
}

int parse_request(const char *buf, size_t len, request *req, size_t *used)
{
    memset(req, 0, sizeof *req);

    if (len < 3) return PARSE_INCOMPLETE;          /* need type + first bar */
    if (buf[2] != '|') return PARSE_BAD;

    size_t pos = 3;
    int r;

    if (memcmp(buf, "LI", 2) == 0) {
        req->type = REQ_LI;
        *used = pos;
        return PARSE_OK;
    }

    if (memcmp(buf, "CL", 2) == 0) {
        req->type = REQ_CL;
        if ((r = parse_fd_field(buf, len, &pos, &req->fd)) != PARSE_OK) return r;
        *used = pos;
        return PARSE_OK;
    }

    if (memcmp(buf, "RE", 2) == 0) {
        req->type = REQ_RE;
        if ((r = parse_fd_field(buf, len, &pos, &req->fd)) != PARSE_OK) return r;

        size_t end, count;
        if (!find_bar(buf, len, pos, &end)) return PARSE_INCOMPLETE;
        if (!parse_uint(buf + pos, end - pos, &count)) return PARSE_BAD;
        req->count = count;
        *used = end + 1;
        return PARSE_OK;
    }

    if (memcmp(buf, "OP", 2) == 0) {
        req->type = REQ_OP;

        /* field 1: mode, exactly one char, R or W */
        size_t end;
        if (!find_bar(buf, len, pos, &end)) return PARSE_INCOMPLETE;
        if (end - pos != 1 || (buf[pos] != 'R' && buf[pos] != 'W')) return PARSE_BAD;
        req->mode = buf[pos];
        pos = end + 1;

        /* field 2: descriptor */
        if ((r = parse_fd_field(buf, len, &pos, &req->fd)) != PARSE_OK) return r;

        /* field 3: file name */
        if (!find_bar(buf, len, pos, &end)) return PARSE_INCOMPLETE;
        if (end == pos) return PARSE_BAD;           /* empty name */
        req->name = malloc(end - pos + 1);
        if (!req->name) { perror("malloc"); exit(1); }
        memcpy(req->name, buf + pos, end - pos);
        req->name[end - pos] = '\0';
        *used = end + 1;
        return PARSE_OK;
    }

    if (memcmp(buf, "WR", 2) == 0) {
        req->type = REQ_WR;

        /* field 1: descriptor */
        if ((r = parse_fd_field(buf, len, &pos, &req->fd)) != PARSE_OK) return r;

        /* field 2: data length */
        size_t end, dlen;
        if (!find_bar(buf, len, pos, &end)) return PARSE_INCOMPLETE;
        if (!parse_uint(buf + pos, end - pos, &dlen) || dlen > MAX_WRITE_LEN)  /* overflow */
            return PARSE_BAD;
        pos = end + 1;

        /* field 3: exactly dlen bytes, then a closing bar */
        if (len - pos < dlen + 1) return PARSE_INCOMPLETE;   /* data + bar not all here yet */
        if (buf[pos + dlen] != '|') return PARSE_BAD;        /* bar isn't after length */

        req->data = malloc(dlen > 0 ? dlen : 1);             /* malloc(0) may return NULL */
        if (!req->data) { perror("malloc"); exit(1); }
        memcpy(req->data, buf + pos, dlen);
        req->data_len = dlen;
        *used = pos + dlen + 1;
        return PARSE_OK;
    }

    return PARSE_BAD;
}