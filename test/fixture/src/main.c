// Exercises the whole runtime API; see ../cgull.test.js.
#include <cgull.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "util.h"

static void root(cg_req *req, cg_res *res) {
	cg_puts(res, "root");
}

static void user(cg_req *req, cg_res *res) {
	cg_text(res, 200, cg_sprintf("user=%s post=%s", cg_param(req, "id"),
	                             cg_param(req, "post") ? cg_param(req, "post") : "-"));
}

static void files(cg_req *req, cg_res *res) {
	cg_text(res, 200, cg_sprintf("rest=[%s] path=[%s]", cg_param(req, "*"), cg_path(req)));
}

static void query(cg_req *req, cg_res *res) {
	const char *q = cg_query(req, "q");
	cg_text(res, 200, cg_sprintf("q=%s missing=%s", q ? q : "(null)",
	                             cg_query(req, "nope") ? "set" : "null"));
}

static void form(cg_req *req, cg_res *res) {
	cg_json(res, 201, cg_sprintf("{\"a\":%s,\"b\":%s}", cg_json_str(cg_form(req, "a")),
	                             cg_json_str(cg_form(req, "b"))));
}

static void echo(cg_req *req, cg_res *res) {
	size_t len;
	const char *body = cg_body(req, &len);
	const char *type = cg_header(req, "content-type");
	cg_set_header(res, "Content-Type", type ? type : "application/octet-stream");
	cg_write(res, body, len);
}

static void headers(cg_req *req, cg_res *res) {
	cg_text(res, 200, cg_sprintf("x-thing=%s cookie=%s other=%s", cg_header(req, "X-Thing"),
	                             cg_cookie(req, "session"), cg_cookie(req, "other")));
}

static void cookies(cg_req *req, cg_res *res) {
	cg_set_cookie(res, "a", "1", "Path=/; HttpOnly");
	cg_set_cookie(res, "b", "2", NULL);
	cg_set_header(res, "X-Replaced", "old");
	cg_set_header(res, "x-replaced", "new");
	cg_add_header(res, "X-Evil", cg_query(req, "v"));
	cg_status(res, 204);
}

static void escape(cg_req *req, cg_res *res) {
	cg_printf(res, "%s|%s|%s", cg_esc(cg_query(req, "s")), cg_json_str(cg_query(req, "s")),
	          cg_url_encode(cg_query(req, "s")));
}

static void env(cg_req *req, cg_res *res) {
	const char *v = cg_env("GREETING");
	cg_text(res, 200, cg_sprintf("%s %d %d", v ? v : "(null)", FIXTURE_FLAG, util_double(21)));
}

static void crash(cg_req *req, cg_res *res) {
	abort();
}

static void bail(cg_req *req, cg_res *res) {
	cg_log("bailing out");
	exit(3);
}

static void any(cg_req *req, cg_res *res) {
	cg_text(res, 200, cg_method(req));
}

// For the pooling tests: what a request finds left over from earlier ones.
// ?grow= mallocs and dirties that many bytes; ?wait= fetches a URL, so
// requests overlap.
static int visits;
static char scratch[16];
static void *volatile grown; // so the compiler keeps the malloc

static void fresh(cg_req *req, cg_res *res) {
	visits++;
	int dirty = scratch[0];
	scratch[0] = 1;
	unsigned char *probe = malloc(4096);
	int left = 0;
	for (int i = 0; i < 4096; i++) left |= probe[i];
	memset(probe, 9, 4096);
	const char *grow = cg_query(req, "grow");
	if (grow) {
		size_t n = strtoul(grow, NULL, 10);
		grown = malloc(n);
		memset(grown, 7, n);
	}
	const char *wait = cg_query(req, "wait");
	if (wait) cg_fetch_get(wait);
#ifdef __wasm__
	size_t pages = __builtin_wasm_memory_size(0);
#else
	size_t pages = 0;
#endif
	cg_text(res, 200, cg_sprintf("visits=%d dirty=%d left=%d heap=%p pages=%zu", visits, dirty, left,
	                             (void *)probe, pages));
}

