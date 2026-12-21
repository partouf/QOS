/* NetSurf on QOS: XMLHttpRequest (https://xhr.spec.whatwg.org/) on
 * NetSurf's fetchers, for XMLHttpRequest.bnd (in ports/netsurf). Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh.
 *
 * As the standard describes it, without CORS: requests go to any origin as
 * they are asked for, every response header can be read, no header is
 * forbidden. Not here: synchronous requests (NetSurf can't wait in a
 * script), upload events, bodies other than strings and buffers (NetSurf
 * has no Blob, FormData or Document serialisation), the responses "blob"
 * and "document" (null), response charsets other than UTF-8. A body can't
 * hold a NUL byte (the fetchers take it as a C string). Methods other than
 * GET and POST go to curl's fetcher as ":method NAME" (netsurf.patch). */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

/* NetSurf's and its libraries' headers are C (libcss's with restrict) */
#define restrict __restrict
extern "C" {
#include <dom/dom.h>
#include <nsutils/time.h>
#include <libwapcaplet/libwapcaplet.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"
#include "content/fetch.h"
#include "content/llcache.h"
#include "html/private.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}
#undef restrict

/* The objects with a request in flight, kept from the garbage collector */
#define XHR_MAP MAGIC(XHR_MAP)
/* The response object (arraybuffer, json) made once */
#define XHR_RESPONSE MAGIC(XHR_RESPONSE)

#define MAX_REDIRECTS 20
#define PROGRESS_INTERVAL_MS 50

enum state {
	STATE_UNSENT,
	STATE_OPENED,
	STATE_HEADERS_RECEIVED,
	STATE_LOADING,
	STATE_DONE,
};

enum response_type {
	RESPONSE_TEXT_DEFAULT,	/* "" */
	RESPONSE_ARRAYBUFFER,
	RESPONSE_BLOB,
	RESPONSE_DOCUMENT,
	RESPONSE_JSON,
	RESPONSE_TEXT,
};

static const char *const response_type_names[] = {
	"", "arraybuffer", "blob", "document", "json", "text",
};

struct header {
	char *name;
	char *value;
};

struct headers {
	struct header *items;
	size_t count;
};

struct dukky_xhr {
	enum state state;
	bool is_sending;	/* the send() flag */
	bool is_network_error;	/* the response is a network error */
	unsigned generation;	/* changes whenever a request ends or another starts */
	duk_context *ctx;	/* the thread that sent */
	window_private_t *window;

	/* the request */
	char *method;
	nsurl *url;
	struct headers request_headers;
	char *body;		/* NUL-terminated, or NULL */
	unsigned long timeout;
	bool with_credentials;
	enum response_type response_type;
	char *override_mime;

	/* the fetch */
	struct fetch *fetch;
	nsurl *fetch_url;
	int redirects;
	bool has_headers;	/* processed: HEADERS_RECEIVED fired */
	long fetch_code;	/* the fetcher's status code */
	bool has_timer;
	bool has_failure;	/* a fetch that couldn't start, to report */
	uint64_t last_progress;

	/* the response */
	long status;
	char *status_text;
	struct headers response_headers;
	uint8_t *data;
	size_t length, capacity;
	unsigned long long total;	/* Content-Length, 0 if not known */
};

static void headers_clear(struct headers *headers)
{
	for (size_t i = 0; i < headers->count; i++) {
		free(headers->items[i].name);
		free(headers->items[i].value);
	}
	free(headers->items);
	headers->items = NULL;
	headers->count = 0;
}

static bool is_name_equal(const char *a, const char *b)
{
	return strcasecmp(a, b) == 0;
}

/* Adds name: value, or ", value" to the header of that name */
static bool headers_combine(struct headers *headers, const char *name, size_t name_length,
		const char *value, size_t value_length)
{
	for (size_t i = 0; i < headers->count; i++) {
		struct header *header = &headers->items[i];
		if (strlen(header->name) == name_length && strncasecmp(header->name, name, name_length) == 0) {
			size_t old_length = strlen(header->value);
			char *combined = static_cast<char *>(realloc(header->value, old_length + 2 + value_length + 1));
			if (combined == NULL) {
				return false;
			}
			memcpy(combined + old_length, ", ", 2);
			memcpy(combined + old_length + 2, value, value_length);
			combined[old_length + 2 + value_length] = '\0';
			header->value = combined;
			return true;
		}
	}
	struct header *items = static_cast<struct header *>(realloc(headers->items, (headers->count + 1) * sizeof *items));
	if (items == NULL) {
		return false;
	}
	headers->items = items;
	char *name_copy = strndup(name, name_length);
	char *value_copy = strndup(value, value_length);
	if (name_copy == NULL || value_copy == NULL) {
		free(name_copy);
		free(value_copy);
		return false;
	}
	items[headers->count++] = (struct header){name_copy, value_copy};
	return true;
}

static const char *headers_get(const struct headers *headers, const char *name)
{
	for (size_t i = 0; i < headers->count; i++) {
		if (is_name_equal(headers->items[i].name, name)) {
			return headers->items[i].value;
		}
	}
	return NULL;
}

static bool is_http_space(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* A token (RFC 9110): a method's or a header's name */
static bool is_token(const char *text, size_t length)
{
	static const char *const others = "!#$%&'*+-.^_`|~";
	if (length == 0) {
		return false;
	}
	for (size_t i = 0; i < length; i++) {
		unsigned char c = (unsigned char)text[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				(c != '\0' && strchr(others, c) != NULL))) {
			return false;
		}
	}
	return true;
}

/* -- The object --------------------------------------------------------- */

struct dukky_xhr *dukky_xhr_create(void)
{
	return static_cast<struct dukky_xhr *>(calloc(1, sizeof(struct dukky_xhr)));
}

static void timeout_fired(void *p);

static void failure_reported(void *p);

static void cancel_timer(struct dukky_xhr *xhr)
{
	if (xhr->has_timer) {
		guit->misc->schedule(-1, timeout_fired, xhr);
		xhr->has_timer = false;
	}
	if (xhr->has_failure) {
		guit->misc->schedule(-1, failure_reported, xhr);
		xhr->has_failure = false;
	}
}

/* Stops the fetch, without events */
static void terminate(struct dukky_xhr *xhr)
{
	cancel_timer(xhr);
	if (xhr->fetch != NULL) {
		fetch_abort(xhr->fetch);
		xhr->fetch = NULL;
	}
	if (xhr->fetch_url != NULL) {
		nsurl_unref(xhr->fetch_url);
		xhr->fetch_url = NULL;
	}
	xhr->generation++;
}

/* The response becomes a network error (or none yet) */
static void clear_response(struct dukky_xhr *xhr)
{
	xhr->is_network_error = true;
	xhr->status = 0;
	free(xhr->status_text);
	xhr->status_text = NULL;
	headers_clear(&xhr->response_headers);
	free(xhr->data);
	xhr->data = NULL;
	xhr->length = 0;
	xhr->capacity = 0;
	xhr->total = 0;
	xhr->fetch_code = 0;
	xhr->has_headers = false;
}

void dukky_xhr_destroy(struct dukky_xhr *xhr)
{
	if (xhr == NULL) {
		return;
	}
	terminate(xhr);
	clear_response(xhr);
	free(xhr->method);
	if (xhr->url != NULL) {
		nsurl_unref(xhr->url);
	}
	headers_clear(&xhr->request_headers);
	free(xhr->body);
	free(xhr->override_mime);
	free(xhr);
}

/* -- Keeping the object, firing events ----------------------------------- */

/* The object at idx stays alive while its request is in flight */
static void retain(duk_context *ctx, struct dukky_xhr *xhr, duk_idx_t idx)
{
	idx = duk_normalize_index(ctx, idx);
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, XHR_MAP);
	if (!duk_is_object(ctx, -1)) {
		duk_pop(ctx);
		duk_push_object(ctx);
		duk_dup(ctx, -1);
		duk_put_prop_string(ctx, -3, XHR_MAP);
	}
	duk_push_pointer(ctx, xhr);
	duk_dup(ctx, idx);
	duk_put_prop(ctx, -3);
	duk_pop_2(ctx);
}

