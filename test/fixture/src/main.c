// Exercises the whole runtime API; see ../cworker.test.js.
#include <cworker.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

static void root(cw_req *req, cw_res *res) {
	cw_puts(res, "root");
}

static void user(cw_req *req, cw_res *res) {
	cw_text(res, 200, cw_sprintf("user=%s post=%s", cw_param(req, "id"),
	                             cw_param(req, "post") ? cw_param(req, "post") : "-"));
}

static void files(cw_req *req, cw_res *res) {
	cw_text(res, 200, cw_sprintf("rest=[%s] path=[%s]", cw_param(req, "*"), cw_path(req)));
}

static void query(cw_req *req, cw_res *res) {
	const char *q = cw_query(req, "q");
	cw_text(res, 200, cw_sprintf("q=%s missing=%s", q ? q : "(null)",
	                             cw_query(req, "nope") ? "set" : "null"));
}

static void form(cw_req *req, cw_res *res) {
	cw_json(res, 201, cw_sprintf("{\"a\":%s,\"b\":%s}", cw_json_str(cw_form(req, "a")),
	                             cw_json_str(cw_form(req, "b"))));
}

static void echo(cw_req *req, cw_res *res) {
	size_t len;
	const char *body = cw_body(req, &len);
	const char *type = cw_header(req, "content-type");
	cw_set_header(res, "Content-Type", type ? type : "application/octet-stream");
	cw_write(res, body, len);
}

static void headers(cw_req *req, cw_res *res) {
	cw_text(res, 200, cw_sprintf("x-thing=%s cookie=%s other=%s", cw_header(req, "X-Thing"),
	                             cw_cookie(req, "session"), cw_cookie(req, "other")));
}

static void cookies(cw_req *req, cw_res *res) {
	cw_set_cookie(res, "a", "1", "Path=/; HttpOnly");
	cw_set_cookie(res, "b", "2", NULL);
	cw_set_header(res, "X-Replaced", "old");
	cw_set_header(res, "x-replaced", "new");
	cw_add_header(res, "X-Evil", cw_query(req, "v"));
	cw_status(res, 204);
}

static void escape(cw_req *req, cw_res *res) {
	cw_printf(res, "%s|%s|%s", cw_esc(cw_query(req, "s")), cw_json_str(cw_query(req, "s")),
	          cw_url_encode(cw_query(req, "s")));
}

static void env(cw_req *req, cw_res *res) {
	const char *v = cw_env("GREETING");
	cw_text(res, 200, cw_sprintf("%s %d %d", v ? v : "(null)", FIXTURE_FLAG, util_double(21)));
}

static void crash(cw_req *req, cw_res *res) {
	abort();
}

static void bail(cw_req *req, cw_res *res) {
	cw_log("bailing out");
	exit(3);
}

static void any(cw_req *req, cw_res *res) {
	cw_text(res, 200, cw_method(req));
}

static void big(cw_req *req, cw_res *res) {
	int n = atoi(cw_query(req, "n"));
	for (int i = 0; i < n; i++) cw_puts(res, "0123456789");
}

static bool guard(cw_req *req, cw_res *res) {
	if (strncmp(cw_path(req), "/admin", 6) != 0) return true;
	if (cw_header(req, "authorization")) return true;
	cw_text(res, 401, "no\n");
	return false;
}

static void admin(cw_req *req, cw_res *res) {
	cw_text(res, 200, "admin");
}

static void missing(cw_req *req, cw_res *res) {
	cw_html(res, 404, cw_sprintf("<p>no %s</p>", cw_esc(cw_path(req))));
}

int main(void) {
	cw_use(guard);
	cw_get("/", root);
	cw_get("/users/:id", user);
	cw_get("/users/:id/posts/:post", user);
	cw_get("/files/*", files);
	cw_get("/query", query);
	cw_post("/form", form);
	cw_post("/echo", echo);
	cw_put("/echo", echo);
	cw_get("/headers", headers);
	cw_get("/cookies", cookies);
	cw_get("/escape", escape);
	cw_get("/env", env);
	cw_get("/crash", crash);
	cw_get("/bail", bail);
	cw_any("/any", any);
	cw_get("/big", big);
	cw_get("/admin", admin);
	cw_not_found(missing);
	return cw_run();
}
