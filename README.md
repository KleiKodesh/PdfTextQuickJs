# PdfTextQuickJs

Page text of PDF files with **pdf.js**, run in **QuickJS** ([quickjs-ng](https://github.com/quickjs-ng/quickjs) 0.18.0)
inside a small native library (`pdftext.dll`, Windows x64). The text is pdf.js's own `getTextContent()` - identical to
what pdf.js returns in a browser or in Node - without a browser, Node or a second copy of pdf.js.

pdf.js is **not included**. The host passes the paths of its own pdf.js build (`build/pdf.min.mjs` and
`build/pdf.worker.min.mjs` of a `pdfjs-dist` package, the modern build), so the text always comes from the same pdf.js
the host already ships.

## How it works

- One **extractor** = one QuickJS runtime + context (memory limit, JS stack limit, interrupt handler for cancel).
  Use an extractor from one thread at a time; run several extractors on several threads in parallel.
- `pdftext_init` evaluates the polyfills (compiled in: `js/gen/polyfills.js`), then the extraction module (compiled in:
  `js/extract.mjs`), which imports `pdfjs:main` and `pdfjs:worker` - the module loader resolves these two names to the two
  files and nothing else. There is no quickjs-libc: JS has no file, network or OS access.
- pdf.js runs its worker on the same thread ("fake worker", `globalThis.pdfjsWorker`). The C side drives the event loop:
  promise jobs first, then the next timer of a virtual clock (`setTimeout` never sleeps), until the result settles.
- Polyfills (what pdf.js needs and a bare QuickJS context lacks): a real `structuredClone` (essential: pdf.js clears the
  arrays it sends), web streams (`web-streams-polyfill`), `TextDecoder`/`TextEncoder`, `URL`, timers, `console`,
  `AbortController`/`AbortSignal`, and inert stand-ins for browser classes on paths text extraction does not take
  (`DOMMatrix`, `Path2D`, `OffscreenCanvas`, `fetch`, ...). quickjs-ng 0.18 already has the newer builtins the modern
  pdf.js build uses (`Promise.withResolvers`, `Uint8Array.fromBase64`/`toHex`, `Map.groupBy`, iterator helpers,
  `Promise.try`, `Float16Array`, `ArrayBuffer.prototype.transfer`, ...).
- Options: `useSystemFonts: false, disableFontFace: true, isEvalSupported: false, useWorkerFetch: false, stopAtErrors: false`.
  No CMap or standard-font URLs are given (no file access from JS): text of CID fonts that need a non-embedded CMap is
  what pdf.js gives without it.

## C ABI (`include/pdftext.h`)

```c
pdftext_extractor *pdftext_create(size_t memory_limit_bytes, size_t max_stack_bytes);   /* NULL: out of memory */
void        pdftext_destroy(pdftext_extractor *ex);
int         pdftext_init(pdftext_extractor *ex, const char *pdf_mjs_path, const char *pdf_worker_mjs_path);   /* UTF-8 paths */
int         pdftext_extract(pdftext_extractor *ex, const uint8_t *pdf, size_t len, int max_pages,
                            char **out_json, size_t *out_len);   /* JSON array of page texts (null = failed page) */
void        pdftext_free(char *p);
const char *pdftext_last_error(pdftext_extractor *ex);           /* "where: Name: message\nstack"; "" when none */
void        pdftext_cancel(pdftext_extractor *ex);               /* any thread */
const char *pdftext_version(void);                               /* "1.0.0 quickjs-ng 0.18.0" */
```

Return codes: `0` ok, `1` ok with page errors (failed pages are `null`, the first failure is in `last_error`),
`-1` the document failed (corrupt, encrypted, ...), `-2` cancelled, `-3` broken (out of memory, stack overflow). After
`-2` or `-3` only `pdftext_destroy` is valid.

pdf.js recurses deeply on some files: call from a thread with a large stack (e.g. 64 MB) and pass a `max_stack_bytes`
below it (e.g. 48 MB).

## .NET (`csharp/PdfTextQuickJs`)

netstandard2.0, no dependencies, AOT-safe (blittable `DllImport`, `SafeHandle`):

```csharp
using var extractor = new PdfTextExtractor(pdfMjsPath, pdfWorkerMjsPath);
PdfTextResult result = extractor.Extract(File.ReadAllBytes(path));   // result.Pages[0] = page 1; throws PdfTextException
```

As a git submodule, the project downloads `pdftext.dll` of its checkout's commit from the release `native-<commit>`
(target `PdfTextFetchPrebuiltNative`; opt out with `-p:PdfTextFetchPrebuiltNative=false`, or put a local build in
`native/pdftext.dll` without a `pdftext.sha` beside it).

## Build

```sh
git submodule update --init third_party/quickjs
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release [-DPDFTEXT_MIMALLOC=ON]
cmake --build build        # build/pdftext.dll, build/pdftext_cli.exe
```

CI (`.github/workflows/native.yml`) builds with MSYS2 UCRT64 GCC and static mimalloc, linked statically (no MSYS2 DLLs),
then compares the DLL with pdf.js in Node on pdf.js's test corpus, using the host app's pdf.js fork build. On success it
attaches `pdftext.dll` to the prerelease `native-<full sha>`.

After changing `js/polyfills.mjs`: `cd js && npm ci && node build.mjs`, and commit `js/gen/polyfills.js`.

`tools/pdftext_cli.exe <pdf.mjs> <pdf.worker.mjs> <file.pdf>...` writes `<file.pdf>.dll.json` per file and prints numbers only.

## Licenses

- This repository: MIT (`LICENSE`).
- QuickJS (quickjs-ng): MIT, `third_party/quickjs/LICENSE`.
- web-streams-polyfill (bundled into `js/gen/polyfills.js`): MIT.
- mimalloc (CI build): MIT.
- pdf.js: Apache-2.0 - not included; loaded from the host at run time.

## Updates

Dependabot (`.github/dependabot.yml`) proposes the latest quickjs-ng commit for `third_party/quickjs` daily. `native.yml` builds and tests each such pull request and merges it only when the DLL's text matches pdf.js in Node; it then builds `main`'s release, because a merge made with `GITHUB_TOKEN` starts no push workflow.