// Sleeps ?ms= milliseconds, with usleep, or nanosleep if ?nano=1, and says
// how long it took by the clock.
static void nap(cg_req *req, cg_res *res) {
	long ms = atol(cg_query(req, "ms"));
	struct timespec a, b;
	clock_gettime(CLOCK_REALTIME, &a);
	if (cg_query(req, "nano")) {
		struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
		nanosleep(&t, NULL);
	} else {
		usleep((useconds_t)ms * 1000);
	}
	clock_gettime(CLOCK_REALTIME, &b);
	long took = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
	cg_text(res, 200, cg_sprintf("%s", took >= ms ? "rested" : "woke early"));
}

static void big(cg_req *req, cg_res *res) {
	int n = atoi(cg_query(req, "n"));
	for (int i = 0; i < n; i++) cg_puts(res, "0123456789");
}

// Fetches ?url= (with ?method= and ?body=) and describes the response.
static void proxy(cg_req *req, cg_res *res) {
	const char *method = cg_query(req, "method");
	cg_fetch *f = cg_fetch_new(method ? method : "GET", cg_query(req, "url"));
	const char *body = cg_query(req, "body");
	if (body) cg_fetch_set_body(f, body, strlen(body));
	cg_fetch_set_header(f, "X-From", "cgull");
	int status = cg_fetch_send(f);
	size_t len;
	const char *got = cg_fetch_body(f, &len);
	const char *echo = cg_fetch_header(f, "x-echo");
	cg_text(res, 200, cg_sprintf("status=%d error=%s echo=%s len=%zu body=%s", status,
	                             cg_fetch_error(f) ? "yes" : "no", echo ? echo : "-", len, got));
}

// Two requests in a row, the second built from the first.
static void chain(cg_req *req, cg_res *res) {
	const char *base = cg_query(req, "base");
	cg_fetch *a = cg_fetch_get(cg_sprintf("%s/first", base));
	cg_fetch *b = cg_fetch_get(cg_sprintf("%s/%s", base, cg_fetch_body(a, NULL)));
	cg_text(res, cg_fetch_status(b), cg_fetch_body(b, NULL));
}

// Bindings: "KV", "DB" and "SVC" in the tests; none in native builds.
static const char *err(void) {
	return cg_error() ? cg_error() : "(none)";
}

static void kv(cg_req *req, cg_res *res) {
	const char *op = cg_param(req, "op"), *key = cg_query(req, "k");
	if (strcmp(op, "put") == 0) {
		const char *v = cg_query(req, "v");
		bool ok = cg_kv_put("KV", key, v, strlen(v), atol(cg_query(req, "ttl") ? cg_query(req, "ttl") : "0"));
		cg_text(res, ok ? 200 : 500, ok ? "ok" : err());
	} else if (strcmp(op, "get") == 0) {
		size_t len;
		const char *v = cg_kv_get("KV", key, &len);
		cg_text(res, 200, v ? cg_sprintf("%s (%zu)", v, len) : cg_sprintf("missing, error=%s", err()));
	} else if (strcmp(op, "delete") == 0) {
		cg_text(res, 200, cg_kv_delete("KV", key) ? "deleted" : err());
	} else if (strcmp(op, "list") == 0) {
		cg_rows *r = cg_kv_list("KV", cg_query(req, "prefix"), 0);
		cg_set_header(res, "Content-Type", "text/plain");
		for (int i = 0; i < cg_rows_count(r); i++) cg_printf(res, "%s;", cg_row_text(r, i, "name"));
	}
}

