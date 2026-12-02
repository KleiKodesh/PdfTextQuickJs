// pdf.js in Node with the same options as js/extract.mjs: writes <file>.node.json per file. Numbers only.
import { readFileSync, writeFileSync } from "node:fs";
import { pathToFileURL } from "node:url";
const pdfjs = await import(pathToFileURL(process.argv[2]).href);
const OPTIONS = { useSystemFonts: false, disableFontFace: true, isEvalSupported: false, verbosity: 0, useWorkerFetch: false, stopAtErrors: false };
let ok = 0, failed = 0, ms = 0;
for (const p of process.argv.slice(3)) {
  const t0 = performance.now();
  const task = pdfjs.getDocument({ ...OPTIONS, data: new Uint8Array(readFileSync(p)) });
  try {
    const doc = await task.promise;
    const pages = [];
    for (let i = 1; i <= doc.numPages; i++) {
      try {
        const pg = await doc.getPage(i);
        const tc = await pg.getTextContent();
        pages.push(tc.items.map(it => (it.str ?? "") + (it.hasEOL ? "\n" : "")).join(""));
        pg.cleanup();
      } catch { pages.push(null); }
    }
    writeFileSync(p + ".node.json", JSON.stringify(pages));
    ok++;
  } catch { failed++; }
  finally { try { await task.destroy(); } catch {} }
  ms += performance.now() - t0;
}
console.log(`NODE ok=${ok} failed=${failed} total-ms=${ms.toFixed(0)}`);
