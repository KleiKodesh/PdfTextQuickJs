// DLL (<file>.dll.json, dll.log) vs Node (<file>.node.json): numbers only. Exit 1 when a document both
// engines read has a differing page, or the DLL fails where Node succeeds.
import { readFileSync, existsSync } from "node:fs";
const log = readFileSync(process.argv[2], "utf8");
const ms = new Map([...log.matchAll(/^RESULT (\S+) rc=\S+ pages=\S+ ms=(\d+)/gm)].map(m => [m[1], +m[2]]));
const load = p => existsSync(p) ? JSON.parse(readFileSync(p, "utf8")) : null;
let files = 0, bothOk = 0, identicalDocs = 0, pages = 0, identicalPages = 0, onlyNode = 0, onlyDll = 0, bothFail = 0, dllMs = 0;
const differing = [];
for (const p of process.argv.slice(3)) {
  files++;
  const name = p.split(/[\\/]/).pop();
  const a = load(p + ".node.json"), b = load(p + ".dll.json");
  dllMs += ms.get(name) ?? 0;
  if (!a && !b) { bothFail++; continue; }
  if (!b) { onlyNode++; differing.push(`${files}:dll-failed`); continue; }
  if (!a) { onlyDll++; continue; }
  bothOk++;
  const n = Math.max(a.length, b.length);
  const same = a.filter((x, i) => x === b[i]).length;
  pages += n; identicalPages += same;
  if (same === n) identicalDocs++; else differing.push(`${files}:${same}/${n}`);
}
console.log(`RESULT files=${files} both-ok=${bothOk} identical-docs=${identicalDocs} pages=${pages} identical-pages=${identicalPages} dll-only-ok=${onlyDll} node-only-ok=${onlyNode} both-failed=${bothFail} dll-total-ms=${dllMs}`);
if (differing.length) console.log(`DIFFERING (file index:identical/pages) ${differing.slice(0, 40).join(" ")}`);
process.exit(differing.length ? 1 : 0);
