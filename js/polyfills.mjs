// What pdf.js expects from a browser/Node and a bare QuickJS context lacks. Minimal, for text extraction only.
// Bundled by build.mjs (with web-streams-polyfill) into gen/polyfills.js, which the DLL compiles in as a C string.
// No quickjs-libc: no file, network or OS access from JS. Timers run on a virtual clock that the C driver
// advances (__pdftext_runTimer) only when no promise job is pending.
import { ReadableStream, WritableStream, TransformStream } from "web-streams-polyfill";
const g = globalThis;
const timers = new Map(); let timerSeq = 0, now = 0;
g.setTimeout = (fn, ms, ...a) => { const id = ++timerSeq; timers.set(id, { due: now + Math.max(0, +ms || 0), fn, a }); return id; };
g.clearTimeout = id => { timers.delete(id); };
g.setInterval = (fn, ms, ...a) => { const id = ++timerSeq; const t = { due: now + Math.max(1, +ms || 0), fn, a, every: Math.max(1, +ms || 0) }; timers.set(id, t); return id; };
g.clearInterval = g.clearTimeout;
// Runs the earliest due timer (ties: oldest first). False when none is left.
g.__pdftext_runTimer = () => {
  let id = 0, t = null;
  for (const [k, v] of timers) if (!t || v.due < t.due) { id = k; t = v; }
  if (!t) return false;
  now = Math.max(now, t.due);
  if (t.every) t.due = now + t.every; else timers.delete(id);
  if (typeof t.fn === "function") t.fn(...t.a);
  return true;
};
g.__pdftext_clearTimers = () => timers.clear();
// pdf.js's modern build calls Math.sumPrecise; an engine without it takes a fallback path with different text. Correctly
// rounded sum (Shewchuk / Python fsum), as the proposal specifies (same as test/node-reference.mjs).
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
g.queueMicrotask ??= fn => { Promise.resolve().then(fn); };
const noop = () => {};
g.console ??= {};
for (const k of ["log", "warn", "error", "info", "debug", "trace", "time", "timeEnd", "group", "groupEnd", "assert"]) if (typeof g.console[k] !== "function") g.console[k] = noop;
g.ReadableStream ??= ReadableStream; g.WritableStream ??= WritableStream; g.TransformStream ??= TransformStream;
// A real copy: pdf.js's worker clears the arrays it just sent (OperatorList.flush, text chunks), so an identity
// "clone" hands the main thread emptied arrays. Transferred ArrayBuffers are passed as they are.
g.structuredClone ??= (value, options) => {
  const transfer = new Set(options?.transfer ?? []);
  const seen = new Map();
  const copy = v => {
    if (v === null || typeof v !== "object") return v;
    if (seen.has(v)) return seen.get(v);
    if (v instanceof ArrayBuffer) { const c = transfer.has(v) ? v : v.slice(0); seen.set(v, c); return c; }
    if (ArrayBuffer.isView(v)) {
      const buf = copy(v.buffer);
      const c = v instanceof DataView ? new DataView(buf, v.byteOffset, v.byteLength) : new v.constructor(buf, v.byteOffset, v.length);
      seen.set(v, c); return c;
    }
    if (v instanceof Date) return new Date(v.getTime());
    if (v instanceof RegExp) return new RegExp(v.source, v.flags);
    if (v instanceof Map) { const c = new Map(); seen.set(v, c); for (const [k, x] of v) c.set(copy(k), copy(x)); return c; }
    if (v instanceof Set) { const c = new Set(); seen.set(v, c); for (const x of v) c.add(copy(x)); return c; }
    if (Array.isArray(v)) { const c = new Array(v.length); seen.set(v, c); for (let i = 0; i < v.length; i++) c[i] = copy(v[i]); return c; }
    if (v instanceof Error) { const c = new v.constructor(v.message); seen.set(v, c); c.name = v.name; if (typeof v.stack === "string") c.stack = v.stack; return c; }
    const c = {}; seen.set(v, c);
    for (const k of Object.keys(v)) { const x = v[k]; if (typeof x !== "function") c[k] = copy(x); }
    return c;
  };
  return copy(value);
};
g.navigator ??= { userAgent: "QuickJS", platform: "", language: "he" };
if (!g.TextDecoder) {
  g.TextDecoder = class {
    // As the WHATWG Encoding standard: BOM stripped unless ignoreBOM, invalid sequences -> U+FFFD, or a TypeError when
    // fatal (pdf.js's stringToPDFString relies on that throw to fall back to PDFDocEncoding).
    constructor(label = "utf-8", opts = {}) {
      const l = String(label).trim().toLowerCase();
      this.enc = l === "utf8" || l === "unicode-1-1-utf-8" ? "utf-8" : l === "utf-16" ? "utf-16le" : l;
      if (!["utf-8", "utf-16le", "utf-16be", "latin1", "iso-8859-1", "windows-1252", "ascii", "us-ascii"].includes(this.enc))
        throw new RangeError(`TextDecoder: encoding ${label} is not supported`);
      this.fatal = !!opts.fatal; this.ignoreBOM = !!opts.ignoreBOM;
    }
    get encoding() { return this.enc; }
    decode(input) {
      if (input === undefined) return "";
      const b = input instanceof Uint8Array ? input : ArrayBuffer.isView(input) ? new Uint8Array(input.buffer, input.byteOffset, input.byteLength) : new Uint8Array(input);
      const out = [];
      let s = "";
      const flush = () => { if (out.length) { s += String.fromCharCode.apply(null, out); out.length = 0; } };
      const push = u => { out.push(u); if (out.length >= 8192) flush(); };
      const bad = () => { if (this.fatal) throw new TypeError("The encoded data was not valid for encoding " + this.enc); push(0xfffd); };
      const n = b.length;
      if (this.enc === "utf-16le" || this.enc === "utf-16be") {
        const be = this.enc === "utf-16be";
        let i = 0;
        if (!this.ignoreBOM && n >= 2 && (be ? b[0] === 0xfe && b[1] === 0xff : b[0] === 0xff && b[1] === 0xfe)) i = 2;
        for (; i + 1 < n; i += 2) {
          const u = be ? (b[i] << 8) | b[i + 1] : b[i] | (b[i + 1] << 8);
          if (u >= 0xd800 && u <= 0xdbff) {
            const v = i + 3 < n ? (be ? (b[i + 2] << 8) | b[i + 3] : b[i + 2] | (b[i + 3] << 8)) : -1;
            if (v >= 0xdc00 && v <= 0xdfff) { push(u); push(v); i += 2; } else bad();
          } else if (u >= 0xdc00 && u <= 0xdfff) bad();
          else push(u);
        }
        if (i < n) bad();
        flush();
        return s;
      }
      if (this.enc === "utf-8") {
        let i = 0;
        if (!this.ignoreBOM && n >= 3 && b[0] === 0xef && b[1] === 0xbb && b[2] === 0xbf) i = 3;
        while (i < n) {
          const c = b[i];
          if (c < 0x80) { push(c); i++; continue; }
          let need, cp, lo = 0x80, hi = 0xbf;
          if (c >= 0xc2 && c <= 0xdf) { need = 1; cp = c & 0x1f; }
          else if (c >= 0xe0 && c <= 0xef) { need = 2; cp = c & 0x0f; if (c === 0xe0) lo = 0xa0; if (c === 0xed) hi = 0x9f; }
          else if (c >= 0xf0 && c <= 0xf4) { need = 3; cp = c & 0x07; if (c === 0xf0) lo = 0x90; if (c === 0xf4) hi = 0x8f; }
          else { bad(); i++; continue; }
          let j = i + 1, ok = true;
          for (let k = 0; k < need; k++, j++) {
            const d = b[j];
            if (j >= n || d < lo || d > hi) { ok = false; break; }
            lo = 0x80; hi = 0xbf;
            cp = (cp << 6) | (d & 0x3f);
          }
          if (!ok) { bad(); i = j; continue; }   // the maximal valid prefix becomes one U+FFFD
          if (cp >= 0x10000) { cp -= 0x10000; push(0xd800 + (cp >> 10)); push(0xdc00 + (cp & 0x3ff)); } else push(cp);
          i = j;
        }
        flush();
        return s;
      }
      if (this.enc !== "x-user-defined") {   // WHATWG: latin1, iso-8859-1 and ascii are all windows-1252
        const W = [0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
                   0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178];
        for (let i = 0; i < n; i++) push(b[i] >= 0x80 && b[i] < 0xa0 ? W[b[i] - 0x80] : b[i]);
      } else {
        for (let i = 0; i < n; i++) push(b[i]);
      }
      flush();
      return s;
    }
  };
}
if (!g.TextEncoder) {
  g.TextEncoder = class {
    get encoding() { return "utf-8"; }
    encode(str = "") {
      const out = [];
      for (const ch of str) {
        let c = ch.codePointAt(0);
        if (c < 0x80) out.push(c);
        else if (c < 0x800) out.push(0xc0 | (c >> 6), 0x80 | (c & 63));
        else if (c < 0x10000) out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
        else out.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
      }
      return new Uint8Array(out);
    }
  };
}
if (!g.URL) {
  g.URL = class {
    constructor(u, base) { const s = String(u); if (!/^[a-z][a-z0-9+.-]*:/i.test(s) && !base) throw new TypeError("Invalid URL"); this.href = s; this.protocol = (s.match(/^[a-z][a-z0-9+.-]*:/i) || [""])[0]; }
    toString() { return this.href; }
  };
}
// Stubs for browser classes pdf.js touches at load or in code paths text extraction does not use.
g.Blob ??= class { constructor(parts = [], opts = {}) { this.parts = parts; this.type = opts.type || ""; } };
g.URL.createObjectURL ??= () => "blob:qjs"; g.URL.revokeObjectURL ??= () => {};
g.DOMMatrix ??= class { constructor(m) { [this.a, this.b, this.c, this.d, this.e, this.f] = m || [1, 0, 0, 1, 0, 0]; } };
g.Path2D ??= class { addPath() {} moveTo() {} lineTo() {} bezierCurveTo() {} rect() {} closePath() {} };
g.ImageData ??= class { constructor(d, w, h) { this.data = d; this.width = w; this.height = h; } };
g.EventTarget ??= class { addEventListener() {} removeEventListener() {} dispatchEvent() { return true; } };
g.Event ??= class { constructor(type) { this.type = type; } };
g.AbortController ??= class { constructor() { this.signal = { aborted: false, addEventListener() {}, removeEventListener() {} }; } abort() { this.signal.aborted = true; } };
g.performance ??= { now: () => Date.now() };
g.crypto ??= { getRandomValues: a => { for (let i = 0; i < a.length; i++) a[i] = (Math.random() * 256) | 0; return a; } };
g.FinalizationRegistry ??= class { register() {} unregister() {} };
g.WeakRef ??= class { constructor(v) { this.v = v; } deref() { return this.v; } };
g.Headers ??= class { constructor() { this.m = new Map(); } get(k) { return this.m.get(k) ?? null; } set(k, v) { this.m.set(k, v); } has(k) { return this.m.has(k); } };
g.Request ??= class { constructor(url, init = {}) { this.url = url; Object.assign(this, init); } };
g.Response ??= class { constructor(body, init = {}) { this.body = body; this.status = init.status ?? 200; this.ok = this.status < 300; this.headers = new g.Headers(); } };
g.fetch ??= () => Promise.reject(new Error("fetch is not available in QuickJS"));
g.XMLHttpRequest ??= class { open() { throw new Error("XMLHttpRequest is not available in QuickJS"); } };
g.MessageChannel ??= class { constructor() { this.port1 = { postMessage() {}, close() {} }; this.port2 = { postMessage() {}, close() {} }; } };
g.OffscreenCanvas ??= class { constructor(w, h) { this.width = w; this.height = h; } getContext() { return null; } };
g.Image ??= class {};
class QjsAbortSignal extends g.EventTarget {
  constructor() { super(); this.aborted = false; this.reason = undefined; this.onabort = null; }
  throwIfAborted() { if (this.aborted) throw this.reason; }
  static abort(reason) { const s = new QjsAbortSignal(); s.aborted = true; s.reason = reason; return s; }
  static timeout() { return new QjsAbortSignal(); }
  static any() { return new QjsAbortSignal(); }
}
g.AbortSignal ??= QjsAbortSignal;
g.AbortController = class { constructor() { this.signal = new g.AbortSignal(); } abort(reason) { this.signal.aborted = true; this.signal.reason = reason; } };