static void release(duk_context *ctx, struct dukky_xhr *xhr)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, XHR_MAP);
	if (duk_is_object(ctx, -1)) {
		duk_push_pointer(ctx, xhr);
		duk_del_prop(ctx, -2);
	}
	duk_pop_2(ctx);
}

/* Pushes the object of a request in flight; false (nothing pushed) if
 * there is none */
static bool push_object(duk_context *ctx, struct dukky_xhr *xhr)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, XHR_MAP);
	if (!duk_is_object(ctx, -1)) {
		duk_pop_2(ctx);
		return false;
	}
	duk_push_pointer(ctx, xhr);
	duk_get_prop(ctx, -2);
	duk_remove(ctx, -2);
	duk_remove(ctx, -2);
	if (!duk_is_object(ctx, -1)) {
		duk_pop(ctx);
		return false;
	}
	return true;
}

static void define_value(duk_context *ctx, duk_idx_t object, const char *name)
{
	/* ... value */
	duk_push_string(ctx, name);
	duk_insert(ctx, -2);
	duk_def_prop(ctx, object, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		DUK_DEFPROP_HAVE_ENUMERABLE | DUK_DEFPROP_ENUMERABLE | DUK_DEFPROP_HAVE_CONFIGURABLE |
		DUK_DEFPROP_CONFIGURABLE);
}

/* Fires an event named type at the object at idx: its handler (on...),
 * then its listeners; a progress event when is_progress */
static void fire(duk_context *ctx, duk_idx_t idx, const char *type, bool is_progress,
		unsigned long long loaded, unsigned long long total)
{
	dom_event *event = NULL;
	dom_string *type_string = NULL;
	idx = duk_normalize_index(ctx, idx);
	if (dom_string_create((const uint8_t *)type, strlen(type), &type_string) != DOM_NO_ERR) {
		return;
	}
	if (dom_event_create(&event) != DOM_NO_ERR) {
		dom_string_unref(type_string);
		return;
	}
	dom_exception err = dom_event_init(event, type_string, false, false);
	dom_string_unref(type_string);
	if (err != DOM_NO_ERR) {
		dom_event_unref(event);
		return;
	}
	dukky_push_event(ctx, event);
	duk_idx_t event_idx = duk_get_top(ctx) - 1;
	/* libdom's events have no target that isn't a node */
	duk_dup(ctx, idx);
	define_value(ctx, event_idx, "target");
	duk_dup(ctx, idx);
	define_value(ctx, event_idx, "currentTarget");
	if (is_progress) {
		duk_push_boolean(ctx, total != 0);
		define_value(ctx, event_idx, "lengthComputable");
		duk_push_number(ctx, (double)loaded);
		define_value(ctx, event_idx, "loaded");
		duk_push_number(ctx, (double)total);
		define_value(ctx, event_idx, "total");
	}
	char handler[32];
	snprintf(handler, sizeof handler, "on%s", type);
	duk_get_prop_string(ctx, idx, handler);
	if (duk_is_function(ctx, -1)) {
		duk_dup(ctx, idx);
		duk_dup(ctx, event_idx);
		dukky_pcall_method(ctx, 1);
	}
	duk_pop(ctx);
	dukky_call_object_listeners(ctx, idx, type);
	duk_pop(ctx);
	dom_event_unref(event);
}