static void d1(cg_req *req, cg_res *res) {
	const char *op = cg_param(req, "op");
	cg_set_header(res, "Content-Type", "text/plain");
	if (strcmp(op, "setup") == 0) {
		cg_rows *r = cg_d1_query("DB", "CREATE TABLE notes (id INTEGER PRIMARY KEY, title TEXT, "
		                               "score REAL, data BLOB)");
		cg_puts(res, r ? "created" : err());
	} else if (strcmp(op, "add") == 0) {
		cg_d1 *q = cg_d1_prepare("DB", "INSERT INTO notes (title, score, data) VALUES (?, ?, ?)");
		cg_d1_bind_text(q, cg_form(req, "title"));
		const char *score = cg_form(req, "score");
		if (score) cg_d1_bind_real(q, atof(score));
		else cg_d1_bind_null(q);
		cg_d1_bind_blob(q, "\0\1\2", 3);
		cg_rows *r = cg_d1_exec(q);
		if (!r) cg_puts(res, err());
		else cg_printf(res, "changes=%lld id=%lld", cg_rows_changes(r), cg_rows_last_id(r));
	} else if (strcmp(op, "list") == 0) {
		cg_d1 *q = cg_d1_prepare("DB", "SELECT id, title, score, data FROM notes WHERE id >= ? ORDER BY id");
		cg_d1_bind_int(q, 1);
		cg_rows *r = cg_d1_exec(q);
		cg_printf(res, "%d rows, %d columns:", cg_rows_count(r), cg_rows_columns(r));
		for (int i = 0; i < cg_rows_count(r); i++) {
			size_t len;
			cg_row_blob(r, i, "data", &len);
			cg_printf(res, " [%lld %s %s %g blob=%zu]", cg_row_int(r, i, "id"), cg_row_text(r, i, "title"),
			          cg_row_null(r, i, "score") ? "null" : "set", cg_row_real(r, i, "score"), len);
		}
		cg_printf(res, " missing=%s", cg_row_text(r, 0, "nope") ? "?" : "NULL");
	} else if (strcmp(op, "bad") == 0) {
		cg_rows *r = cg_d1_query("DB", "SELEKT nonsense");
		cg_printf(res, "rows=%s error=%s", r ? "yes" : "NULL", cg_error() ? "yes" : "no");
	}
}

static void r2(cg_req *req, cg_res *res) {
	const char *op = cg_param(req, "op"), *key = cg_query(req, "k");
	cg_set_header(res, "Content-Type", "text/plain");
	if (strcmp(op, "put") == 0) {
		const char *v = cg_query(req, "v");
		cg_puts(res, cg_r2_put("FILES", key, v, strlen(v), cg_query(req, "type")) ? "stored" : err());
	} else if (strcmp(op, "get") == 0) {
		size_t len;
		const char *v = cg_r2_get("FILES", key, &len);
		cg_puts(res, v ? cg_sprintf("%s (%zu)", v, len) : cg_sprintf("missing, error=%s", err()));
	} else if (strcmp(op, "head") == 0) {
		cg_rows *r = cg_r2_head("FILES", key);
		if (!r) cg_printf(res, "missing, error=%s", err());
		else cg_printf(res, "%s size=%lld type=%s etag=%s uploaded=%s", cg_row_text(r, 0, "key"),
		               cg_row_int(r, 0, "size"), cg_row_text(r, 0, "content_type"),
		               cg_row_text(r, 0, "etag"), cg_row_text(r, 0, "uploaded"));
	} else if (strcmp(op, "delete") == 0) {
		cg_puts(res, cg_r2_delete("FILES", key) ? "deleted" : err());
	} else if (strcmp(op, "list") == 0) {
		cg_rows *r = cg_r2_list("FILES", cg_query(req, "prefix"), 0);
		for (int i = 0; i < cg_rows_count(r); i++)
			cg_printf(res, "%s:%lld;", cg_row_text(r, i, "key"), cg_row_int(r, i, "size"));
	} else if (strcmp(op, "serve") == 0) {
		if (!cg_r2_serve(res, "FILES", key)) cg_text(res, 404, cg_sprintf("no file, error=%s", err()));
	}
}

// JSON: parses the body and describes it.
static void json_body(cg_req *req, cg_res *res) {
	size_t len;
	const char *body = cg_body(req, &len);
	cg_json_value *j = cg_json_parse(body, len);
	cg_set_header(res, "Content-Type", "text/plain");
	if (!j) {
		cg_printf(res, "error: %s", cg_error());
		return;
	}
	const char *path = cg_query(req, "path");
	if (path) {
		cg_json_value *v = cg_json_path(j, path);
		cg_printf(res, "type=%d str=%s int=%lld real=%g bool=%d null=%d len=%d text=%s",
		          cg_json_type(v), cg_json_str_val(v) ? cg_json_str_val(v) : "(null)", cg_json_int(v),
		          cg_json_real(v), cg_json_bool(v), cg_json_null(v), cg_json_len(v), cg_json_text(v));
		return;
	}
	for (int i = 0; i < cg_json_len(j); i++)
		cg_printf(res, "%s=%s;", cg_json_key(j, i) ? cg_json_key(j, i) : "-", cg_json_text(cg_json_at(j, i)));
	cg_printf(res, " whole=%s", cg_json_text(j));
}

