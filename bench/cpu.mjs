// CPU time per request, as Cloudflare measured it, from Workers analytics
// (GraphQL). Needs CLOUDFLARE_ACCOUNT_ID and CLOUDFLARE_API_TOKEN (with
// Account Analytics read).
//   node cpu.mjs <since, ISO time> <worker> [worker ...]
// Analytics lags a few minutes behind, and samples busy Workers, so the
// counts may be under what was sent.
const [since, ...workers] = process.argv.slice(2);
const { CLOUDFLARE_ACCOUNT_ID: account, CLOUDFLARE_API_TOKEN: token } = process.env;
if (!since || !workers.length || !account || !token) {
	console.error("usage: CLOUDFLARE_ACCOUNT_ID=... CLOUDFLARE_API_TOKEN=... node cpu.mjs <since> <worker>...");
	process.exit(1);
}

const query = `query ($account: String!, $worker: String!, $since: Time!) {
	viewer { accounts(filter: { accountTag: $account }) {
		workersInvocationsAdaptive(limit: 1, filter: { scriptName: $worker, datetime_geq: $since }) {
			sum { requests errors }
			quantiles { cpuTimeP50 cpuTimeP90 cpuTimeP99 cpuTimeP999 }
		}
	} }
}`;

const ms = (us) => (us / 1000).toFixed(2).padStart(8);
console.log("worker".padEnd(20), "requests errors", "   p50 ms   p90 ms   p99 ms p99.9 ms");
for (const worker of workers) {
	const res = await fetch("https://api.cloudflare.com/client/v4/graphql", {
		method: "POST",
		headers: { Authorization: `Bearer ${token}`, "Content-Type": "application/json" },
		body: JSON.stringify({ query, variables: { account, worker, since } }),
	});
	const body = await res.json();
	if (body.errors?.length) throw new Error(JSON.stringify(body.errors));
	const [row] = body.data.viewer.accounts[0].workersInvocationsAdaptive;
	if (!row) {
		console.log(worker.padEnd(20), "no data yet");
		continue;
	}
	const q = row.quantiles;
	console.log(worker.padEnd(20), String(row.sum.requests).padStart(8), String(row.sum.errors).padStart(6),
		ms(q.cpuTimeP50), ms(q.cpuTimeP90), ms(q.cpuTimeP99), ms(q.cpuTimeP999));
}
