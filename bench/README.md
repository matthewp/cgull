# Benchmarks: cgull vs plain JavaScript

`js/worker.js` is the cgull Book (`docs/`) ported line for line to an
ordinary JavaScript Worker. It renders the same chapter files and the same
reference data (extracted from `docs/src/reference.c`), and
`compare.mjs` checks that all 19 test pages come out identical: status,
headers and body.

```sh
cd docs && npx cgull build && cd ../bench
node compare.mjs                          # identical? then both timed in Node
cd c && npm install && npx cf deploy      # the Book on workers.dev as cgull-bench-c
cd ../js && npm install && npx cf deploy  # the twin as cgull-bench-js
```

Both deploy the same way (workers.dev, the same static files), so only
the language differs. Delete them afterwards with
`npx cf workers delete <name> --force`.

## Results (2026-11-29)

2,100 requests to each Worker from Ohio (Cloudflare's CMH edge), 300 each
to `/`, `/tutorial`, `/reference`, `/index`, `/search?q=cookie`,
`/start.md` and a 404, sent at the same time. CPU time is Cloudflare's own
measurement (Workers analytics).

| | cgull | JavaScript |
|---|---|---|
| Time to first byte, median / p90 | 39.2 / 46.6 ms | 38.3 / 46.7 ms |
| CPU per request, p50 | 1.87 ms | 0.46 ms |
| CPU p90 | 2.88 ms | 1.13 ms |
| CPU p99 | 4.04 ms | 2.69 ms |
| CPU p99.9 | 4.97 ms | 12.0 ms |
| Upload, gzipped | 45 KB | 26 KB |
| Errors | 0 | 0 |

Visitors can't tell them apart: the network is 95% of the time. In CPU,
JavaScript is about 4x cheaper at the median. cgull's worst case is
better, because every request starts from the same fresh instance, while
the JS Worker's slowest requests (p99.9) are its first, before V8 has
optimized it.

Where a cgull request's time goes (Node, `/tutorial`):

| | µs |
|---|---|
| Building the environment and imports | 35 |
| `new WebAssembly.Instance` (192 KB of fresh memory) | 145 |
| Running the C program | 220 |
| Request body, parsing stdout, `Response` | 225 |

The fixed part, about 400 µs here and more on Workers, is the per-request
instance and the CGI plumbing; that is the place to make cgull faster.
