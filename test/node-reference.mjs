// pdf.js in Node with the same options as js/extract.mjs: writes <file>.node.json per file. Numbers only.
import { readFileSync, writeFileSync } from "node:fs";
import { pathToFileURL } from "node:url";
// The modern pdf.js build calls Math.sumPrecise (QuickJS-ng has it; Node 24 does not - pdf.js then takes a fallback path
// and the texts differ). Correctly rounded sum (Shewchuk / Python fsum), as the proposal specifies.
Math.sumPrecise ??= values => {
  const partials = [];
  for (let x of values) {
    x = +x; let i = 0;
    for (let y of partials) { if (Math.abs(x) < Math.abs(y)) [x, y] = [y, x]; const hi = x + y, lo = y - (hi - x); if (lo) partials[i++] = lo; x = hi; }
    partials.length = i; partials.push(x);
  }
  let n = partials.length, hi = 0;
  if (n) {
    hi = partials[--n];
    while (n > 0) { const x = hi, y = partials[--n]; hi = x + y; const lo = y - (hi - x); if (lo) { if (n > 0 && ((lo < 0 && partials[n - 1] < 0) || (lo > 0 && partials[n - 1] > 0))) { const y2 = lo * 2, x2 = hi + y2; if (y2 === x2 - hi) hi = x2; } break; } }
  }
  return partials.length ? hi : -0;
};
// The worker on the main thread, as in the DLL ("fake worker"): argv[3] = pdf.worker.min.mjs.
globalThis.pdfjsWorker = await import(pathToFileURL(process.argv[3]).href);
const pdfjs = await import(pathToFileURL(process.argv[2]).href);
const OPTIONS = { useSystemFonts: false, disableFontFace: true, isEvalSupported: false, verbosity: 0, useWorkerFetch: false, stopAtErrors: false };
let ok = 0, failed = 0, ms = 0;
for (const p of process.argv.slice(4)) {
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
