# cgull

Write Cloudflare Workers in C. The manual is **[The cgull Book](https://cgull.org)**.

```c
#include <cgull.h>

static void hello(cg_req *req, cg_res *res) {
	cg_printf(res, "<h1>Hello, %s!</h1>", cg_esc(cg_param(req, "name")));
}

int main(void) {
	cg_get("/hello/:name", hello);
	return cg_run();
}
```

```sh
npm create cgull my-app && cd my-app && npm install
npx cgull run -i /hello/you   # one request, no server
npm run dev                     # cf dev, on :5173
npm run deploy                  # cf deploy
```

The npm package is `create-cgull`, so that `npm create cgull` works; it
also provides the `cgull` command used inside a project. The first build
downloads wasi-sdk 33 into `~/.cache/wasi-sdk` (or uses
`$WASI_SDK_PATH`).

## How it works

A cgull program is a CGI program. `cgull build` compiles `src/**/*.c`
with the runtime (`runtime/cgull.c`) to a WASI module, `build/app.wasm`.
Next to it, it writes a small Worker (`build/worker.js`) and the shim it
uses (`runtime/shim.js`). A project is an ordinary `cf` project:
`cloudflare.config.ts` points at `build/worker.js`, and cgull's Vite
plugin (`create-cgull/vite`) compiles the C before `cf dev`, `cf build`
and `cf deploy`.

For each request the shim runs the module from `main()` with fresh
memory. The request goes in the CGI way, as environment variables (`REQUEST_METHOD`,
`REQUEST_URI`, `HTTP_*`, ...) and stdin. The shim then parses what the
program writes to stdout (headers, a blank line, the body) into a
`Response`. It implements only the WASI calls a CGI program needs.
Instances are reused, for speed, but after each request the instance's
memory is reset to how it was before the program first ran, so:

- **Never free anything.** All memory goes when the request ends. Strings
  from `cg_*` functions are valid for the whole request.
- **No state carries over between requests.** Each one starts from `main()`.
- **A crash only takes down its own request.** `abort()`, a failed
  `assert()`, a bad memory access or a nonzero exit gives a 500, and
  the message goes to the Worker's logs.

Because the contract is plain CGI, the same code builds natively:
`cgull build --native` makes `build/app`, which runs under any CGI server
and works with gdb and sanitizers. `cgull run --native` sends it a request.

## The API

All of it is in [`runtime/cgull.h`](runtime/cgull.h).

- **Routing:** `cg_get/post/put/patch/delete/any(pattern, handler)`, with
  `:name` and trailing `*` segments. `cg_use(middleware)` runs before every
  handler, and returning false stops the request. `cg_not_found(handler)`
  replaces the 404 page. Unknown methods get a 405 with `Allow`, and HEAD
  falls back to GET.
- **Request:** `cg_method`, `cg_path`, `cg_param`, `cg_query`, `cg_header`,
  `cg_cookie`, `cg_form` (urlencoded bodies), `cg_body`.
- **Response:** `cg_status`, `cg_set_header`/`cg_add_header`,
  `cg_set_cookie`, `cg_write`/`cg_puts`/`cg_printf`, and the shortcuts
  `cg_text`, `cg_html`, `cg_json`, `cg_redirect`.
- **Strings:** `cg_esc` (HTML), `cg_json_str`, `cg_url_encode`,
  `cg_sprintf`.
- **Outgoing requests:** `cg_fetch_new`, `cg_fetch_set_header`,
  `cg_fetch_set_body`, `cg_fetch_send` (blocks while the Worker waits,
  using JSPI), `cg_fetch_status`, `cg_fetch_body`, `cg_fetch_header`,
  `cg_fetch_error`, and the shortcut `cg_fetch_get(url)`.
- **Bindings:** KV (`cg_kv_get`, `cg_kv_put`, `cg_kv_delete`,
  `cg_kv_list`), D1 (`cg_d1_prepare`, `cg_d1_bind_*`, `cg_d1_exec`, read
  with `cg_row_text`/`cg_row_int`/...), R2 (`cg_r2_get`, `cg_r2_put`,
  `cg_r2_delete`, `cg_r2_head`, `cg_r2_list`, and `cg_r2_serve`, which
  streams an object as the response), and `cg_call` for any other
  binding's methods, JSON in and out. `cg_error()` says why one failed.
- **JSON:** `cg_json_parse`, then `cg_json_get`/`cg_json_at`/`cg_json_path`
  and `cg_json_str_val`/`cg_json_int`/... to read; `cg_json_text` to write.
- **Encodings and crypto:** base64/base64url and hex; `cg_random` and
  `cg_token`; SHA-256, HMAC-SHA256 and PBKDF2 through WebCrypto;
  `cg_timingsafe_equal`; `cg_password_hash`/`cg_password_verify`.
- **Cron:** `cg_cron(schedule, handler)` runs a handler when a cron
  trigger fires; `cgull run --cron <schedule>` fires one locally.
- **Durable Objects:** `cg_object("Name")` in `main` registers an
  object's routes; the Worker reaches it with `cg_fetch` at
  `do://BINDING/name/path`. State lives in the object's SQLite, through
  the D1 functions with `CG_SELF`. Alarms: `cg_on_alarm`, `cg_alarm_in`,
  `cg_alarm_at`, `cg_alarm_next`, `cg_alarm_cancel`.
- **Env and logs:** `cg_env("NAME")` reads Worker vars and secrets.
  `cg_log(...)` writes to the Worker's logs. `CGULL_VERSION` is the
  version string.

Files in `public/` are served as static assets before the C code runs.
Extra compiler flags go in `package.json`:
`"cgull": { "cflags": ["-DFOO"], "ldflags": [] }`.

## Developing cgull

```sh
npm test          # builds test/fixture as wasm and natively; checks both
```

`npm test` also builds `docs/`, the cgull Book, and checks that its
Appendix A covers every name in `cgull.h`. Add an entry to
`docs/src/reference.c` whenever the header gains one.

## Releasing

Bump `version` in `package.json`, commit, and push a tag named after it:

```sh
git tag v0.3.0 && git push origin main v0.3.0
```

`.github/workflows/release.yml` then tests, publishes `create-cgull` to npm
with trusted publishing (no token; npm trusts that workflow) and makes the
GitHub release. The Book is deployed by Cloudflare Workers Builds whenever
`main` changes.

## Documentation

The full manual is `docs/`, itself a cgull program, deployed at
https://cgull.org. Cloudflare Workers Builds deploys it from `main`
(root directory `docs`); `npm run deploy` in `docs/` does it by hand.

## Not yet

- Service bindings as `cg_fetch` addresses.
- Streaming responses: output is buffered until the handler returns.
- Multipart form bodies.

## License

BSD 3-Clause; see [LICENSE](LICENSE). The fonts in `docs/public/fonts` have
their own licenses, listed in [LICENSES.md](docs/public/fonts/LICENSES.md).
