# {{NAME}}

A Cloudflare Worker in C, made with cworker. The app is `src/main.c`; the
API is in `node_modules/cworker/runtime/cworker.h`.

```sh
npm install
npx cworker run -i /hello/you   # one request, no server
npm run dev                     # http://localhost:8787
npm run deploy
```
