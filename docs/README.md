# The cworker Book

The cworker documentation, written as a cworker program. The chapters are
HTML fragments in `src/pages/`, compiled in with `#embed`; `src/main.c`
lays them out (contents, running heads, index, search) and
`src/reference.c` is Appendix A, one entry per name in `cworker.h`.
`npm test` in the repo root checks that none is missing.

```sh
npm install
npx cworker run -i /routing
npm run dev
npm run deploy
```

Page text conventions are at the top of `src/render.c`.
