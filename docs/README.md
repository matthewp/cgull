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
npm run deploy
```

Page text conventions are at the top of `src/render.c`.
