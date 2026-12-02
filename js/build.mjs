// Bundles polyfills.mjs (with web-streams-polyfill) into gen/polyfills.js, a plain script the DLL compiles in.
// Run after changing polyfills.mjs: npm ci && node build.mjs (then commit gen/polyfills.js).
import { build } from "esbuild";
await build({
  entryPoints: [new URL("./polyfills.mjs", import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1")],
  bundle: true, format: "iife", platform: "neutral", mainFields: ["module", "main"], target: "es2022",
  outfile: new URL("./gen/polyfills.js", import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1"),
  legalComments: "inline", logLevel: "warning",
});
