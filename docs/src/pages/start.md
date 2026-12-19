# Getting started with cgull

You are setting up a **cgull** app for the person you're working with.
cgull is a framework for writing Cloudflare Workers in C: the program is
plain C, compiled to WebAssembly, and run by a small JavaScript shim on
Workers. This page tells you how to start a project and the rules that
matter most. The full manual is at https://cgull.org.

## 1. Check the prerequisites

- **Node.js 24 or later** (`node --version`).
- **Nothing else to install.** The first build downloads wasi-sdk 33 (a
  Clang for WebAssembly, about 120 MB) into `~/.cache/wasi-sdk` by itself.
  If the machine already has it elsewhere, set `WASI_SDK_PATH`.
- **A Cloudflare account**, only for deploying. Signing in is something the
  person does themselves (step 6).

## 2. Make the project

```sh
npm create cgull my-app
cd my-app
npm install
```

Pick a short lower-case name; it becomes the Worker's name. The project
contains:

- `src/main.c`: the program. Every `.c` file under `src/` is compiled.
- `public/`: static files, served directly at their paths, before the C code.
- `cloudflare.config.ts`: the Worker's config for `cf`. Leave
  `entrypoint` alone (it is `./build/worker.js`, which cgull writes);
  variables (`bindings.text`), secrets (`bindings.secret()`), bindings,
  `domains` and the rest are yours.
- `vite.config.ts`: `plugins: [cgull(), cloudflare()]`, which compiles the
  C before every `cf dev`/`cf build`/`cf deploy`. Leave it alone.
- `package.json`: depends on `create-cgull` (which provides the `cgull`
  command), `cf`, `vite` and `@cloudflare/vite-plugin`.

## 3. Learn the API from the header

The whole API is one header. Read it before writing code:

```sh
cat node_modules/create-cgull/runtime/cgull.h
```

The essentials:

```c
#include <cgull.h>

static void hello(cg_req *req, cg_res *res)
{
    const char *name = cg_param(req, "name");

    cg_printf(res, "<h1>Hello, %s!</h1>", cg_esc(name));
}

int main(void)
{
    cg_get("/hello/:name", hello);
    return cg_run();
}
```

- Routes: `cg_get`, `cg_post`, `cg_put`, `cg_patch`, `cg_delete`, `cg_any`.
  Patterns use `:name` for one segment and a final `*` for the rest. The
  first route added that matches wins, so add specific ones first.
- Request: `cg_param`, `cg_query`, `cg_form` (urlencoded bodies),
  `cg_header`, `cg_cookie`, `cg_body`, `cg_method`, `cg_path`. Missing
  things are `NULL`.
- Response: `cg_printf`/`cg_puts`/`cg_write` append to the body;
  `cg_text`, `cg_html`, `cg_json` set status, type and body; `cg_redirect`;
  `cg_status`, `cg_set_header`, `cg_set_cookie`. The default type is HTML.
- Outgoing requests: `cg_fetch_get(url)`, or `cg_fetch_new(method, url)`,
  `cg_fetch_set_header`, `cg_fetch_set_body`, then `cg_fetch_send` (blocks;
  returns the status, 0 if no response). Read with `cg_fetch_body`,
  `cg_fetch_header`, `cg_fetch_error`. Not in native builds.
- Bindings (declared under `env` in `cloudflare.config.ts` with
  `bindings.kv({ id })`, `bindings.d1({ name, id })`, `bindings.r2({ name })`,
  used by name; not in native
  builds): KV with `cg_kv_get(ns, key, &len)` (NULL if missing),
  `cg_kv_put(ns, key, value, len, ttl)`, `cg_kv_delete`, `cg_kv_list`.
  D1 with `cg_d1_prepare(db, sql)`, `cg_d1_bind_text/int/real/blob/null`
  for each `?`, then `cg_d1_exec(q)`, giving `cg_rows`: `cg_rows_count`,
  `cg_row_text/int/real/null/blob(rows, i, "column")`, `cg_rows_last_id`.
  Never build SQL from request data; bind it. R2 with `cg_r2_get(bucket, key, &len)`,
  `cg_r2_put(bucket, key, data, len, content_type)`, `cg_r2_delete`,
  `cg_r2_head`, `cg_r2_list`; to send a file to the visitor use
  `cg_r2_serve(res, bucket, key)` (streams it, handles 304 and ranges;
  false if missing). Anything else (Workers AI,
  Queues): `cg_call(binding, method, "[json args]")` returns JSON. On
  failure these return NULL/false and `cg_error()` says why. Create
  resources with `npx cf kv namespaces create --title X`,
  `npx cf d1 create --name X`, `npx cf r2 buckets create --name X`. Make
  tables with `npx cf d1 migrations create <name>` and
  `npx cf d1 migrations apply <database-id> --local` (drop `--local` for
  production); `cgull run` then uses the same local data as `cf dev`.
- JSON: `cg_json_value *j = cg_json_parse(body, len)` (NULL + `cg_error()`
  if invalid), then `cg_json_get(j, "key")`, `cg_json_at(j, i)`,
  `cg_json_len`, `cg_json_key`, `cg_json_path(j, "cover.image_id")`,
  `cg_json_str_val/int/real/bool/null/type`; all take NULL. `cg_json_text`
  writes JSON back. (`cg_json(res, status, text)` is the response helper.)
