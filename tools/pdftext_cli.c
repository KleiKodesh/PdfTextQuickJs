/* Test harness: pdftext_cli <pdf.mjs> <pdf.worker.mjs> <file.pdf>...
 * Writes <file.pdf>.dll.json per file and prints numbers only:
 *   RESULT <name> rc=<code> pages=<n> ms=<ms>      (pages = JSON array length; -1 when no JSON)
 *   ERRNAME <name> <error name>                      (the part of last_error before the first ':')
 * Exit code 0 unless init fails. */
#include "pdftext.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static double now_ms(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / (double)f.QuadPart; }
#else
#include <time.h>
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
#endif

static unsigned char *read_all(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *b = (unsigned char *)malloc((size_t)l + 1);
    if (b && fread(b, 1, (size_t)l, f) != (size_t)l) { free(b); b = NULL; }
    fclose(f);
    *n = (size_t)l;
    return b;
}

static int count_pages(const char *json)
{
    /* Top-level array elements: strings or null. */
    int depth = 0, n = 0, in_str = 0, any = 0;
    for (const char *p = json; *p; p++) {
        if (in_str) { if (*p == '\\') { if (p[1]) p++; } else if (*p == '"') in_str = 0; continue; }
        if (*p == '"') { in_str = 1; if (depth == 1) any = 1; }
        else if (*p == '[') depth++;
        else if (*p == ']') depth--;
        else if (*p == ',' && depth == 1) n++;
        else if (*p == 'n' && depth == 1) any = 1;
    }
    return any ? n + 1 : 0;
}

static void print_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    for (; *b; b++) putchar((*b >= 0x20 && *b < 0x7f) ? *b : '?');
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: pdftext_cli <pdf.mjs> <pdf.worker.mjs> <file.pdf>...\n"); return 2; }
    printf("VERSION %s\n", pdftext_version());
    pdftext_extractor *ex = pdftext_create((size_t)2048 * 1024 * 1024, (size_t)56 * 1024 * 1024);
    if (!ex) { printf("INIT create-failed\n"); return 1; }
    double t0 = now_ms();
    int rc = pdftext_init(ex, argv[1], argv[2]);
    printf("INIT rc=%d ms=%.0f\n", rc, now_ms() - t0);
    if (rc != 0) { fprintf(stderr, "%s\n", pdftext_last_error(ex)); pdftext_destroy(ex); return 1; }
    for (int i = 3; i < argc; i++) {
        size_t n = 0;
        unsigned char *pdf = read_all(argv[i], &n);
        if (!pdf) { printf("RESULT "); print_name(argv[i]); printf(" rc=read-failed pages=-1 ms=0\n"); continue; }
        char *json = NULL; size_t jl = 0;
        t0 = now_ms();
        rc = pdftext_extract(ex, pdf, n, 0, &json, &jl);
        double ms = now_ms() - t0;
        free(pdf);
        printf("RESULT "); print_name(argv[i]); printf(" rc=%d pages=%d ms=%.0f\n", rc, json ? count_pages(json) : -1, ms);
        if (rc != 0) {
            const char *e = pdftext_last_error(ex);
            const char *c = strstr(e, ": ");
            printf("ERRNAME "); print_name(argv[i]); putchar(' ');
            if (c) { c += 2; for (int k = 0; c[k] && c[k] != ':' && c[k] != '\n' && k < 40; k++) putchar((c[k] >= 0x20 && c[k] < 0x7f) ? c[k] : '?'); }
            putchar('\n');
        }
        if (json) {
            size_t pl = strlen(argv[i]);
            char *out = (char *)malloc(pl + 10);
            memcpy(out, argv[i], pl); memcpy(out + pl, ".dll.json", 10);
            FILE *f = fopen(out, "wb");
            if (f) { fwrite(json, 1, jl, f); fclose(f); }
            free(out);
            pdftext_free(json);
        }
        if (rc == PDFTEXT_CANCELLED || rc == PDFTEXT_BROKEN) {
            pdftext_destroy(ex);
            ex = pdftext_create((size_t)2048 * 1024 * 1024, (size_t)56 * 1024 * 1024);
            if (!ex || pdftext_init(ex, argv[1], argv[2]) != 0) { printf("REINIT failed\n"); return 1; }
        }
        fflush(stdout);
    }
    pdftext_destroy(ex);
    return 0;
}