/* An event named type at the object at idx that isn't a node (its on...
 * handler, then its listeners): AbortSignal's abort (dukky_abort.cpp) */
void dukky_fire_object_event(duk_context *ctx, duk_idx_t idx, const char *type)
{
	fire(ctx, idx, type, false, 0, 0);
}

/* -- The request's steps (asynchronous, from the fetcher) ----------------- */

/* The context to call in, or NULL if the page is gone */
static duk_context *context_of(struct dukky_xhr *xhr)
{
	if (xhr->ctx == NULL || xhr->window == NULL || xhr->window->closed_down) {
		return NULL;
	}
	return xhr->ctx;
}

/* The request error steps: event is error, abort or timeout. The object is
 * at idx. */
static void request_error(duk_context *ctx, struct dukky_xhr *xhr, duk_idx_t idx, const char *event)
{
	unsigned generation;
	xhr->state = STATE_DONE;
	xhr->is_sending = false;
	clear_response(xhr);
	release(ctx, xhr);
	generation = xhr->generation;
	fire(ctx, idx, "readystatechange", false, 0, 0);
	if (xhr->generation != generation) {
		return;
	}
	fire(ctx, idx, event, true, 0, 0);
	if (xhr->generation != generation) {
		return;
	}
	fire(ctx, idx, "loadend", true, 0, 0);
}

static void network_error(struct dukky_xhr *xhr, const char *event)
{
	duk_context *ctx = context_of(xhr);
	terminate(xhr);
	if (ctx == NULL) {
		return;
	}
	if (!push_object(ctx, xhr)) {
		return;
	}
	request_error(ctx, xhr, -1, event);
	duk_pop(ctx);
}

static void timeout_fired(void *p)
{
	struct dukky_xhr *xhr = static_cast<struct dukky_xhr *>(p);
	xhr->has_timer = false;
	if (xhr->is_sending) {
		network_error(xhr, "timeout");
	}
}

static void failure_reported(void *p)
{
	struct dukky_xhr *xhr = static_cast<struct dukky_xhr *>(p);
	xhr->has_failure = false;
	if (xhr->is_sending) {
		network_error(xhr, "error");
	}
}

/* A line of the response's head: a status line starts it again */
static void header_line(struct dukky_xhr *xhr, const char *line, size_t length)
{
	while (length > 0 && (line[length - 1] == '\r' || line[length - 1] == '\n')) {
		length--;
	}
	if (length == 0) {
		return;
	}
	if (length > 5 && strncmp(line, "HTTP/", 5) == 0) {
		headers_clear(&xhr->response_headers);
		const char *at = static_cast<const char *>(memchr(line, ' ', length));
		long status = 0;
		const char *text = "";
		size_t text_length = 0;
		if (at != NULL) {
			at++;
			while (at < line + length && *at >= '0' && *at <= '9') {
				status = status * 10 + (*at - '0');
				at++;
			}
			while (at < line + length && *at == ' ') {
				at++;
			}
			text = at;
			text_length = (size_t)(line + length - at);
		}
		xhr->status = status;
		free(xhr->status_text);
		xhr->status_text = strndup(text, text_length);
		return;
	}
	if (is_http_space(line[0]) && xhr->response_headers.count > 0) {
		/* a continuation of the header before */
		struct header *last = &xhr->response_headers.items[xhr->response_headers.count - 1];
		size_t old_length = strlen(last->value);
		while (length > 0 && is_http_space(*line)) {
			line++;
			length--;
		}
		char *longer = static_cast<char *>(realloc(last->value, old_length + 1 + length + 1));
		if (longer != NULL) {
			longer[old_length] = ' ';
			memcpy(longer + old_length + 1, line, length);
			longer[old_length + 1 + length] = '\0';
			last->value = longer;
		}
		return;
	}
	const char *colon = static_cast<const char *>(memchr(line, ':', length));
	if (colon == NULL) {
		return;
	}
	size_t name_length = (size_t)(colon - line);
	const char *value = colon + 1;
	size_t value_length = length - name_length - 1;
	while (value_length > 0 && is_http_space(*value)) {
		value++;
		value_length--;
	}
	while (value_length > 0 && is_http_space(value[value_length - 1])) {
		value_length--;
	}
	while (name_length > 0 && is_http_space(line[name_length - 1])) {
		name_length--;
	}
	headers_combine(&xhr->response_headers, line, name_length, value, value_length);
	if (name_length == 14 && strncasecmp(line, "Content-Length", 14) == 0) {
		xhr->total = strtoull(value, NULL, 10);
	}
}

/* The response's head is in: HEADERS_RECEIVED. False if the request was
 * ended or replaced meanwhile. */
