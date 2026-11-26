#include "server/result.h"

#include <stdio.h>
#include <string.h>

#define RESULT_MAGIC "MUSTRESULT1"

int result_save(const char *path, const struct table_result *r)
{
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    fprintf(f, "%s hands %d players %d\n", RESULT_MAGIC, r->hands, r->n);
    for (int i = 0; i < r->n; i++) {
        const struct result_player *p = &r->p[i];
        fprintf(f, "player %u place %d rx %zu ", p->id, p->place, p->rx_len);
        for (size_t k = 0; k < p->rx_len; k++)
            fprintf(f, "%02x", p->rx[k]);
        fputc('\n', f);
    }
    fputs("END\n", f);
    int bad = ferror(f);
    if (fclose(f) != 0 || bad)
        return -1;
    return rename(tmp, path);
}

int result_load(const char *path, struct table_result *r)
{
    memset(r, 0, sizeof *r);
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;

    char magic[16] = "", tail[8] = "";
    int ok = fscanf(f, "%15s hands %d players %d", magic, &r->hands, &r->n) == 3 &&
             strcmp(magic, RESULT_MAGIC) == 0 && r->n >= 0 && r->n <= SEATS_MAX;
    for (int i = 0; ok && i < r->n; i++) {
        struct result_player *p = &r->p[i];
        ok = fscanf(f, " player %u place %d rx %zu", &p->id, &p->place, &p->rx_len) == 3 &&
             p->rx_len <= FRAMER_CAP;
        for (size_t k = 0; ok && k < p->rx_len; k++) {
            unsigned b = 0;
            ok = fscanf(f, "%2x", &b) == 1;
            p->rx[k] = (uint8_t)b;
        }
    }
    ok = ok && fscanf(f, "%7s", tail) == 1 && strcmp(tail, "END") == 0;
    fclose(f);
    return ok ? 0 : -1;
}