static void encode(cg_req *req, cg_res *res) {
	const char *s = cg_query(req, "s");
	size_t n;
	const char *back = cg_base64_decode(cg_query(req, "d") ? cg_query(req, "d") : cg_base64_encode(s, strlen(s)), &n);
	cg_text(res, 200, cg_sprintf("b64=%s url=%s hex=%s back=%s (%zu)", cg_base64_encode(s, strlen(s)),
	                             cg_base64url_encode(s, strlen(s)), cg_hex(s, strlen(s)),
	                             back ? back : "(invalid)", n));
}

static void crypto(cg_req *req, cg_res *res) {
	const char *op = cg_param(req, "op");
	const char *a = cg_query(req, "a") ? cg_query(req, "a") : "", *b = cg_query(req, "b") ? cg_query(req, "b") : "";
	unsigned char out[64];
	cg_set_header(res, "Content-Type", "text/plain");
	if (strcmp(op, "sha256") == 0) {
		cg_puts(res, cg_sha256(a, strlen(a), out) ? cg_hex(out, 32) : err());
	} else if (strcmp(op, "hmac") == 0) {
		cg_puts(res, cg_hmac_sha256(a, strlen(a), b, strlen(b), out) ? cg_hex(out, 32) : err());
	} else if (strcmp(op, "pbkdf2") == 0) {
		unsigned iterations = (unsigned)atol(cg_query(req, "i"));
		size_t n = (size_t)atol(cg_query(req, "n"));
		cg_puts(res, cg_pbkdf2_sha256(a, b, strlen(b), iterations, out, n) ? cg_hex(out, n) : err());
	} else if (strcmp(op, "token") == 0) {
		const char *t1 = cg_token(32), *t2 = cg_token(32);
		cg_printf(res, "%s %s %zu", t1, strcmp(t1, t2) ? "different" : "SAME", strlen(t1));
	} else if (strcmp(op, "password") == 0) {
		char *stored = cg_password_hash(a);
		if (!stored) {
			cg_puts(res, err());
			return;
		}
		cg_printf(res, "%s right=%d wrong=%d", stored, cg_password_verify(a, stored),
		          cg_password_verify(b, stored));
	} else if (strcmp(op, "verify") == 0) {
		cg_printf(res, "%d", cg_password_verify(a, b));
	} else if (strcmp(op, "equal") == 0) {
		cg_printf(res, "%d", strlen(a) == strlen(b) && cg_timingsafe_equal(a, b, strlen(a)));
	}
}

static void call_svc(cg_req *req, cg_res *res) {
	const char *out = cg_call(cg_query(req, "b") ? cg_query(req, "b") : "SVC", cg_query(req, "m"),
	                          cg_query(req, "args"));
	cg_text(res, 200, out ? out : cg_sprintf("NULL: %s", err()));
}

static bool guard(cg_req *req, cg_res *res) {
	if (strncmp(cg_path(req), "/admin", 6) != 0) return true;
	if (cg_header(req, "authorization")) return true;
	cg_text(res, 401, "no\n");
	return false;
}

static void admin(cg_req *req, cg_res *res) {
	cg_text(res, 200, "admin");
}

static void missing(cg_req *req, cg_res *res) {
	cg_html(res, 404, cg_sprintf("<p>no %s</p>", cg_esc(cg_path(req))));
}

// A request reaching into the room (with a CGULL_ROOM binding).
static void room(cg_req *req, cg_res *res) {
	cg_rows *who = cg_who();
	if (!who) {
		cg_text(res, 500, cg_error());
		return;
	}
	int sent = cg_publish("news", cg_query(req, "say"));
	cg_text(res, 200, cg_sprintf("who=%d first=%s sent=%d", cg_rows_count(who), cg_row_text(who, 0, "status"), sent));
}

