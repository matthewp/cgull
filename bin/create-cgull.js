#!/usr/bin/env node
// `npm create cgull <dir>` runs this: it is `cgull new <dir>`.
process.argv.splice(2, 0, "new");
await import("./cgull.js");
