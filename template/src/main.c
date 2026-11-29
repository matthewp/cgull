#include <cworker.h>
#include <time.h>

static void page_start(cw_res *res, const char *title) {
	cw_printf(res,
	          "<!doctype html><meta name=viewport content=\"width=device-width\">"
	          "<link rel=stylesheet href=/style.css><title>%s</title>",
	          cw_esc(title));
}

static void index_page(cw_req *req, cw_res *res) {
	page_start(res, "{{NAME}}");
	cw_printf(res,
	          "<h1>Hello from C</h1>"
	          "<p>%s is a Cloudflare Worker written in C.</p>"
	          "<form method=post action=/greet>"
	          "<input name=name placeholder=\"Your name\"> <button>Greet me</button></form>"
	          "<ul><li><a href=/hello/world>/hello/:name</a></li>"
	          "<li><a href=\"/api/time?tz=UTC\">/api/time</a></li></ul>",
	          cw_esc(cw_env("SITE_NAME")));
}

static void hello(cw_req *req, cw_res *res) {
	page_start(res, "Hello");
	cw_printf(res, "<h1>Hello, %s!</h1><p><a href=/>Back</a></p>", cw_esc(cw_param(req, "name")));
}

// A form post, answered with a redirect so reloading doesn't resubmit.
static void greet(cw_req *req, cw_res *res) {
	const char *name = cw_form(req, "name");
	if (!name || !*name) {
		cw_redirect(res, 303, "/");
		return;
	}
	cw_redirect(res, 303, cw_sprintf("/hello/%s", cw_url_encode(name)));
}

static void api_time(cw_req *req, cw_res *res) {
	cw_json(res, 200, cw_sprintf("{\"now\":%lld,\"tz\":%s}", (long long)time(NULL),
	                             cw_json_str(cw_query(req, "tz"))));
}

int main(void) {
	cw_get("/", index_page);
	cw_get("/hello/:name", hello);
	cw_post("/greet", greet);
	cw_get("/api/time", api_time);
	return cw_run();
}
