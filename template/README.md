# {{NAME}}

A Cloudflare Worker in C, made with cgull. The app is `src/main.c`; the
API is in `node_modules/create-cgull/runtime/cgull.h`, and the manual is at
https://cgull.org.

```sh
npm install
npx cgull run -i /hello/you   # one request, no server
npm run dev                     # cf dev
npm run deploy                  # cf deploy
```
