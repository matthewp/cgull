# {{NAME}}

A Cloudflare Worker in C, made with cgull. The app is `src/main.c`; the
API is in `node_modules/cgull/runtime/cgull.h`.

```sh
npm install
npx cgull run -i /hello/you   # one request, no server
npm run dev                     # http://localhost:8787
npm run deploy
```