static bool headers_received(duk_context *ctx, struct dukky_xhr *xhr, duk_idx_t idx)
{
	unsigned generation = xhr->generation;
	if (xhr->has_headers) {
		return true;
	}
	xhr->has_headers = true;
	xhr->is_network_error = false;
	if (xhr->status == 0) {
		/* no status line (data:, file:, ...): the fetcher's code */
		xhr->status = xhr->fetch_code != 0 ? xhr->fetch_code : 200;
		if (xhr->status_text == NULL) {
			xhr->status_text = strdup(xhr->status == 200 ? "OK" : "");
		}
	}
	if (xhr->fetch_url != NULL) {
		if (xhr->url != NULL) {
			nsurl_unref(xhr->url);
		}
		xhr->url = nsurl_ref(xhr->fetch_url);
	}
	xhr->state = STATE_HEADERS_RECEIVED;
	fire(ctx, idx, "readystatechange", false, 0, 0);
	return xhr->generation == generation;
}

static bool append_data(struct dukky_xhr *xhr, const uint8_t *data, size_t length)
{
	if (xhr->length + length > xhr->capacity) {
		size_t capacity = std::max<size_t>({4096, xhr->capacity * 2, xhr->length + length});
		uint8_t *grown = static_cast<uint8_t *>(realloc(xhr->data, capacity));
		if (grown == NULL) {
			return false;
		}
		xhr->data = grown;
		xhr->capacity = capacity;
	}
	memcpy(xhr->data + xhr->length, data, length);
	xhr->length += length;
	return true;
}

static void body_chunk(duk_context *ctx, struct dukky_xhr *xhr, duk_idx_t idx, const uint8_t *data, size_t length)
{
	unsigned generation = xhr->generation;
	if (!append_data(xhr, data, length)) {
		request_error(ctx, xhr, idx, "error");
		return;
	}
	uint64_t now = 0;
	nsu_getmonotonic_ms(&now);
	if (now - xhr->last_progress >= PROGRESS_INTERVAL_MS) {
		xhr->last_progress = now;
		fire(ctx, idx, "progress", true, xhr->length, xhr->total);
		if (xhr->generation != generation) {
			return;
		}
	}
	if (xhr->state == STATE_HEADERS_RECEIVED) {
		xhr->state = STATE_LOADING;
	}
	fire(ctx, idx, "readystatechange", false, 0, 0);
}

/* The response's end of body */
static void end_of_body(duk_context *ctx, struct dukky_xhr *xhr, duk_idx_t idx)
{
	unsigned generation;
	unsigned long long total = xhr->total != 0 ? xhr->total : 0;
	cancel_timer(xhr);
	release(ctx, xhr);
	generation = ++xhr->generation;
	fire(ctx, idx, "progress", true, xhr->length, total);
	if (xhr->generation != generation) {
		return;
	}
	xhr->state = STATE_DONE;
	xhr->is_sending = false;
	fire(ctx, idx, "readystatechange", false, 0, 0);
	if (xhr->generation != generation) {
		return;
	}
	fire(ctx, idx, "load", true, xhr->length, total);
	if (xhr->generation != generation) {
		return;
	}
	fire(ctx, idx, "loadend", true, xhr->length, total);
}

static void fetch_message(const fetch_msg *msg, void *p);

/* QOS hack: requests to Sentry (sites' error reporting: Compiler
 * Explorer's) don't go out, they fail as network errors */
static bool is_blocked(nsurl *url)
{
	static const char suffix[] = ".sentry.io";
	lwc_string *host = nsurl_get_component(url, NSURL_HOST);
	bool is_blocked = false;
	if (host != NULL) {
		const char *name = lwc_string_data(host);
		size_t length = lwc_string_length(host);
		is_blocked = (length == sizeof suffix - 2 && strncasecmp(name, suffix + 1, length) == 0) ||
			(length >= sizeof suffix - 1 &&
			 strncasecmp(name + length - (sizeof suffix - 1), suffix, sizeof suffix - 1) == 0);
		lwc_string_unref(host);
	}
	return is_blocked;
}

/* Starts the fetch of url; false if the fetcher refused */
static bool start_fetch(struct dukky_xhr *xhr, nsurl *url)
{
	const char *headers[xhr->request_headers.count + 2];
	char *lines[xhr->request_headers.count + 1];
	char method_line[64];
	size_t count = 0;
	bool is_ok = false;
	const char *post = NULL;
	nsurl *referer = NULL;

	if (!fetch_can_fetch(url) || is_blocked(url)) {
		return false;
	}
	for (size_t i = 0; i < xhr->request_headers.count; i++) {
		const struct header *header = &xhr->request_headers.items[i];
		size_t length = strlen(header->name) + 2 + strlen(header->value) + 1;
		lines[i] = static_cast<char *>(malloc(length));
		if (lines[i] == NULL) {
			for (size_t j = 0; j < i; j++) {
				free(lines[j]);
			}
			return false;
		}
		snprintf(lines[i], length, "%s: %s", header->name, header->value);
		headers[count++] = lines[i];
	}
	if (strcmp(xhr->method, "GET") != 0 && strcmp(xhr->method, "POST") != 0) {
		snprintf(method_line, sizeof method_line, ":method %s", xhr->method);
		headers[count++] = method_line;
	}
	headers[count] = NULL;
	if (strcmp(xhr->method, "POST") == 0) {
		post = xhr->body != NULL ? xhr->body : "";
	} else if (strcmp(xhr->method, "GET") != 0 && strcmp(xhr->method, "HEAD") != 0) {
		post = xhr->body;
	}
	if (xhr->window != NULL && xhr->window->htmlc != NULL) {
		referer = llcache_handle_get_url(xhr->window->htmlc->base.llcache);
	}
	if (xhr->fetch_url != NULL) {
		nsurl_unref(xhr->fetch_url);
	}
	xhr->fetch_url = nsurl_ref(url);
	is_ok = fetch_start(url, referer, fetch_message, xhr, false, post, NULL, true, false,
		headers, &xhr->fetch) == NSERROR_OK;
	if (!is_ok) {
		xhr->fetch = NULL;
	}
	for (size_t i = 0; i < xhr->request_headers.count; i++) {
		free(lines[i]);
	}
	return is_ok;
}