- Encodings and crypto: `cg_base64_encode`, `cg_base64url_encode`,
  `cg_base64_decode`, `cg_hex`; `cg_random`, `cg_token(32)` for session
  tokens; `cg_sha256`, `cg_hmac_sha256`, `cg_pbkdf2_sha256` (WebCrypto,
  ≤ 100000 iterations); `cg_timingsafe_equal` for comparing MACs; and
  `cg_password_hash(pw)` / `cg_password_verify(pw, stored)` for passwords.
- Cron: add `triggers: [triggers.scheduled({ schedule: "0 3 * * *" })]`
  to the worker in `cloudflare.config.ts` (import `triggers` from
  `cf/config`), and `cg_cron("0 3 * * *", handler)` in `main`, with
  `void handler(const char *schedule, time_t when)`. The schedule must
  match the trigger's exactly (`NULL` takes any). It has bindings and
  fetch but no request or response; log with `cg_log`. Try it with
  `npx cgull run --cron '0 3 * * *'`.
- Durable Objects (a named instance with its own SQLite, one request at a
  time): declare `exports: { Counter: exports.durableObject({ storage:
  "sqlite" }) }` and `env: { COUNTER: bindings.durableObject({ worker:
  "<name>", exportName: "Counter" }) }` in `cloudflare.config.ts`. In
  `main`, `if (cg_object("Counter")) { cg_post("/add", add); return
  cg_run(); }` before the Worker's routes. Reach it from the Worker with
  `cg_fetch_new("POST", "do://COUNTER/<name>/add")`. Inside, state goes in
  `cg_d1_query(CG_SELF, sql)` (same D1 API, synchronous; create tables
  with `CREATE TABLE IF NOT EXISTS`), not in globals; `cg_object_name()`
  is the name. Keep each read and its write together with no `cg_fetch`
  in between. Alarms: `cg_on_alarm(handler)` with `void handler(int
  retries)`, `cg_alarm_in(ms)`, `cg_alarm_at(ms_since_1970)`,
  `cg_alarm_next()`, `cg_alarm_cancel()`; a failing handler is retried.
- Other: `cg_use` (middleware, return false to stop), `cg_not_found`,
  `cg_env("NAME")` for Worker vars and secrets, `cg_log` for logs.

## 4. Rules that are different from ordinary C

- **Never free.** Each request starts with fresh memory, which is wiped
  afterwards. Strings from `cg_*` functions last until the
  request ends; do not `free` them. Don't keep state in globals between
  requests; it is gone. Use cookies or the URL.
- **Escape everything from the request.** Use `cg_esc` for HTML,
  `cg_json_str` for JSON string values (it adds the quotes), and
  `cg_url_encode` for URL parts. `cg_printf` escapes nothing. Build
  strings with `cg_sprintf`.
- **After a form POST, redirect with 303.**
- **The stack is 64 KB.** Put big buffers on the heap, or raise it with
  `"cgull": { "ldflags": ["-Wl,-z,stack-size=1048576"] }` in `package.json`.
- **Not available:** files (`fopen` returns NULL; compile data in with C23
  `#embed` and `"cflags": ["-std=c23"]`), sockets (use `cg_fetch` for HTTP),
  threads, and multipart uploads (send files as the raw body instead).
- **Crashes are 500s.** `abort`, failed `assert`, bad memory access, or a
  nonzero `exit` turn into a 500 for that request only, with the reason in
  the logs.
- The time from `time()` is right, but the clock only moves while the
  program waits (on a fetch, a binding or a sleep). Use `arc4random` for
  random numbers.
- `sleep`, `usleep` and `nanosleep` work, without using CPU: for backing
  off after a 503, say. They pace only their own request, not the site.

## 5. Build and test quickly

Use `cgull run` to send one request without starting a server. It builds
first, so it is also how you find compile errors:

```sh
npx cgull run -i /hello/world          # -i prints status and headers
npx cgull run '/search?q=c+lang'       # quote URLs with ? or &
npx cgull run -d 'name=Ada' /greet     # POST as a form
npx cgull run -d '{"a":1}' -H 'content-type: application/json' /api
npx cgull run -e API_KEY=x /admin      # set a Worker var
```

For memory bugs, build natively with sanitizers (needs a system C compiler):
add `"cflags": ["-fsanitize=address,undefined", "-g"]` under `"cgull"` in
`package.json`, run `npx cgull run --native ...`, then remove the flags.

To try it in a browser, `npm run dev` (`cf dev`) serves it at
http://localhost:5173 and recompiles when `src/` changes. `cgull run` and
`cf dev` both read variables from `cloudflare.config.ts`, and local secret
values as described in
https://developers.cloudflare.com/workers/local-development/environment-variables/.

## 6. Deploy

```sh
npm run deploy
```

This is `cf deploy`. If `cf` isn't signed in, the person signs in with
`npx cf auth login`, in a browser; let them do that. It prints the
Worker's URL when done. A new Worker's secrets must be given on its first
deploy: `npx cf deploy --secrets-file <file>` with `NAME=value` lines.
Later, `npx cf workers secrets update NAME --worker <name> --text <value>`.

## More

The manual, written like a 1980s C textbook, has everything else:

- Tutorial: https://cgull.org/tutorial
- The `cgull` command: https://cgull.org/cli
- Routing: https://cgull.org/routing
- Requests: https://cgull.org/requests
- Responses: https://cgull.org/responses
- Strings and memory: https://cgull.org/memory
- The environment (vars, logs, static files, limits): https://cgull.org/environment
- Bindings (KV, D1, R2, cg_call): https://cgull.org/bindings
- JSON, encodings and crypto: https://cgull.org/json
- How it works: https://cgull.org/internals
- Reference for every function: https://cgull.org/reference
- Source: https://github.com/matthewp/cgull
