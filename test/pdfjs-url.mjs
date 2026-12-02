// Prints the pdfjs-dist dependency (the pdf.js fork tgz URL) of the host app's package.json.
import { readFileSync } from "node:fs";
console.log(JSON.parse(readFileSync(process.argv[2], "utf8")).dependencies["pdfjs-dist"]);