/* A redirect: the next fetch, with GET for 301 and 302 after POST and for
 * 303 (as browsers do) */
static void redirect(struct dukky_xhr *xhr, const char *target)
{
	long code = fetch_http_code(xhr->fetch);
	nsurl *next = NULL;
	fetch_abort(xhr->fetch);
	xhr->fetch = NULL;
	if (++xhr->redirects > MAX_REDIRECTS || xhr->fetch_url == NULL ||
			nsurl_join(xhr->fetch_url, target, &next) != NSERROR_OK) {
		network_error(xhr, "error");
		return;
	}
	if (((code == 301 || code == 302) && strcmp(xhr->method, "POST") == 0) ||
			(code == 303 && strcmp(xhr->method, "HEAD") != 0)) {
		char *get = strdup("GET");
		if (get != NULL) {
			free(xhr->method);
			xhr->method = get;
			free(xhr->body);
			xhr->body = NULL;
		}
	}
	headers_clear(&xhr->response_headers);
	xhr->status = 0;
	xhr->fetch_code = 0;
	free(xhr->status_text);
	xhr->status_text = NULL;
	xhr->total = 0;
	if (!start_fetch(xhr, next)) {
		nsurl_unref(next);
		network_error(xhr, "error");
		return;
	}
	nsurl_unref(next);
}

static void fetch_message(const fetch_msg *msg, void *p)
{
	struct dukky_xhr *xhr = static_cast<struct dukky_xhr *>(p);
	duk_context *ctx;

	switch (msg->type) {
	case FETCH_HEADER:
		header_line(xhr, (const char *)msg->data.header_or_data.buf, msg->data.header_or_data.len);
		return;
	case FETCH_REDIRECT:
		redirect(xhr, msg->data.redirect);
		return;
	case FETCH_ERROR:
		/* the fetcher has let it go */
		xhr->fetch = NULL;
		network_error(xhr, "error");
		return;
	case FETCH_TIMEDOUT:
	case FETCH_CERT_ERR:
	case FETCH_SSL_ERR:
		network_error(xhr, "error");
		return;
	case FETCH_DATA:
	case FETCH_FINISHED:
	case FETCH_AUTH:
	case FETCH_NOTMODIFIED:
		break;
	default:
		return;
	}

	/* what the fetch tells, before any script runs (which may end it) */
	if (xhr->fetch != NULL && xhr->fetch_code == 0) {
		xhr->fetch_code = fetch_http_code(xhr->fetch);
	}
	bool is_end = msg->type != FETCH_DATA;
	if (msg->type == FETCH_FINISHED) {
		/* the fetcher lets it go */
		xhr->fetch = NULL;
	} else if (is_end) {
		/* a 401 or 304 the fetcher stops at, given as it is */
		fetch_abort(xhr->fetch);
		xhr->fetch = NULL;
	}

	ctx = context_of(xhr);
	if (ctx == NULL) {
		terminate(xhr);
		return;
	}
	if (!push_object(ctx, xhr)) {
		terminate(xhr);
		return;
	}
	unsigned generation = xhr->generation;
	if (!headers_received(ctx, xhr, -1)) {
		duk_pop(ctx);
		return;
	}
	if (msg->type == FETCH_DATA) {
		body_chunk(ctx, xhr, -1, msg->data.header_or_data.buf, msg->data.header_or_data.len);
		duk_pop(ctx);
		return;
	}
	if (xhr->generation == generation) {
		end_of_body(ctx, xhr, -1);
	}
	duk_pop(ctx);
}

/* -- The members -------------------------------------------------------- */

static duk_ret_t throw_state(duk_context *ctx, const char *what)
{
	return duk_error(ctx, DUK_ERR_ERROR, "InvalidStateError: %s", what);
}

static duk_ret_t require(duk_context *ctx, struct dukky_xhr *xhr)
{
	if (xhr == NULL) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	return 0;
}

duk_ret_t dukky_xhr_ready_state(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	duk_push_uint(ctx, (duk_uint_t)xhr->state);
	return 1;
}

static window_private_t *window_of(duk_context *ctx)
{
	window_private_t *window;
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	window = static_cast<window_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop_2(ctx);
	return window;
}

/* The base URL of the page's document */
static nsurl *base_of(window_private_t *window)
{
	if (window == NULL || window->htmlc == NULL) {
		return NULL;
	}
	if (window->htmlc->base_url != NULL) {
		return window->htmlc->base_url;
	}
	return llcache_handle_get_url(window->htmlc->base.llcache);
}

