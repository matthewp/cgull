#include <cgull.h>
#include <time.h>

static void page_start(cg_res *res, const char *title) {
	cg_printf(res,
	          "<!doctype html><meta name=viewport content=\"width=device-width\">"
	          "<link rel=stylesheet href=/style.css><title>%s</title>",
	          cg_esc(title));
}

static void index_page(cg_req *req, cg_res *res) {
	page_start(res, "{{NAME}}");
	cg_printf(res,
	          "<h1>Hello from C</h1>"
	          "<p>%s is a Cloudflare Worker written in C.</p>"
	          "<form method=post action=/greet>"
	          "<input name=name placeholder=\"Your name\"> <button>Greet me</button></form>"
	          "<ul><li><a href=/hello/world>/hello/:name</a></li>"
	          "<li><a href=\"/api/time?tz=UTC\">/api/time</a></li></ul>",
	          cg_esc(cg_env("SITE_NAME")));
}

static void hello(cg_req *req, cg_res *res) {
	page_start(res, "Hello");
	cg_printf(res, "<h1>Hello, %s!</h1><p><a href=/>Back</a></p>", cg_esc(cg_param(req, "name")));
}

// A form post, answered with a redirect so reloading doesn't resubmit.
static void greet(cg_req *req, cg_res *res) {
	const char *name = cg_form(req, "name");
	if (!name || !*name) {
		cg_redirect(res, 303, "/");
		return;
	}
	cg_redirect(res, 303, cg_sprintf("/hello/%s", cg_url_encode(name)));
}

static void api_time(cg_req *req, cg_res *res) {
	cg_json(res, 200, cg_sprintf("{\"now\":%lld,\"tz\":%s}", (long long)time(NULL),
	                             cg_json_str(cg_query(req, "tz"))));
}

int main(void) {
	cg_get("/", index_page);
	cg_get("/hello/:name", hello);
	cg_post("/greet", greet);
	cg_get("/api/time", api_time);
	return cg_run();
}
