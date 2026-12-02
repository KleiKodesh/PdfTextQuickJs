/* PdfTextQuickJs: page text of PDF files through the host's pdf.js, run in QuickJS (quickjs-ng).
 *
 * One extractor = one QuickJS runtime + context. An extractor is used by one thread at a time
 * (any thread; calls may move between threads, never overlap). Several extractors run in parallel.
 * pdftext_cancel is the only call that may come from another thread while the extractor is busy.
 *
 * Strings are UTF-8. Paths are UTF-8 (wide-char file APIs on Windows). */
#ifndef PDFTEXT_H
#define PDFTEXT_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#  ifdef PDFTEXT_BUILD
#    define PDFTEXT_API __declspec(dllexport)
#  else
#    define PDFTEXT_API __declspec(dllimport)
#  endif
#else
#  define PDFTEXT_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pdftext_extractor pdftext_extractor;

/* Return codes. */
#define PDFTEXT_OK              0  /* every page's text extracted */
#define PDFTEXT_OK_PAGE_ERRORS  1  /* done; some pages are null in the JSON, the first failure is in last_error */
#define PDFTEXT_ERROR          -1  /* the document failed (corrupt, encrypted, ...): see last_error */
#define PDFTEXT_CANCELLED      -2  /* pdftext_cancel was called; the extractor must be destroyed */
#define PDFTEXT_BROKEN         -3  /* out of memory, stack overflow or an earlier cancel: destroy and recreate */

/* memory_limit_bytes: QuickJS heap limit (0 = none). max_stack_bytes: JS stack limit (0 = QuickJS default);
 * keep it well below the calling thread's stack size. NULL when out of memory. */
PDFTEXT_API pdftext_extractor *pdftext_create(size_t memory_limit_bytes, size_t max_stack_bytes);
PDFTEXT_API void pdftext_destroy(pdftext_extractor *ex);

/* Loads the polyfills (compiled in), then pdf.js's main module and worker module from these two files,
 * then the extraction module (compiled in). JS can import only these two files; no other file or
 * network access exists in the context. Once per extractor. */
PDFTEXT_API int pdftext_init(pdftext_extractor *ex, const char *pdf_mjs_path, const char *pdf_worker_mjs_path);

/* Text of pages 1..max_pages (max_pages <= 0: all) as a UTF-8 JSON array of strings (null for a failed page),
 * written to *out_json (NUL-terminated, length in *out_len without the NUL); free it with pdftext_free.
 * *out_json is NULL on PDFTEXT_ERROR / CANCELLED / BROKEN. The bytes are copied; the caller keeps them. */
PDFTEXT_API int pdftext_extract(pdftext_extractor *ex, const uint8_t *pdf, size_t len, int max_pages,
                                char **out_json, size_t *out_len);

PDFTEXT_API void pdftext_free(char *p);

/* The last error ("Name: message" plus a JS stack when there is one). Valid until the next call on the
 * extractor; "" when none. */
PDFTEXT_API const char *pdftext_last_error(pdftext_extractor *ex);

/* Any thread: stops the running (or next) extract. The extractor is unusable afterwards. */
PDFTEXT_API void pdftext_cancel(pdftext_extractor *ex);

/* Library version + the QuickJS version, e.g. "1.0.0 quickjs-ng 0.18.0". */
PDFTEXT_API const char *pdftext_version(void);

#ifdef __cplusplus
}
#endif

#endif
