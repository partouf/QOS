/*
 * QOS: the remote JavaScript console (desktop/qos_js_console.h). A UDP
 * socket, looked at every POLL_MS by the scheduler (non-blocking: a
 * datagram socket with O_NONBLOCK); a reply goes back in pieces that fit
 * a datagram. What arrives runs wrapped in a function
 * that catches errors, turns the result into text (an element as its
 * outerHTML, a list or object as JSON) and hands it to __qosConsoleReply.
 */

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

extern "C" {
#include "utils/nsoption.h"
/* (netsurf/browser_window.h isn't C++: this one function of it) */
bool browser_window_exec(struct browser_window *bw, const char *src, size_t srclen);
#include "desktop/gui_internal.h"
#include "netsurf/misc.h"
#include "desktop/qos_logs.h"
#include "desktop/qos_js_console.h"
}

namespace qos_js_console::detail {

constexpr int POLL_MS = 100;
/* the most of a reply */
constexpr std::size_t MAX_REPLY = 1000000;
/* the most of it in one datagram (netstack doesn't fragment: 1472 bytes
 * of UDP in an Ethernet frame), after the datagram's first byte: '+' if
 * more follow, '.' in the last */
constexpr std::size_t PIECE = 1400;

static int socket_fd = -1;
static struct browser_window *window;
static std::string reply;
static bool has_reply;

/* Turns the result r into text: strings as they are, elements as their
 * outerHTML, node lists and arrays item by item, others as JSON */
constexpr const char *WRAPPER_START =
	"(function(){var __r;try{__r=(0,eval)(";
constexpr const char *WRAPPER_END =
	");var show=function(v,d){if(typeof v==='string')return d?JSON.stringify(v):v;"
	"if(v===undefined)return 'undefined';if(v===null)return 'null';"
	"if(typeof v==='function')return 'function '+(v.name||'');"
	"if(typeof Element!=='undefined'&&v instanceof Element){var h=v.outerHTML;return h.length>2000?h.slice(0,2000)+'...':h;}"
	"if(typeof Node!=='undefined'&&v instanceof Node)return v.nodeName+(v.nodeValue!==null?' '+JSON.stringify(v.nodeValue):'');"
	"if(d<2&&typeof v.length==='number'&&typeof v!=='string'&&(Array.isArray(v)||typeof v.item==='function')){"
	"var a=[];for(var i=0;i<v.length&&i<200;i++)a.push(show(v[i],d+1));return '['+a.join(',\\n ')+(v.length>200?',\\n ...':'')+']';}"
	"if(typeof v==='object'){try{return JSON.stringify(v,null,1);}catch(e){return String(v);}}return String(v);};"
	"__r=show(__r,0);}catch(e){__r='Uncaught '+(e&&e.stack?String(e)+'\\n'+e.stack:String(e));}"
	"__qosConsoleReply(String(__r));})()";

/* code as a JavaScript string literal */
static std::string quoted(const char *code, std::size_t length)
{
	std::string text = "\"";
	for (std::size_t i = 0; i < length; i++) {
		const auto c = static_cast<unsigned char>(code[i]);
		if (c == '"' || c == '\\') {
			text += '\\';
			text += static_cast<char>(c);
		} else if (c < 0x20) {
			char escape[8];
			std::snprintf(escape, sizeof escape, "\\u%04x", c);
			text += escape;
		} else {
			text += static_cast<char>(c);
		}
	}
	return text + "\"";
}

static void poll(void *)
{
	char message[65536];
	sockaddr_in sender{};
	socklen_t sender_length = sizeof sender;
	const ssize_t length = recvfrom(socket_fd, message, sizeof message, 0, reinterpret_cast<sockaddr *>(&sender),
		&sender_length);
	if (length > 0) {
		qos_log_console("eval", message, static_cast<std::size_t>(length));
		const std::string program = WRAPPER_START + quoted(message, static_cast<std::size_t>(length)) + WRAPPER_END;
		reply.clear();
		has_reply = false;
		if (window == nullptr || !browser_window_exec(window, program.data(), program.size())) {
			reply = "(no page with JavaScript to run it in)";
		} else if (!has_reply) {
			reply = "(no answer: the script didn't run to its end)";
		}
		if (reply.size() > MAX_REPLY) {
			reply.resize(MAX_REPLY);
		}
		qos_log_console("result", reply.data(), reply.size());
		std::size_t sent = 0;
		do {
			const std::size_t size = reply.size() - sent < PIECE ? reply.size() - sent : PIECE;
			char piece[PIECE + 1];
			piece[0] = sent + size < reply.size() ? '+' : '.';
			reply.copy(piece + 1, size, sent);
			sendto(socket_fd, piece, size + 1, 0, reinterpret_cast<sockaddr *>(&sender), sender_length);
			sent += size;
		} while (sent < reply.size());
	}
	guit->misc->schedule(POLL_MS, poll, nullptr);
}

static void start()
{
	const int port = nsoption_int(js_console);
	if (port <= 0 || port > 65535 || socket_fd >= 0) {
		return;
	}
	socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (socket_fd < 0) {
		return;
	}
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_port = htons(static_cast<std::uint16_t>(port));
	address.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(socket_fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0 ||
		fcntl(socket_fd, F_SETFL, O_NONBLOCK) != 0) {
		close(socket_fd);
		socket_fd = -1;
		return;
	}
	guit->misc->schedule(POLL_MS, poll, nullptr);
}

} // namespace qos_js_console::detail

/* exported interface documented in desktop/qos_js_console.h */
void qos_js_console_set_window(struct browser_window *bw)
{
	qos_js_console::detail::window = bw;
	qos_js_console::detail::start();
}

/* exported interface documented in desktop/qos_js_console.h */
void qos_js_console_forget_window(struct browser_window *bw)
{
	if (qos_js_console::detail::window == bw) {
		qos_js_console::detail::window = nullptr;
	}
}

/* exported interface documented in desktop/qos_js_console.h */
void qos_js_console_reply(const char *text, size_t length)
{
	qos_js_console::detail::reply.assign(text, length);
	qos_js_console::detail::has_reply = true;
}
