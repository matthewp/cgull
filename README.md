# cworker

Write Cloudflare Workers in C.

```c
#include <cworker.h>

static void hello(cw_req *req, cw_res *res) {
	cw_printf(res, "<h1>Hello, %s!</h1>", cw_esc(cw_param(req, "name")));
}

int main(void) {
	cw_get("/hello/:name", hello);
	return cw_run();
}
```

```sh
npx cworker new my-app && cd my-app && npm install
npx cworker run -i /hello/you   # one request, no server
npm run dev                     # wrangler dev on :8787
npm run deploy                  # wrangler deploy
```

The first build downloads wasi-sdk 33 into `~/.cache/wasi-sdk` (or uses
`$WASI_SDK_PATH`).

## How it works

A cworker program is a CGI program. `cworker build` compiles `src/**/*.c`
with the runtime (`runtime/cworker.c`) to a WASI module, `build/app.wasm`.
Next to it, it writes a small Worker (`build/worker.js`) and the shim it
uses (`runtime/shim.js`).

For each request the shim starts a fresh instance of the module. The
request goes in the CGI way, as environment variables (`REQUEST_METHOD`,
`REQUEST_URI`, `HTTP_*`, ...) and stdin. The shim then parses what the
program writes to stdout (headers, a blank line, the body) into a
`Response`. It implements only the WASI calls a CGI program needs. The
instance is thrown away after the request, so:

- **Never free anything.** All memory goes when the request ends. Strings
  from `cw_*` functions are valid for the whole request.
- **No state carries over between requests.** Each one starts from `main()`.
- **A crash only takes down its own request.** `abort()`, a failed
  `assert()`, a bad memory access or a nonzero exit gives a 500, and
  the message goes to the Worker's logs.

Because the contract is plain CGI, the same code builds natively:
`cworker build --native` makes `build/app`, which runs under any CGI server
and works with gdb and sanitizers. `cworker run --native` sends it a request.

## The API

All of it is in [`runtime/cworker.h`](runtime/cworker.h).

- **Routing:** `cw_get/post/put/patch/delete/any(pattern, handler)`, with
  `:name` and trailing `*` segments. `cw_use(middleware)` runs before every
  handler, and returning false stops the request. `cw_not_found(handler)`
  replaces the 404 page. Unknown methods get a 405 with `Allow`, and HEAD
  falls back to GET.
- **Request:** `cw_method`, `cw_path`, `cw_param`, `cw_query`, `cw_header`,
  `cw_cookie`, `cw_form` (urlencoded bodies), `cw_body`.
- **Response:** `cw_status`, `cw_set_header`/`cw_add_header`,
  `cw_set_cookie`, `cw_write`/`cw_puts`/`cw_printf`, and the shortcuts
  `cw_text`, `cw_html`, `cw_json`, `cw_redirect`.
- **Strings:** `cw_esc` (HTML), `cw_json_str`, `cw_url_encode`,
  `cw_sprintf`.
- **Env and logs:** `cw_env("NAME")` reads Worker vars and secrets.
  `cw_log(...)` writes to the Worker's logs. `CWORKER_VERSION` is the
  version string.

Files in `public/` are served as static assets before the C code runs.
Extra compiler flags go in `package.json`:
`"cworker": { "cflags": ["-DFOO"], "ldflags": [] }`.

## Developing cworker

```sh
npm test          # builds test/fixture as wasm and natively; checks both
```

`npm test` also builds `docs/`, the cworker Book, and checks that its
Appendix A covers every name in `cworker.h`. Add an entry to
`docs/src/reference.c` whenever the header gains one.

## Documentation

The full manual is `docs/`, itself a cworker program, deployed at
https://cworker-docs.matthew-51c.workers.dev. Deploy it from `docs/` with
`npm run deploy`.

## Not yet

- Async calls from C (`fetch`, KV, D1, R2). JSPI (`WebAssembly.Suspending`)
  works on Workers, so the shim could expose blocking `cw_fetch()` and
  `cw_kv_get()` that suspend the wasm while the promise settles.
- Streaming responses: output is buffered until the handler returns.
- Multipart form bodies and a JSON parser.
