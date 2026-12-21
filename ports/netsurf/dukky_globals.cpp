/* NetSurf on QOS: the objects of a page's global object that aren't WebIDL
 * interfaces (NetSurf's bindings make those), installed before
 * polyfill.js runs. Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh. */

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "javascript/duktape/dukky.h"
}

void dukky_qos_globals(duk_context *ctx)
{
	dukky_computed_style_install(ctx);
	dukky_css_install(ctx);
	dukky_crypto_install(ctx);
	dukky_custom_elements_install(ctx);
	dukky_media_install(ctx);
	dukky_url_install(ctx);
}