// A line protocol over a connection, for the connection tests.
static void conn(cg_conn *c) {
	char line[256];
	cg_conn_printf(c, "hello %s id=%s\r\n", cg_conn_remote(c), cg_conn_id(c));
	while (cg_conn_readline(c, line, sizeof line) >= 0) {
		if (!strncmp(line, "echo ", 5)) {
			cg_conn_printf(c, "%s\r\n", line + 5);
		} else if (!strcmp(line, "getc")) {
			int a = cg_conn_getc(c), b = cg_conn_getc(c);
			cg_conn_printf(c, "got %d %d\r\n", a, b);
		} else if (!strncmp(line, "status ", 7)) {
			cg_set_status(line + 7);
		} else if (!strcmp(line, "who")) {
			cg_rows *r = cg_who();
			if (!r) cg_conn_printf(c, "error %s\r\n", cg_error());
			for (int i = 0; i < cg_rows_count(r); i++)
				cg_conn_printf(c, "%s:%s ", cg_row_text(r, i, "id"), cg_row_text(r, i, "status"));
			cg_conn_puts(c, "\r\n");
		} else if (!strncmp(line, "sub ", 4)) {
			cg_subscribe(line + 4);
		} else if (!strncmp(line, "unsub ", 6)) {
			cg_unsubscribe(line + 6);
		} else if (!strncmp(line, "pub ", 4)) {
			char *topic = line + 4, *msg = strchr(topic, ' ');
			if (msg) *msg++ = 0;
			cg_conn_printf(c, "sent %d\r\n", cg_publish(topic, msg ? msg : ""));
		} else if (!strncmp(line, "wait ", 5)) {
			int mask = cg_conn_wait(c, atoi(line + 5));
			cg_conn_printf(c, "woke %d\r\n", mask);
			const char *topic, *msg;
			while ((msg = cg_message(&topic))) cg_conn_printf(c, "msg %s %s\r\n", topic, msg);
		} else if (!strncmp(line, "churn ", 6)) {
			// Lots of library allocations, given back each time round
			// with cg_mark and cg_release (or not, with "churn N leak"):
			// how big is memory afterwards?
			int n = atoi(line + 6);
			bool keep = strstr(line, "leak") != NULL;
			for (int i = 0; i < n; i++) {
				size_t mark = cg_mark();
				char *s = cg_sprintf("%0500d", i);
				cg_rows *r = cg_who();
				const char *json = "{\"a\":[1,2,3],\"b\":\"text\"}";
				cg_json_value *v = cg_json_parse(json, strlen(json));
				cg_publish("churn", cg_esc(s));
				cg_conn_wait(c, 0);
				while (cg_message(NULL)) {}
				if (!r || !v || !cg_json_get(v, "b")) cg_conn_puts(c, "broken\r\n");
				if (!keep) cg_release(mark);
			}
#ifdef __wasm__
			cg_conn_printf(c, "pages %zu\r\n", __builtin_wasm_memory_size(0));
#else
			cg_conn_puts(c, "pages 0\r\n");
#endif
		} else if (!strcmp(line, "local")) {
			cg_conn_printf(c, "local %s\r\n", cg_conn_local(c));
		} else if (!strcmp(line, "log")) {
			cg_log("a line for the log");
		} else if (!strcmp(line, "crash")) {
			abort();
		} else if (!strcmp(line, "quit")) {
			cg_conn_puts(c, "bye\r\n");
			return;
		}
	}
}

// Cron: "*/5 * * * *" stores when it ran in KV (when there's KV), "fail"
// exits with a status, and anything else goes to the catch-all.
static void tick(const char *schedule, time_t when) {
	const char *v = cg_sprintf("%lld", (long long)when);
	bool stored = cg_kv_put("KV", "tick", v, strlen(v), 0);
	printf("tick %s at %lld stored=%d\n", schedule, (long long)when, stored);
}

static void fail(const char *schedule, time_t when) {
	(void)schedule, (void)when;
	fprintf(stderr, "failing on purpose\n");
	exit(3);
}

static void other(const char *schedule, time_t when) {
	printf("other %s greeting=%s\n", schedule, cg_env("GREETING") ? cg_env("GREETING") : "-");
	(void)when;
}

// A Durable Object, Counter: its count lives in its own database, and it
// has an alarm that records each time it rings.
static void counter_setup(void) {
	cg_d1_query(CG_SELF, "CREATE TABLE IF NOT EXISTS counter (n INTEGER NOT NULL)");
	cg_d1_query(CG_SELF, "CREATE TABLE IF NOT EXISTS rings (retries INTEGER, at INTEGER)");
}

