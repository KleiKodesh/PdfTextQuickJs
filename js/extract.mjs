// The extraction module the DLL evaluates once per extractor, after gen/polyfills.js. "pdfjs:main" and
// "pdfjs:worker" are the host's pdf.js files (the paths given to pdftext_init); the module loader resolves
// nothing else. The worker runs on the main thread ("fake worker"): QuickJS has no Worker.
import * as pdfjs from "pdfjs:main";
import * as worker from "pdfjs:worker";
globalThis.pdfjsWorker = worker;

const OPTIONS = { useSystemFonts: false, disableFontFace: true, isEvalSupported: false, verbosity: 0, useWorkerFetch: false, stopAtErrors: false };

function errorText(e) {
  if (e && typeof e === "object") return `${e.name || "Error"}: ${e.message || ""}`;
  return String(e);
}

// bytes: ArrayBuffer (a copy, owned by JS). maxPages <= 0: all pages. Resolves to the JSON array of page texts
// (null for a page whose text failed; the first such failure goes to globalThis.__pdftext_pageError).
globalThis.__pdftext_extract = async (bytes, maxPages) => {
  globalThis.__pdftext_pageError = "";
  const task = pdfjs.getDocument({ ...OPTIONS, data: new Uint8Array(bytes) });
  try {
    const doc = await task.promise;
    const n = maxPages > 0 ? Math.min(maxPages, doc.numPages) : doc.numPages;
    const pages = [];
    for (let i = 1; i <= n; i++) {
      if (globalThis.__pdftext_cancelled()) throw new Error("cancelled");
      try {
        const page = await doc.getPage(i);
        const tc = await page.getTextContent();
        pages.push(tc.items.map(it => (it.str ?? "") + (it.hasEOL ? "\n" : "")).join(""));
        page.cleanup();
      } catch (e) {
        if (globalThis.__pdftext_cancelled()) throw e;
        if (!globalThis.__pdftext_pageError) globalThis.__pdftext_pageError = `page ${i}: ${errorText(e)}`;
        pages.push(null);
      }
    }
    return JSON.stringify(pages);
  } finally {
    try { await task.destroy(); } catch {}
  }
};
