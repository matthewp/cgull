# Benchmarks: cgull vs plain JavaScript

`js/worker.js` is the cgull Book (`docs/`) ported line for line to an
ordinary JavaScript Worker. It renders the same chapter files and the same
reference data (extracted from `docs/src/reference.c`), and
`compare.mjs` checks that every test page comes out identical: status,
headers and body. The results are written up in the Book's Appendix B,
https://cgull.org/performance.

In Node, both in one process:

```sh
cd docs && npm install && npx cgull build && cd ../bench
node compare.mjs                          # identical? then both timed
```

On Cloudflare:

```sh
cd c && npm install && npx cf deploy && cd ..   # the Book, as cgull-bench-c
cd js && npm install && npx cf deploy && cd ..  # the twin, as cgull-bench-js
node load.mjs https://cgull-bench-c.<you>.workers.dev https://cgull-bench-js.<you>.workers.dev
# a few minutes later, once analytics have caught up:
CLOUDFLARE_ACCOUNT_ID=... CLOUDFLARE_API_TOKEN=... node cpu.mjs <start time> cgull-bench-c cgull-bench-js
```

- `load.mjs` checks the two answer alike, then sends each 300 requests
  to each of seven pages, eight at a time, both at once. It prints time to
  first byte and the start time for `cpu.mjs`.
- `cpu.mjs` reads CPU time per request (p50, p90, p99, p99.9) from Workers
  analytics. The token needs Account Analytics read. Analytics samples
  busy Workers, so its counts may be a little off what was sent.

Both deploy the same way (workers.dev, the same static files), so only
the language differs. Delete them afterwards with
`npx cf workers delete <name> --force`.

## Results (2026-12-02)

2,100 requests to each, from Ohio (Cloudflare's CMH edge):

| CPU per request | cgull | JavaScript |
|---|---|---|
| p50 | 0.76 ms | 0.98 ms |
| p90 | 1.17 ms | 2.39 ms |
| p99 | 3.88 ms | 5.30 ms |
| p99.9 | 6.19 ms | 8.75 ms |
| Time to first byte, median | 76 ms | 68 ms |
| Errors | 0 | 0 |
