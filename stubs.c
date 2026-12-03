#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nfsd.h"

struct client_files { int dummy; };

void files_init(const char *dir) { (void)dir; }

client_files *files_client_new(void)
{
    fprintf(stderr, "client connected\n");
    return calloc(1, sizeof(client_files));
}

void files_client_free(client_files *cf)
{
    fprintf(stderr, "client cleanup\n");
    free(cf);
}

void handle_request(client_files *cf, const request *req, response *resp)
{
    (void)cf; (void)req;
    resp->data = strdup("OK|");
    resp->len  = 3;
}