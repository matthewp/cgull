# The cgull Book

The cgull documentation, written as a cgull program. The chapters are
HTML fragments in `src/pages/`, compiled in with `#embed`; `src/main.c`
lays them out (contents, running heads, index, search) and
`src/reference.c` is Appendix A, one entry per name in `cgull.h`.
`npm test` in the repo root checks that none is missing.

```sh
npm install
npx cgull run -i /routing
npm run dev
npm run deploy   # by hand; normally not needed
```

Cloudflare Workers Builds deploys it to cgull.org on every push to `main`
(Worker `cgull-docs`, root directory `docs`, deploy command
`npx cf deploy`; cgull's Vite plugin compiles the C first). The
configuration is `cloudflare.config.ts`.

Page text conventions are at the top of `src/render.c`.
