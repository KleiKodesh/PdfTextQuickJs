// Speed: pdf.js in Node (V8, JIT) vs the DLL (QuickJS), same pdf.js build, same files, same machine. Numbers only.
// node test/bench.mjs <pdf.mjs> <pdf.worker.mjs> <dll.log> <file.pdf>...
// Each file is extracted by Node twice (the first pass warms the JIT; the second is reported, like a long-running service).
import { readFileSync, statSync } from "node:fs";
import { basename } from "node:path";
import { pathToFileURL } from "node:url";

globalThis.pdfjsWorker = await import(pathToFileURL(process.argv[3]).href);
const pdfjs = await import(pathToFileURL(process.argv[2]).href);
const OPTIONS = { useSystemFonts: false, disableFontFace: true, isEvalSupported: false, verbosity: 0, useWorkerFetch: false, stopAtErrors: false };
const files = process.argv.slice(5);

async function extract(bytes) {
  const task = pdfjs.getDocument({ ...OPTIONS, data: bytes });
  try {
    const doc = await task.promise;
    for (let i = 1; i <= doc.numPages; i++) {
      try { const pg = await doc.getPage(i); await pg.getTextContent(); pg.cleanup(); } catch {}
    }
    return doc.numPages;
  } finally { try { await task.destroy(); } catch {} }
}

async function nodePass() {
  const ms = new Map();
  for (const p of files) {
    const bytes = new Uint8Array(readFileSync(p));
    const t0 = performance.now();
    try { await extract(bytes); ms.set(basename(p), performance.now() - t0); } catch {}
  }
  return ms;
}

const cold = await nodePass();
const warm = await nodePass();

// DLL: "RESULT <name> rc=<n> pages=<n> ms=<n>"
const dll = new Map();
for (const line of readFileSync(process.argv[4], "utf8").split(/\r?\n/)) {
  const m = /^RESULT (.+) rc=(-?\d+) pages=(-?\d+) ms=(\d+)/.exec(line);
  if (m && +m[2] >= 0) dll.set(basename(m[1]), +m[4]);
}

const buckets = [["<100KB", 100e3], ["100KB-1MB", 1e6], ["1-10MB", 10e6], [">10MB", Infinity]];
const sum = buckets.map(([name]) => ({ name, n: 0, mb: 0, dll: 0, cold: 0, warm: 0 }));
const all = { name: "ALL", n: 0, mb: 0, dll: 0, cold: 0, warm: 0 };
for (const p of files) {
  const k = basename(p);
  if (!dll.has(k) || !warm.has(k) || !cold.has(k)) continue;
  const size = statSync(p).size;
  const b = sum[buckets.findIndex(([, max]) => size < max)];
  for (const s of [b, all]) { s.n++; s.mb += size / 1e6; s.dll += dll.get(k); s.cold += cold.get(k); s.warm += warm.get(k); }
}
console.log(`files=${files.length} measured=${all.n} (both succeeded)`);
for (const s of [...sum, all]) {
  if (!s.n) continue;
  console.log(`BENCH ${s.name.padEnd(10)} n=${String(s.n).padStart(4)} mb=${s.mb.toFixed(1).padStart(7)} ` +
    `quickjs-ms=${s.dll.toFixed(0).padStart(8)} v8-cold-ms=${s.cold.toFixed(0).padStart(8)} v8-warm-ms=${s.warm.toFixed(0).padStart(8)} ` +
    `speedup-warm=x${(s.dll / Math.max(1, s.warm)).toFixed(1)} speedup-cold=x${(s.dll / Math.max(1, s.cold)).toFixed(1)}`);
}