duk_ret_t dukky_xhr_open(duk_context *ctx, struct dukky_xhr *xhr)
{
	static const char *const normal[] = {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"};
	duk_size_t method_length = 0;
	duk_size_t url_length = 0;
	const char *method_text;
	const char *url_text;
	char *method;
	nsurl *url = NULL;
	nsurl *base;
	int argc = duk_get_top(ctx);

	require(ctx, xhr);
	if (argc < 2) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "open() needs a method and a URL");
	}
	method_text = duk_safe_to_lstring(ctx, 0, &method_length);
	if (!is_token(method_text, method_length)) {
		return duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: '%s' isn't a method", method_text);
	}
	method = strndup(method_text, method_length);
	if (method == NULL) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	for (size_t i = 0; i < sizeof normal / sizeof *normal; i++) {
		if (is_name_equal(method, normal[i])) {
			strcpy(method, normal[i]);
		}
	}
	url_text = duk_safe_to_lstring(ctx, 1, &url_length);
	base = base_of(window_of(ctx));
	if (base == NULL || nsurl_join(base, url_text, &url) != NSERROR_OK) {
		free(method);
		return duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: '%s' isn't a URL", url_text);
	}
	if (argc >= 3 && !duk_is_undefined(ctx, 2) && !duk_to_boolean(ctx, 2)) {
		free(method);
		nsurl_unref(url);
		return duk_error(ctx, DUK_ERR_ERROR,
			"NotSupportedError: synchronous requests aren't supported (NetSurf can't wait in a script)");
	}

	/* the request starts over */
	terminate(xhr);
	if (xhr->is_sending) {
		duk_push_this(ctx);
		release(ctx, xhr);
		duk_pop(ctx);
	}
	xhr->is_sending = false;
	free(xhr->method);
	xhr->method = method;
	if (xhr->url != NULL) {
		nsurl_unref(xhr->url);
	}
	xhr->url = url;
	headers_clear(&xhr->request_headers);
	free(xhr->body);
	xhr->body = NULL;
	xhr->redirects = 0;
	clear_response(xhr);
	duk_push_this(ctx);
	duk_del_prop_string(ctx, -1, XHR_RESPONSE);
	if (xhr->state != STATE_OPENED) {
		xhr->state = STATE_OPENED;
		fire(ctx, -1, "readystatechange", false, 0, 0);
	}
	duk_pop(ctx);
	return 0;
}

duk_ret_t dukky_xhr_set_request_header(duk_context *ctx, struct dukky_xhr *xhr)
{
	duk_size_t name_length = 0;
	duk_size_t value_length = 0;
	const char *name;
	const char *value;

	require(ctx, xhr);
	if (xhr->state != STATE_OPENED || xhr->is_sending) {
		return throw_state(ctx, "setRequestHeader() needs an opened request not yet sent");
	}
	name = duk_safe_to_lstring(ctx, 0, &name_length);
	value = duk_safe_to_lstring(ctx, 1, &value_length);
	if (!is_token(name, name_length)) {
		return duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: '%s' isn't a header's name", name);
	}
	while (value_length > 0 && is_http_space(*value)) {
		value++;
		value_length--;
	}
	while (value_length > 0 && is_http_space(value[value_length - 1])) {
		value_length--;
	}
	for (size_t i = 0; i < value_length; i++) {
		if (value[i] == '\0' || value[i] == '\r' || value[i] == '\n') {
			return duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: a header's value can't hold a line break");
		}
	}
	if (!headers_combine(&xhr->request_headers, name, name_length, value, value_length)) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	return 0;
}

duk_ret_t dukky_xhr_timeout(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	duk_push_number(ctx, (double)xhr->timeout);
	return 1;
}

duk_ret_t dukky_xhr_set_timeout(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	xhr->timeout = (unsigned long)duk_to_uint32(ctx, 0);
	return 0;
}

duk_ret_t dukky_xhr_with_credentials(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	duk_push_boolean(ctx, xhr->with_credentials);
	return 1;
}

duk_ret_t dukky_xhr_set_with_credentials(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	if ((xhr->state != STATE_UNSENT && xhr->state != STATE_OPENED) || xhr->is_sending) {
		return throw_state(ctx, "withCredentials can only be set before send()");
	}
	xhr->with_credentials = duk_to_boolean(ctx, 0);
	return 0;
}

/* The body of send(): a string, the bytes of a buffer, a FormData
 * (multipart/form-data) or a URLSearchParams (form-urlencoded); its
 * Content-Type, when the body gives one, into content_type */
