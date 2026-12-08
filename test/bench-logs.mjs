// Speed of two pdftext_cli logs (e.g. QuickJS vs V8) on the same files. Numbers only.
// node test/bench-logs.mjs <a.log> <b.log>
import { readFileSync } from "node:fs";
const read = p => {
  const m = new Map();
  for (const line of readFileSync(p, "utf8").split(/\r?\n/)) {
    const r = /^RESULT (.+) rc=(-?\d+) pages=(-?\d+) ms=(\d+)/.exec(line);
    if (r && +r[2] >= 0) m.set(r[1], +r[4]);
  }
  return m;
};
const [pa, pb] = process.argv.slice(2);
const a = read(pa), b = read(pb);
let n = 0, ta = 0, tb = 0;
for (const [k, v] of a) if (b.has(k)) { n++; ta += v; tb += b.get(k); }
console.log(`BENCH-LOGS a=${pa} ok=${a.size} b=${pb} ok=${b.size} both=${n} a-ms=${ta} b-ms=${tb} speedup=x${(ta / Math.max(1, tb)).toFixed(1)}`);