static void counter_add(cg_req *req, cg_res *res) {
	counter_setup();
	cg_rows *r = cg_d1_query(CG_SELF, "SELECT n FROM counter");
	long long n = cg_rows_count(r) ? cg_row_int(r, 0, "n") : 0;
	const char *by = cg_query(req, "by");
	n += by ? atoll(by) : 1;
	cg_d1 *q = cg_d1_prepare(CG_SELF, cg_rows_count(r) ? "UPDATE counter SET n = ?" : "INSERT INTO counter (n) VALUES (?)");
	cg_d1_bind_int(q, n);
	cg_rows *w = cg_d1_exec(q);
	cg_text(res, 200, cg_sprintf("%s=%lld changes=%lld", cg_object_name(), n, w ? cg_rows_changes(w) : -1LL));
}

static void counter_alarm(cg_req *req, cg_res *res) {
	const char *in = cg_query(req, "in");
	if (strcmp(cg_method(req), "POST") == 0) cg_alarm_in(atoll(in ? in : "1000"));
	else if (strcmp(cg_method(req), "DELETE") == 0) cg_alarm_cancel();
	long long next = cg_alarm_next();
	cg_text(res, 200, next > 0 ? "set" : next == 0 ? "none" : err());
}

static void counter_rings(cg_req *req, cg_res *res) {
	counter_setup();
	cg_rows *r = cg_d1_query(CG_SELF, "SELECT retries FROM rings ORDER BY rowid");
	cg_set_header(res, "Content-Type", "text/plain");
	for (int i = 0; i < cg_rows_count(r); i++) cg_printf(res, "%lld;", cg_row_int(r, i, "retries"));
}

// Fails the first time, so the alarm is retried.
static void ring(int retries) {
	counter_setup();
	cg_d1 *q = cg_d1_prepare(CG_SELF, "INSERT INTO rings (retries, at) VALUES (?, unixepoch())");
	cg_d1_bind_int(q, retries);
	cg_d1_exec(q);
	printf("ring %s retries=%d\n", cg_object_name(), retries);
	if (retries == 0) exit(4);
}

// The Worker's side: the counter called :name, through cg_fetch.
static void count(cg_req *req, cg_res *res) {
	cg_fetch *f = cg_fetch_new("POST", cg_sprintf("do://COUNTER/%s/add?by=%s", cg_param(req, "name"),
	                                              cg_query(req, "by") ? cg_query(req, "by") : "1"));
	int status = cg_fetch_send(f);
	cg_text(res, status ? status : 502, status ? cg_fetch_body(f, NULL) : cg_fetch_error(f));
}

// CG_SELF and alarms outside an object.
static void not_object(cg_req *req, cg_res *res) {
	cg_rows *r = cg_d1_query(CG_SELF, "SELECT 1");
	const char *sql_err = r ? "none" : err();
	cg_text(res, 200, cg_sprintf("sql=%s alarm=%lld name=%s object=%d", sql_err, cg_alarm_next(),
	                             cg_object_name() ? cg_object_name() : "-", cg_object("Counter")));
}

int main(void) {
	if (cg_object("Counter")) {
		cg_post("/add", counter_add);
		cg_any("/alarm", counter_alarm);
		cg_get("/rings", counter_rings);
		cg_on_alarm(ring);
		return cg_run();
	}
	cg_post("/count/:name", count);
	cg_get("/not-object", not_object);
	cg_cron("*/5 * * * *", tick);
	cg_cron("fail", fail);
	cg_cron(NULL, other);
	cg_on_connect(conn);
	cg_use(guard);
	cg_get("/", root);
	cg_get("/users/:id", user);
	cg_get("/users/:id/posts/:post", user);
	cg_get("/files/*", files);
	cg_get("/query", query);
	cg_post("/form", form);
	cg_post("/echo", echo);
	cg_put("/echo", echo);
	cg_get("/headers", headers);
	cg_get("/cookies", cookies);
	cg_get("/escape", escape);
	cg_get("/env", env);
	cg_get("/crash", crash);
	cg_get("/bail", bail);
	cg_any("/any", any);
	cg_get("/big", big);
	cg_get("/sleep", nap);
	cg_get("/fresh", fresh);
	cg_get("/admin", admin);
	cg_get("/proxy", proxy);
	cg_get("/chain", chain);
	cg_get("/kv/:op", kv);
	cg_any("/d1/:op", d1);
	cg_get("/call", call_svc);
	cg_post("/json", json_body);
	cg_get("/encode", encode);
	cg_get("/crypto/:op", crypto);
	cg_any("/r2/:op", r2);
	cg_get("/room", room);
	cg_not_found(missing);
	return cg_run();
}