static duk_ret_t take_body(duk_context *ctx, struct dukky_xhr *xhr, bool *is_text, char *content_type,
		size_t content_type_size)
{
	duk_size_t length = 0;
	const char *bytes;
	*is_text = false;
	content_type[0] = '\0';
	if (duk_get_top(ctx) < 1 || duk_is_undefined(ctx, 0) || duk_is_null(ctx, 0)) {
		return 0;
	}
	if (dukky_is_form_data(ctx, 0)) {
		/* a boundary the values are unlikely to hold */
		char boundary[48];
		snprintf(boundary, sizeof boundary, "----NetSurfFormBoundary%08x%08x",
			(unsigned)rand(), (unsigned)rand());
		size_t body_length = 0;
		xhr->body = dukky_form_data_multipart(ctx, 0, boundary, &body_length);
		if (xhr->body == NULL) {
			return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
		}
		if (memchr(xhr->body, '\0', body_length) != NULL) {
			free(xhr->body);
			xhr->body = NULL;
			return duk_error(ctx, DUK_ERR_ERROR, "NotSupportedError: a body can't hold a NUL byte here");
		}
		snprintf(content_type, content_type_size, "multipart/form-data; boundary=%s", boundary);
		return 0;
	}
	duk_get_global_string(ctx, "URLSearchParams");
	bool is_search_params = duk_is_object(ctx, 0) && duk_is_function(ctx, -1) && duk_instanceof(ctx, 0, -1);
	duk_pop(ctx);
	if (is_search_params) {
		snprintf(content_type, content_type_size, "application/x-www-form-urlencoded;charset=UTF-8");
	}
	bytes = static_cast<const char *>(duk_get_buffer_data(ctx, 0, &length));
	if (bytes == NULL) {
		bytes = duk_safe_to_lstring(ctx, 0, &length);
		*is_text = true;
	}
	if (memchr(bytes, '\0', length) != NULL) {
		return duk_error(ctx, DUK_ERR_ERROR, "NotSupportedError: a body can't hold a NUL byte here");
	}
	xhr->body = strndup(bytes, length);
	if (xhr->body == NULL) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	if (*is_text && content_type[0] == '\0') {
		snprintf(content_type, content_type_size, "text/plain;charset=UTF-8");
	}
	return 0;
}

duk_ret_t dukky_xhr_send(duk_context *ctx, struct dukky_xhr *xhr)
{
	bool is_text = false;
	nsurl *url;

	require(ctx, xhr);
	if (xhr->state != STATE_OPENED || xhr->is_sending) {
		return throw_state(ctx, "send() needs an opened request not yet sent");
	}
	free(xhr->body);
	xhr->body = NULL;
	if (strcmp(xhr->method, "GET") != 0 && strcmp(xhr->method, "HEAD") != 0) {
		char content_type[96];
		take_body(ctx, xhr, &is_text, content_type, sizeof content_type);
		if (content_type[0] != '\0' && headers_get(&xhr->request_headers, "Content-Type") == NULL) {
			headers_combine(&xhr->request_headers, "Content-Type", 12, content_type, strlen(content_type));
		}
	}
	xhr->ctx = ctx;
	xhr->window = window_of(ctx);
	xhr->is_sending = true;
	xhr->redirects = 0;
	clear_response(xhr);
	xhr->last_progress = 0;
	duk_push_this(ctx);
	duk_del_prop_string(ctx, -1, XHR_RESPONSE);
	retain(ctx, xhr, -1);
	unsigned generation = xhr->generation;
	fire(ctx, -1, "loadstart", true, 0, 0);
	if (xhr->generation != generation || !xhr->is_sending || xhr->state != STATE_OPENED) {
		duk_pop(ctx);
		return 0;
	}
	url = nsurl_ref(xhr->url);
	if (!start_fetch(xhr, url)) {
		nsurl_unref(url);
		/* a network error, as one from the fetch would come: later */
		xhr->has_failure = true;
		guit->misc->schedule(0, failure_reported, xhr);
		duk_pop(ctx);
		return 0;
	}
	nsurl_unref(url);
	if (xhr->timeout != 0) {
		xhr->has_timer = true;
		guit->misc->schedule((int)xhr->timeout, timeout_fired, xhr);
	}
	duk_pop(ctx);
	return 0;
}

duk_ret_t dukky_xhr_abort(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	terminate(xhr);
	duk_push_this(ctx);
	if ((xhr->state == STATE_OPENED && xhr->is_sending) || xhr->state == STATE_HEADERS_RECEIVED ||
			xhr->state == STATE_LOADING) {
		request_error(ctx, xhr, -1, "abort");
	}
	if (xhr->state == STATE_DONE) {
		xhr->state = STATE_UNSENT;
		clear_response(xhr);
	}
	release(ctx, xhr);
	duk_pop(ctx);
	return 0;
}

static bool has_response(const struct dukky_xhr *xhr)
{
	return !xhr->is_network_error && xhr->state >= STATE_HEADERS_RECEIVED;
}

duk_ret_t dukky_xhr_response_url(duk_context *ctx, struct dukky_xhr *xhr)
{
	nsurl *plain = NULL;
	require(ctx, xhr);
	if (!has_response(xhr) || xhr->url == NULL || nsurl_defragment(xhr->url, &plain) != NSERROR_OK) {
		duk_push_string(ctx, "");
		return 1;
	}
	duk_push_string(ctx, nsurl_access(plain));
	nsurl_unref(plain);
	return 1;
}

duk_ret_t dukky_xhr_status(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	duk_push_uint(ctx, has_response(xhr) ? (duk_uint_t)xhr->status : 0);
	return 1;
}

duk_ret_t dukky_xhr_status_text(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	duk_push_string(ctx, has_response(xhr) && xhr->status_text != NULL ? xhr->status_text : "");
	return 1;
}

duk_ret_t dukky_xhr_get_response_header(duk_context *ctx, struct dukky_xhr *xhr)
{
	const char *value;
	require(ctx, xhr);
	value = has_response(xhr) ? headers_get(&xhr->response_headers, duk_safe_to_string(ctx, 0)) : NULL;
	if (value == NULL) {
		duk_push_null(ctx);
	} else {
		duk_push_string(ctx, value);
	}
	return 1;
}

static int compare_headers(const void *a, const void *b)
{
	return strcasecmp(((const struct header *)a)->name, ((const struct header *)b)->name);
}

duk_ret_t dukky_xhr_get_all_response_headers(duk_context *ctx, struct dukky_xhr *xhr)
{
	size_t count;
	size_t length = 0;
	struct header *sorted;
	char *text;
	char *at;

	require(ctx, xhr);
	count = has_response(xhr) ? xhr->response_headers.count : 0;
	if (count == 0) {
		duk_push_string(ctx, "");
		return 1;
	}
	sorted = static_cast<struct header *>(malloc(count * sizeof *sorted));
	if (sorted == NULL) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	memcpy(sorted, xhr->response_headers.items, count * sizeof *sorted);
	qsort(sorted, count, sizeof *sorted, compare_headers);
	for (size_t i = 0; i < count; i++) {
		length += strlen(sorted[i].name) + 2 + strlen(sorted[i].value) + 2;
	}
	text = static_cast<char *>(malloc(length + 1));
	if (text == NULL) {
		free(sorted);
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	at = text;
	for (size_t i = 0; i < count; i++) {
		for (const char *c = sorted[i].name; *c != '\0'; c++) {
			*at++ = (*c >= 'A' && *c <= 'Z') ? (char)(*c - 'A' + 'a') : *c;
		}
		at += sprintf(at, ": %s\r\n", sorted[i].value);
	}
	duk_push_lstring(ctx, text, (duk_size_t)(at - text));
	free(text);
	free(sorted);
	return 1;
}

duk_ret_t dukky_xhr_override_mime_type(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	if (xhr->state == STATE_LOADING || xhr->state == STATE_DONE) {
		return throw_state(ctx, "overrideMimeType() comes before the response");
	}
	free(xhr->override_mime);
	xhr->override_mime = strdup(duk_safe_to_string(ctx, 0));
	return 0;
}

duk_ret_t dukky_xhr_response_type(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	duk_push_string(ctx, response_type_names[xhr->response_type]);
	return 1;
}

duk_ret_t dukky_xhr_set_response_type(duk_context *ctx, struct dukky_xhr *xhr)
{
	const char *name;
	require(ctx, xhr);
	name = duk_safe_to_string(ctx, 0);
	for (size_t i = 0; i < sizeof response_type_names / sizeof *response_type_names; i++) {
		if (strcmp(name, response_type_names[i]) == 0) {
			if (xhr->state == STATE_LOADING || xhr->state == STATE_DONE) {
				return throw_state(ctx, "responseType comes before the response");
			}
			xhr->response_type = (enum response_type)i;
			return 0;
		}
	}
	/* not one of the enumeration: ignored, as WebIDL says */
	return 0;
}

/* The body as text (UTF-8, its byte order mark dropped) */
static void push_text(duk_context *ctx, const struct dukky_xhr *xhr)
{
	const uint8_t *data = xhr->data;
	size_t length = xhr->length;
	if (length >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
		data += 3;
		length -= 3;
	}
	duk_push_lstring(ctx, length != 0 ? (const char *)data : "", length);
}

duk_ret_t dukky_xhr_response_text(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	if (xhr->response_type != RESPONSE_TEXT_DEFAULT && xhr->response_type != RESPONSE_TEXT) {
		return throw_state(ctx, "responseText is for the response types \"\" and \"text\"");
	}
	if (xhr->state != STATE_LOADING && xhr->state != STATE_DONE) {
		duk_push_string(ctx, "");
		return 1;
	}
	push_text(ctx, xhr);
	return 1;
}

static duk_ret_t decode_json(duk_context *ctx, void *udata)
{
	(void)udata;
	duk_json_decode(ctx, -1);
	return 1;
}

duk_ret_t dukky_xhr_response(duk_context *ctx, struct dukky_xhr *xhr)
{
	require(ctx, xhr);
	if (xhr->response_type == RESPONSE_TEXT_DEFAULT || xhr->response_type == RESPONSE_TEXT) {
		if (xhr->state != STATE_LOADING && xhr->state != STATE_DONE) {
			duk_push_string(ctx, "");
			return 1;
		}
		push_text(ctx, xhr);
		return 1;
	}
	if (xhr->state != STATE_DONE || xhr->is_network_error) {
		duk_push_null(ctx);
		return 1;
	}
	/* made once, the same object each time */
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, XHR_RESPONSE);
	if (!duk_is_undefined(ctx, -1)) {
		duk_remove(ctx, -2);
		return 1;
	}
	duk_pop(ctx);
	switch (xhr->response_type) {
	case RESPONSE_ARRAYBUFFER: {
		void *bytes = duk_push_buffer(ctx, xhr->length, false);
		if (xhr->length != 0) {
			memcpy(bytes, xhr->data, xhr->length);
		}
		break;
	}
	case RESPONSE_JSON:
		push_text(ctx, xhr);
		if (duk_safe_call(ctx, decode_json, NULL, 1, 1) != DUK_EXEC_SUCCESS) {
			duk_pop(ctx);
			duk_push_null(ctx);
		}
		break;
	default:
		/* blob and document: NetSurf has neither */
		duk_push_null(ctx);
		break;
	}
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, XHR_RESPONSE);
	duk_remove(ctx, -2);
	return 1;
}

/* new XMLHttpRequest() */
duk_ret_t dukky_xhr_constructor(duk_context *ctx)
{
	if (dukky_create_object(ctx, PROTO_NAME(XMLHTTPREQUEST), 0) != DUK_EXEC_SUCCESS) {
		return duk_error(ctx, DUK_ERR_ERROR, "XMLHttpRequest couldn't be made");
	}
	return 1;
}
