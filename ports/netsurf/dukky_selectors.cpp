/* NetSurf on QOS: selectors for scripts: querySelector, querySelectorAll,
 * matches, closest and getElementsByClassName (additions to the .bnd files,
 * in ports/netsurf). Copied to content/handlers/javascript/duktape by
 * ports/netsurf.sh.
 *
 * libcss can't do this: it only computes whole styles from style sheets
 * and keeps its own data on the nodes, it has no "does this element match
 * this selector". So the selectors are parsed and matched here, on libdom.
 * What isn't supported (namespaces, :lang(), ...) is a SyntaxError, as an
 * unknown selector is in browsers: libraries such as jQuery then match it
 * themselves. Pseudo-classes of state (:hover, :focus, ...) never match. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include <initializer_list>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>
#include <libwapcaplet/libwapcaplet.h>

#include "utils/log.h"

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}

/* On the global object: the prototype of the static NodeLists */
#define STATIC_NODE_LIST_MAGIC MAGIC(STATIC_NODE_LIST)

/* libdom's own: a live collection of the elements below root that
 * is_in_collection accepts (src/html/html_collection.h) */
struct dom_node_internal;
extern "C" {
typedef bool (*is_in_collection_function)(struct dom_node_internal *node, void *context);
dom_exception _dom_html_collection_create(struct dom_html_document *document,
		struct dom_node_internal *root, is_in_collection_function is_in_collection,
		void *context, struct dom_html_collection **collection);
}

enum combinator {
	COMBINATOR_NONE,
	COMBINATOR_DESCENDANT,
	COMBINATOR_CHILD,
	COMBINATOR_NEXT,
	COMBINATOR_LATER,
};

enum simple_kind {
	SIMPLE_ID,
	SIMPLE_CLASS,
	SIMPLE_ATTRIBUTE,
	SIMPLE_PSEUDO,
};

enum attribute_operator {
	ATTRIBUTE_EXISTS,
	ATTRIBUTE_EQUALS,
	ATTRIBUTE_WORD,
	ATTRIBUTE_DASH,
	ATTRIBUTE_PREFIX,
	ATTRIBUTE_SUFFIX,
	ATTRIBUTE_CONTAINS,
};

enum pseudo {
	PSEUDO_NOT,
	PSEUDO_IS,
	PSEUDO_HAS,
	PSEUDO_NTH_CHILD,
	PSEUDO_NTH_LAST_CHILD,
	PSEUDO_NTH_OF_TYPE,
	PSEUDO_NTH_LAST_OF_TYPE,
	PSEUDO_ONLY_CHILD,
	PSEUDO_ONLY_OF_TYPE,
	PSEUDO_ROOT,
	PSEUDO_EMPTY,
	PSEUDO_SCOPE,
	PSEUDO_CHECKED,
	PSEUDO_DISABLED,
	PSEUDO_ENABLED,
	PSEUDO_LINK,
	PSEUDO_REQUIRED,
	PSEUDO_OPTIONAL,
	PSEUDO_READ_ONLY,
	PSEUDO_READ_WRITE,
	PSEUDO_ALWAYS,
	PSEUDO_NEVER,
};

struct selector_list;

struct simple {
	enum simple_kind kind;
	dom_string *name; /* the attribute's, the id */
	lwc_string *class_name;
	const char *value;
	size_t value_length;
	enum attribute_operator comparison;
	bool is_caseless;
	enum pseudo pseudo;
	long a, b; /* an+b */
	struct selector_list *list; /* :not(), :is(), :has(), nth "of" */
};

struct compound {
	const char *tag; /* NULL for any */
	size_t tag_length;
	struct simple *simples;
	size_t simple_count;
	bool is_never; /* has a pseudo-element */
	enum combinator left; /* between the compound before and this one */
};

struct complex {
	struct compound *compounds;
	size_t count;
	enum combinator leading; /* in :has(), to the element it is on */
};

struct selector_list {
	struct complex *items;
	size_t count;
};

/* What a parse allocates, freed together */
struct arena {
	void **blocks;
	size_t block_count, block_capacity;
	dom_string **strings;
	size_t string_count, string_capacity;
	lwc_string **names;
	size_t name_count, name_capacity;
	bool has_failed;
};

struct parser {
	const char *text;
	size_t length, at;
	struct arena *arena;
};

struct buffer {
	char *data;
	size_t length, capacity;
};

/* Matching: the scope (:scope) */
struct match_context {
	dom_node *scope;
};

static bool keep(void ***items, size_t *count, size_t *capacity, void *item)
{
	if (*count == *capacity) {
		size_t capacity_next = *capacity != 0 ? *capacity * 2 : 16;
		void **grown = static_cast<void **>(realloc(*items, capacity_next * sizeof **items));
		if (grown == NULL) {
			return false;
		}
		*items = grown;
		*capacity = capacity_next;
	}
	(*items)[(*count)++] = item;
	return true;
}

static void *arena_allocate(struct arena *arena, size_t size)
{
	void *block = calloc(1, size != 0 ? size : 1);
	if (block == NULL || !keep(&arena->blocks, &arena->block_count, &arena->block_capacity, block)) {
		free(block);
		arena->has_failed = true;
		return NULL;
	}
	return block;
}

static void arena_free(struct arena *arena)
{
	for (size_t i = 0; i < arena->block_count; i++) {
		free(arena->blocks[i]);
	}
	for (size_t i = 0; i < arena->string_count; i++) {
		dom_string_unref(arena->strings[i]);
	}
	for (size_t i = 0; i < arena->name_count; i++) {
		lwc_string_unref(arena->names[i]);
	}
	free(arena->blocks);
	free(arena->strings);
	free(arena->names);
}

static dom_string *arena_dom_string(struct arena *arena, const char *text, size_t length)
{
	dom_string *string = NULL;
	if (dom_string_create((const uint8_t *)text, length, &string) != DOM_NO_ERR) {
		arena->has_failed = true;
		return NULL;
	}
	if (!keep((void ***)&arena->strings, &arena->string_count, &arena->string_capacity, string)) {
		dom_string_unref(string);
		arena->has_failed = true;
		return NULL;
	}
	return string;
}

static lwc_string *arena_name(struct arena *arena, const char *text, size_t length)
{
	lwc_string *name = NULL;
	if (lwc_intern_string(text, length, &name) != lwc_error_ok) {
		arena->has_failed = true;
		return NULL;
	}
	if (!keep((void ***)&arena->names, &arena->name_count, &arena->name_capacity, name)) {
		lwc_string_unref(name);
		arena->has_failed = true;
		return NULL;
	}
	return name;
}

/* An array grown inside the arena: the old one stays until the arena goes */
static void *arena_grow(struct arena *arena, void *items, size_t count, size_t size)
{
	bool is_full = count == 0 || (count >= 4 && (count & (count - 1)) == 0);
	if (!is_full) {
		return items;
	}
	size_t capacity = count == 0 ? 4 : count * 2;
	void *grown = arena_allocate(arena, capacity * size);
	if (grown != NULL && count != 0) {
		memcpy(grown, items, count * size);
	}
	return grown;
}

static bool buffer_add(struct buffer *buffer, const char *bytes, size_t length)
{
	if (buffer->length + length > buffer->capacity) {
		size_t capacity = std::max<size_t>({32, buffer->capacity * 2, buffer->length + length});
		char *grown = static_cast<char *>(realloc(buffer->data, capacity));
		if (grown == NULL) {
			return false;
		}
		buffer->data = grown;
		buffer->capacity = capacity;
	}
	memcpy(buffer->data + buffer->length, bytes, length);
	buffer->length += length;
	return true;
}

static bool buffer_add_code_point(struct buffer *buffer, uint32_t code)
{
	char bytes[4];
	size_t length;
	if (code == 0 || (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF) {
		code = 0xFFFD;
	}
	if (code < 0x80) {
		bytes[0] = (char)code;
		length = 1;
	} else if (code < 0x800) {
		bytes[0] = (char)(0xC0 | (code >> 6));
		bytes[1] = (char)(0x80 | (code & 0x3F));
		length = 2;
	} else if (code < 0x10000) {
		bytes[0] = (char)(0xE0 | (code >> 12));
		bytes[1] = (char)(0x80 | ((code >> 6) & 0x3F));
		bytes[2] = (char)(0x80 | (code & 0x3F));
		length = 3;
	} else {
		bytes[0] = (char)(0xF0 | (code >> 18));
		bytes[1] = (char)(0x80 | ((code >> 12) & 0x3F));
		bytes[2] = (char)(0x80 | ((code >> 6) & 0x3F));
		bytes[3] = (char)(0x80 | (code & 0x3F));
		length = 4;
	}
	return buffer_add(buffer, bytes, length);
}

static char lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool is_digit(char c)
{
	return c >= '0' && c <= '9';
}

static bool is_hex_digit(char c)
{
	return is_digit(c) || (lower(c) >= 'a' && lower(c) <= 'f');
}

static bool is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static bool is_name_start(char c)
{
	return (lower(c) >= 'a' && lower(c) <= 'z') || c == '_' || (unsigned char)c >= 0x80;
}

static bool is_name_character(char c)
{
	return is_name_start(c) || is_digit(c) || c == '-';
}

static char peek_at(const struct parser *parser, size_t offset)
{
	return parser->at + offset < parser->length ? parser->text[parser->at + offset] : '\0';
}

static char peek(const struct parser *parser)
{
	return peek_at(parser, 0);
}

static bool is_end(const struct parser *parser)
{
	return parser->at >= parser->length;
}

static bool skip_spaces(struct parser *parser)
{
	size_t start = parser->at;
	while (!is_end(parser) && is_space(peek(parser))) {
		parser->at++;
	}
	return parser->at != start;
}

static bool is_escape_at(const struct parser *parser, size_t offset)
{
	return peek_at(parser, offset) == '\\' && parser->at + offset + 1 < parser->length &&
		peek_at(parser, offset + 1) != '\n';
}

static bool is_identifier_start(const struct parser *parser)
{
	char c = peek(parser);
	if (c == '-') {
		char next = peek_at(parser, 1);
		return is_name_start(next) || next == '-' || is_escape_at(parser, 1);
	}
	return is_name_start(c) || is_escape_at(parser, 0);
}

/* After a backslash: a code point in hexadecimal and a space, or a character */
static bool read_escape(struct parser *parser, struct buffer *buffer)
{
	parser->at++;
	if (is_hex_digit(peek(parser))) {
		uint32_t code = 0;
		for (int i = 0; i < 6 && is_hex_digit(peek(parser)); i++) {
			char c = lower(peek(parser));
			code = code * 16 + (uint32_t)(is_digit(c) ? c - '0' : c - 'a' + 10);
			parser->at++;
		}
		if (peek(parser) == '\r' && peek_at(parser, 1) == '\n') {
			parser->at += 2;
		} else if (is_space(peek(parser))) {
			parser->at++;
		}
		return buffer_add_code_point(buffer, code);
	}
	if (is_end(parser)) {
		return buffer_add_code_point(buffer, 0xFFFD);
	}
	return buffer_add(buffer, parser->text + parser->at++, 1);
}

/* The identifier at the parser, decoded, in the arena; NULL if there is none */
static const char *read_identifier(struct parser *parser, size_t *length)
{
	struct buffer buffer = {};
	const char *identifier = NULL;
	if (!is_identifier_start(parser)) {
		return NULL;
	}
	bool is_ok = true;
	while (is_ok && !is_end(parser)) {
		if (is_escape_at(parser, 0)) {
			is_ok = read_escape(parser, &buffer);
		} else if (is_name_character(peek(parser))) {
			is_ok = buffer_add(&buffer, parser->text + parser->at++, 1);
		} else {
			break;
		}
	}
	if (is_ok) {
		char *copy = static_cast<char *>(arena_allocate(parser->arena, buffer.length + 1));
		if (copy != NULL) {
			memcpy(copy, buffer.data, buffer.length);
			*length = buffer.length;
			identifier = copy;
		}
	} else {
		parser->arena->has_failed = true;
	}
	free(buffer.data);
	return identifier;
}

static const char *read_string(struct parser *parser, size_t *length)
{
	struct buffer buffer = {};
	const char *string = NULL;
	char quote = parser->text[parser->at++];
	bool is_ok = true;
	while (is_ok && !is_end(parser) && peek(parser) != quote) {
		if (peek(parser) == '\\') {
			if (peek_at(parser, 1) == '\n') {
				parser->at += 2;
			} else {
				is_ok = read_escape(parser, &buffer);
			}
		} else if (peek(parser) == '\n') {
			is_ok = false;
		} else {
			is_ok = buffer_add(&buffer, parser->text + parser->at++, 1);
		}
	}
	if (is_ok && !is_end(parser)) {
		parser->at++;
		char *copy = static_cast<char *>(arena_allocate(parser->arena, buffer.length + 1));
		if (copy != NULL) {
			memcpy(copy, buffer.data, buffer.length);
			*length = buffer.length;
			string = copy;
		}
	}
	free(buffer.data);
	return string;
}

static bool is_word(const char *text, size_t length, const char *word)
{
	size_t word_length = strlen(word);
	if (length != word_length) {
		return false;
	}
	for (size_t i = 0; i < length; i++) {
		if (lower(text[i]) != word[i]) {
			return false;
		}
	}
	return true;
}

static struct selector_list *parse_list(struct parser *parser, bool is_relative);

static bool parse_attribute(struct parser *parser, struct simple *simple)
{
	size_t length = 0;
	parser->at++;
	skip_spaces(parser);
	const char *name = read_identifier(parser, &length);
	if (name == NULL) {
		return false;
	}
	char *lowered = (char *)name;
	for (size_t i = 0; i < length; i++) {
		lowered[i] = lower(lowered[i]);
	}
	simple->kind = SIMPLE_ATTRIBUTE;
	simple->name = arena_dom_string(parser->arena, name, length);
	skip_spaces(parser);
	char c = peek(parser);
	if (c == ']') {
		parser->at++;
		simple->comparison = ATTRIBUTE_EXISTS;
		return simple->name != NULL;
	}
	if (c == '=') {
		simple->comparison = ATTRIBUTE_EQUALS;
		parser->at++;
	} else if (peek_at(parser, 1) == '=') {
		switch (c) {
		case '~': simple->comparison = ATTRIBUTE_WORD; break;
		case '|': simple->comparison = ATTRIBUTE_DASH; break;
		case '^': simple->comparison = ATTRIBUTE_PREFIX; break;
		case '$': simple->comparison = ATTRIBUTE_SUFFIX; break;
		case '*': simple->comparison = ATTRIBUTE_CONTAINS; break;
		default: return false;
		}
		parser->at += 2;
	} else {
		return false;
	}
	skip_spaces(parser);
	if (peek(parser) == '"' || peek(parser) == '\'') {
		simple->value = read_string(parser, &simple->value_length);
	} else {
		simple->value = read_identifier(parser, &simple->value_length);
	}
	if (simple->value == NULL) {
		return false;
	}
	skip_spaces(parser);
	if (is_identifier_start(parser)) {
		size_t flag_length = 0;
		const char *flag = read_identifier(parser, &flag_length);
		if (flag == NULL || flag_length != 1 || (lower(flag[0]) != 'i' && lower(flag[0]) != 's')) {
			return false;
		}
		simple->is_caseless = lower(flag[0]) == 'i';
		skip_spaces(parser);
	}
	if (peek(parser) != ']') {
		return false;
	}
	parser->at++;
	return simple->name != NULL;
}

/* an+b, odd or even, up to ")" or " of" */
static bool parse_nth(struct parser *parser, struct simple *simple)
{
	skip_spaces(parser);
	if (is_identifier_start(parser) && peek(parser) != '-' && lower(peek(parser)) != 'n') {
		size_t length = 0;
		const char *word = read_identifier(parser, &length);
		if (word == NULL) {
			return false;
		}
		if (is_word(word, length, "odd")) {
			simple->a = 2;
			simple->b = 1;
		} else if (is_word(word, length, "even")) {
			simple->a = 2;
			simple->b = 0;
		} else {
			return false;
		}
		return true;
	}
	long sign = 1;
	if (peek(parser) == '+' || peek(parser) == '-') {
		sign = peek(parser) == '-' ? -1 : 1;
		parser->at++;
	}
	bool has_digits = false;
	long number = 0;
	while (is_digit(peek(parser))) {
		has_digits = true;
		if (number < 100000000) {
			number = number * 10 + (peek(parser) - '0');
		}
		parser->at++;
	}
	if (lower(peek(parser)) != 'n') {
		simple->a = 0;
		simple->b = sign * number;
		return has_digits;
	}
	parser->at++;
	simple->a = sign * (has_digits ? number : 1);
	simple->b = 0;
	skip_spaces(parser);
	if (peek(parser) == '+' || peek(parser) == '-') {
		long b_sign = peek(parser) == '-' ? -1 : 1;
		parser->at++;
		skip_spaces(parser);
		if (!is_digit(peek(parser))) {
			return false;
		}
		long b = 0;
		while (is_digit(peek(parser))) {
			if (b < 100000000) {
				b = b * 10 + (peek(parser) - '0');
			}
			parser->at++;
		}
		simple->b = b_sign * b;
	}
	return true;
}

struct pseudo_name {
	const char *name;
	enum pseudo pseudo;
	long a, b;
};

static const struct pseudo_name plain_pseudos[] = {
	{"root", PSEUDO_ROOT, 0, 0},
	{"empty", PSEUDO_EMPTY, 0, 0},
	{"scope", PSEUDO_SCOPE, 0, 0},
	{"first-child", PSEUDO_NTH_CHILD, 0, 1},
	{"last-child", PSEUDO_NTH_LAST_CHILD, 0, 1},
	{"only-child", PSEUDO_ONLY_CHILD, 0, 0},
	{"first-of-type", PSEUDO_NTH_OF_TYPE, 0, 1},
	{"last-of-type", PSEUDO_NTH_LAST_OF_TYPE, 0, 1},
	{"only-of-type", PSEUDO_ONLY_OF_TYPE, 0, 0},
	{"checked", PSEUDO_CHECKED, 0, 0},
	{"disabled", PSEUDO_DISABLED, 0, 0},
	{"enabled", PSEUDO_ENABLED, 0, 0},
	{"link", PSEUDO_LINK, 0, 0},
	{"any-link", PSEUDO_LINK, 0, 0},
	{"required", PSEUDO_REQUIRED, 0, 0},
	{"optional", PSEUDO_OPTIONAL, 0, 0},
	{"read-only", PSEUDO_READ_ONLY, 0, 0},
	{"read-write", PSEUDO_READ_WRITE, 0, 0},
	{"defined", PSEUDO_ALWAYS, 0, 0},
	{"hover", PSEUDO_NEVER, 0, 0},
	{"active", PSEUDO_NEVER, 0, 0},
	{"focus", PSEUDO_NEVER, 0, 0},
	{"focus-within", PSEUDO_NEVER, 0, 0},
	{"focus-visible", PSEUDO_NEVER, 0, 0},
	{"visited", PSEUDO_NEVER, 0, 0},
	{"target", PSEUDO_NEVER, 0, 0},
	{"target-within", PSEUDO_NEVER, 0, 0},
	{"indeterminate", PSEUDO_NEVER, 0, 0},
	{"placeholder-shown", PSEUDO_NEVER, 0, 0},
	{"autofill", PSEUDO_NEVER, 0, 0},
	{"fullscreen", PSEUDO_NEVER, 0, 0},
	{"modal", PSEUDO_NEVER, 0, 0},
	{"popover-open", PSEUDO_NEVER, 0, 0},
};

static const char *const legacy_pseudo_elements[] = {
	"before", "after", "first-line", "first-letter",
};

static const char *const pseudo_elements[] = {
	"before", "after", "first-line", "first-letter", "marker", "placeholder",
	"selection", "backdrop", "file-selector-button", "cue", "part", "slotted",
};

static bool is_pseudo_element(const char *name, size_t length, bool is_legacy)
{
	if (!is_legacy && length > 1 && name[0] == '-') {
		return true; /* ::-webkit-..., ::-moz-... */
	}
	const char *const *names = is_legacy ? legacy_pseudo_elements : pseudo_elements;
	size_t count = is_legacy ? sizeof legacy_pseudo_elements / sizeof *legacy_pseudo_elements
		: sizeof pseudo_elements / sizeof *pseudo_elements;
	for (size_t i = 0; i < count; i++) {
		if (is_word(name, length, names[i])) {
			return true;
		}
	}
	return false;
}

/* After ":" or "::"; false for a syntax error */
static bool parse_pseudo(struct parser *parser, struct compound *compound, struct simple *simple, bool *is_simple)
{
	size_t length = 0;
	bool is_element = false;
	parser->at++;
	if (peek(parser) == ':') {
		is_element = true;
		parser->at++;
	}
	const char *name = read_identifier(parser, &length);
	if (name == NULL) {
		return false;
	}
	*is_simple = false;
	if (peek(parser) == '(') {
		parser->at++;
		if (is_element) {
			/* ::part(), ::slotted(): skipped, they never match */
			int depth = 1;
			while (!is_end(parser) && depth > 0) {
				char c = parser->text[parser->at++];
				depth += c == '(' ? 1 : c == ')' ? -1 : 0;
			}
			compound->is_never = true;
			return depth == 0 && is_pseudo_element(name, length, false);
		}
		simple->kind = SIMPLE_PSEUDO;
		if (is_word(name, length, "not")) {
			simple->pseudo = PSEUDO_NOT;
		} else if (is_word(name, length, "is") || is_word(name, length, "where") ||
				is_word(name, length, "matches") || is_word(name, length, "-webkit-any")) {
			simple->pseudo = PSEUDO_IS;
		} else if (is_word(name, length, "has")) {
			simple->pseudo = PSEUDO_HAS;
		} else if (is_word(name, length, "nth-child")) {
			simple->pseudo = PSEUDO_NTH_CHILD;
		} else if (is_word(name, length, "nth-last-child")) {
			simple->pseudo = PSEUDO_NTH_LAST_CHILD;
		} else if (is_word(name, length, "nth-of-type")) {
			simple->pseudo = PSEUDO_NTH_OF_TYPE;
		} else if (is_word(name, length, "nth-last-of-type")) {
			simple->pseudo = PSEUDO_NTH_LAST_OF_TYPE;
		} else {
			return false;
		}
		if (simple->pseudo == PSEUDO_NOT || simple->pseudo == PSEUDO_IS || simple->pseudo == PSEUDO_HAS) {
			simple->list = parse_list(parser, simple->pseudo == PSEUDO_HAS);
			if (simple->list == NULL) {
				return false;
			}
		} else {
			if (!parse_nth(parser, simple)) {
				return false;
			}
			bool had_space = skip_spaces(parser);
			if (had_space && (simple->pseudo == PSEUDO_NTH_CHILD || simple->pseudo == PSEUDO_NTH_LAST_CHILD) &&
					lower(peek(parser)) == 'o' && lower(peek_at(parser, 1)) == 'f' && is_space(peek_at(parser, 2))) {
				parser->at += 2;
				simple->list = parse_list(parser, false);
				if (simple->list == NULL) {
					return false;
				}
			}
		}
		skip_spaces(parser);
		if (peek(parser) != ')') {
			return false;
		}
		parser->at++;
		*is_simple = true;
		return true;
	}
	if (is_element || is_pseudo_element(name, length, true)) {
		compound->is_never = true;
		return is_pseudo_element(name, length, is_element);
	}
	for (size_t i = 0; i < sizeof plain_pseudos / sizeof *plain_pseudos; i++) {
		if (is_word(name, length, plain_pseudos[i].name)) {
			simple->kind = SIMPLE_PSEUDO;
			simple->pseudo = plain_pseudos[i].pseudo;
			simple->a = plain_pseudos[i].a;
			simple->b = plain_pseudos[i].b;
			*is_simple = true;
			return true;
		}
	}
	return false;
}

static bool parse_compound(struct parser *parser, struct compound *compound)
{
	bool has_any = false;
	if (peek(parser) == '*') {
		parser->at++;
		has_any = true;
	} else if (is_identifier_start(parser)) {
		compound->tag = read_identifier(parser, &compound->tag_length);
		if (compound->tag == NULL) {
			return false;
		}
		has_any = true;
	}
	if (peek(parser) == '|') {
		return false; /* namespaces */
	}
	for (;;) {
		struct simple simple = {};
		bool is_simple = true;
		size_t length = 0;
		char c = peek(parser);
		if (c == '#') {
			parser->at++;
			const char *id = read_identifier(parser, &length);
			if (id == NULL) {
				return false;
			}
			simple.kind = SIMPLE_ID;
			simple.value = id;
			simple.value_length = length;
		} else if (c == '.') {
			parser->at++;
			const char *class_name = read_identifier(parser, &length);
			if (class_name == NULL) {
				return false;
			}
			simple.kind = SIMPLE_CLASS;
			simple.class_name = arena_name(parser->arena, class_name, length);
			if (simple.class_name == NULL) {
				return false;
			}
		} else if (c == '[') {
			if (!parse_attribute(parser, &simple)) {
				return false;
			}
		} else if (c == ':') {
			if (!parse_pseudo(parser, compound, &simple, &is_simple)) {
				return false;
			}
		} else {
			break;
		}
		has_any = true;
		if (is_simple) {
			compound->simples = static_cast<struct simple *>(
				arena_grow(parser->arena, compound->simples, compound->simple_count, sizeof simple));
			if (compound->simples == NULL) {
				return false;
			}
			compound->simples[compound->simple_count++] = simple;
		}
	}
	return has_any;
}

static enum combinator combinator_of(char c)
{
	switch (c) {
	case '>': return COMBINATOR_CHILD;
	case '+': return COMBINATOR_NEXT;
	case '~': return COMBINATOR_LATER;
	default: return COMBINATOR_NONE;
	}
}

static bool add_compound(struct parser *parser, struct complex *complex, enum combinator left)
{
	struct compound compound = {};
	compound.left = left;
	if (!parse_compound(parser, &compound)) {
		return false;
	}
	complex->compounds = static_cast<struct compound *>(
		arena_grow(parser->arena, complex->compounds, complex->count, sizeof compound));
	if (complex->compounds == NULL) {
		return false;
	}
	complex->compounds[complex->count++] = compound;
	return true;
}

static bool parse_complex(struct parser *parser, struct complex *complex, bool is_relative)
{
	skip_spaces(parser);
	complex->leading = COMBINATOR_NONE;
	if (is_relative) {
		complex->leading = combinator_of(peek(parser));
		if (complex->leading != COMBINATOR_NONE) {
			parser->at++;
			skip_spaces(parser);
		} else {
			complex->leading = COMBINATOR_DESCENDANT;
		}
	}
	if (!add_compound(parser, complex, COMBINATOR_NONE)) {
		return false;
	}
	for (;;) {
		bool had_space = skip_spaces(parser);
		char c = peek(parser);
		enum combinator combinator = combinator_of(c);
		if (combinator != COMBINATOR_NONE) {
			parser->at++;
			skip_spaces(parser);
		} else if (is_end(parser) || c == ',' || c == ')') {
			return true;
		} else if (had_space) {
			combinator = COMBINATOR_DESCENDANT;
		} else {
			return false;
		}
		if (!add_compound(parser, complex, combinator)) {
			return false;
		}
	}
}

/* Selectors separated by commas, up to the end or a ")" (left there) */
static struct selector_list *parse_list(struct parser *parser, bool is_relative)
{
	struct selector_list *list = static_cast<struct selector_list *>(arena_allocate(parser->arena, sizeof *list));
	if (list == NULL) {
		return NULL;
	}
	for (;;) {
		struct complex complex = {};
		if (!parse_complex(parser, &complex, is_relative)) {
			return NULL;
		}
		list->items = static_cast<struct complex *>(
			arena_grow(parser->arena, list->items, list->count, sizeof complex));
		if (list->items == NULL) {
			return NULL;
		}
		list->items[list->count++] = complex;
		if (peek(parser) != ',') {
			return list;
		}
		parser->at++;
	}
}

/* The selectors in text; NULL for a syntax error (or no memory: arena) */
static struct selector_list *parse_selectors(struct arena *arena, const char *text, size_t length)
{
	struct parser parser = {text, length, 0, arena};
	struct selector_list *list = parse_list(&parser, false);
	if (list == NULL || !is_end(&parser) || arena->has_failed) {
		return NULL;
	}
	return list;
}

/* The tree, through libdom; every node returned is a reference */

static bool is_element(dom_node *node)
{
	dom_node_type type;
	return dom_node_get_node_type(node, &type) == DOM_NO_ERR && type == DOM_ELEMENT_NODE;
}

static dom_node *parent_element(dom_node *node)
{
	dom_node *parent = NULL;
	if (dom_node_get_parent_node(node, &parent) != DOM_NO_ERR || parent == NULL) {
		return NULL;
	}
	if (!is_element(parent)) {
		dom_node_unref(parent);
		return NULL;
	}
	return parent;
}

static dom_node *sibling_element(dom_node *node, bool is_next)
{
	dom_node *sibling = dom_node_ref(node);
	for (;;) {
		dom_node *other = NULL;
		dom_exception err = is_next ? dom_node_get_next_sibling(sibling, &other)
			: dom_node_get_previous_sibling(sibling, &other);
		dom_node_unref(sibling);
		if (err != DOM_NO_ERR || other == NULL) {
			return NULL;
		}
		if (is_element(other)) {
			return other;
		}
		sibling = other;
	}
}

/* The node after node in tree order below root, or NULL */
static dom_node *next_in_tree(dom_node *node, dom_node *root, bool may_descend)
{
	dom_node *next = NULL;
	if (may_descend && dom_node_get_first_child(node, &next) == DOM_NO_ERR && next != NULL) {
		return next;
	}
	dom_node *at = dom_node_ref(node);
	while (at != root) {
		if (dom_node_get_next_sibling(at, &next) == DOM_NO_ERR && next != NULL) {
			dom_node_unref(at);
			return next;
		}
		dom_node *parent = NULL;
		if (dom_node_get_parent_node(at, &parent) != DOM_NO_ERR || parent == NULL) {
			break;
		}
		dom_node_unref(at);
		at = parent;
	}
	dom_node_unref(at);
	return NULL;
}

static bool is_text_equal(const char *a, size_t a_length, const char *b, size_t b_length, bool is_caseless)
{
	if (a_length != b_length) {
		return false;
	}
	for (size_t i = 0; i < a_length; i++) {
		if (is_caseless ? lower(a[i]) != lower(b[i]) : a[i] != b[i]) {
			return false;
		}
	}
	return true;
}

static bool has_name(dom_node *element, const char *name, size_t length)
{
	dom_string *node_name = NULL;
	if (dom_node_get_node_name(element, &node_name) != DOM_NO_ERR || node_name == NULL) {
		return false;
	}
	bool is_equal = is_text_equal(dom_string_data(node_name), dom_string_byte_length(node_name), name, length, true);
	dom_string_unref(node_name);
	return is_equal;
}

static bool has_tag(dom_node *element, const char *name)
{
	return has_name(element, name, strlen(name));
}

static bool has_same_name(dom_node *element, dom_node *other)
{
	dom_string *a = NULL, *b = NULL;
	bool is_equal = false;
	if (dom_node_get_node_name(element, &a) == DOM_NO_ERR && a != NULL &&
			dom_node_get_node_name(other, &b) == DOM_NO_ERR && b != NULL) {
		is_equal = dom_string_caseless_isequal(a, b);
	}
	if (a != NULL) {
		dom_string_unref(a);
	}
	if (b != NULL) {
		dom_string_unref(b);
	}
	return is_equal;
}

/* An attribute name of the pseudo-classes, made once */
static dom_string *known_name(const char *name)
{
	static struct {
		const char *name;
		dom_string *string;
	} names[] = {
		{"id", NULL}, {"type", NULL}, {"href", NULL}, {"disabled", NULL},
		{"required", NULL}, {"readonly", NULL}, {"contenteditable", NULL},
	};
	for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
		if (strcmp(names[i].name, name) == 0) {
			if (names[i].string == NULL) {
				dom_string_create((const uint8_t *)name, strlen(name), &names[i].string);
			}
			return names[i].string;
		}
	}
	return NULL;
}

static dom_string *attribute(dom_node *element, dom_string *name)
{
	dom_string *value = NULL;
	if (name == NULL || dom_element_get_attribute(element, name, &value) != DOM_NO_ERR) {
		return NULL;
	}
	return value;
}

static bool has_attribute(dom_node *element, const char *name)
{
	bool has = false;
	dom_string *string = known_name(name);
	return string != NULL && dom_element_has_attribute(element, string, &has) == DOM_NO_ERR && has;
}

static bool is_attribute_value(dom_node *element, const char *name, const char *value)
{
	dom_string *string = attribute(element, known_name(name));
	if (string == NULL) {
		return false;
	}
	bool is_equal = is_text_equal(dom_string_data(string), dom_string_byte_length(string), value, strlen(value), true);
	dom_string_unref(string);
	return is_equal;
}

static bool is_value_match(const struct simple *simple, const char *value, size_t length)
{
	const char *wanted = simple->value;
	size_t wanted_length = simple->value_length;
	bool is_caseless = simple->is_caseless;
	switch (simple->comparison) {
	case ATTRIBUTE_EXISTS:
		return true;
	case ATTRIBUTE_EQUALS:
		return is_text_equal(value, length, wanted, wanted_length, is_caseless);
	case ATTRIBUTE_DASH:
		return is_text_equal(value, length, wanted, wanted_length, is_caseless) ||
			(length > wanted_length && value[wanted_length] == '-' &&
			 is_text_equal(value, wanted_length, wanted, wanted_length, is_caseless));
	case ATTRIBUTE_PREFIX:
		return wanted_length != 0 && length >= wanted_length &&
			is_text_equal(value, wanted_length, wanted, wanted_length, is_caseless);
	case ATTRIBUTE_SUFFIX:
		return wanted_length != 0 && length >= wanted_length &&
			is_text_equal(value + length - wanted_length, wanted_length, wanted, wanted_length, is_caseless);
	case ATTRIBUTE_CONTAINS:
		if (wanted_length == 0) {
			return false;
		}
		for (size_t at = 0; at + wanted_length <= length; at++) {
			if (is_text_equal(value + at, wanted_length, wanted, wanted_length, is_caseless)) {
				return true;
			}
		}
		return false;
	case ATTRIBUTE_WORD:
		if (wanted_length == 0) {
			return false;
		}
		for (size_t i = 0; i < wanted_length; i++) {
			if (is_space(wanted[i])) {
				return false;
			}
		}
		for (size_t at = 0; at < length;) {
			while (at < length && is_space(value[at])) {
				at++;
			}
			size_t start = at;
			while (at < length && !is_space(value[at])) {
				at++;
			}
			if (at > start && is_text_equal(value + start, at - start, wanted, wanted_length, is_caseless)) {
				return true;
			}
		}
		return false;
	}
	return false;
}

static bool is_nth(long a, long b, long position)
{
	if (a == 0) {
		return position == b;
	}
	long steps = position - b;
	return steps % a == 0 && steps / a >= 0;
}

static bool matches_list(const struct selector_list *list, dom_node *element, const struct match_context *context);

/* The position of element among its siblings that are counted, from 1 */
static long position_of(dom_node *element, bool is_from_end, bool is_of_type, const struct selector_list *of,
		const struct match_context *context)
{
	long position = 1;
	dom_node *sibling = sibling_element(element, is_from_end);
	while (sibling != NULL) {
		if ((!is_of_type || has_same_name(sibling, element)) &&
				(of == NULL || matches_list(of, sibling, context))) {
			position++;
		}
		dom_node *other = sibling_element(sibling, is_from_end);
		dom_node_unref(sibling);
		sibling = other;
	}
	return position;
}

static bool is_empty(dom_node *element)
{
	dom_node *child = NULL;
	if (dom_node_get_first_child(element, &child) != DOM_NO_ERR) {
		return false;
	}
	while (child != NULL) {
		dom_node_type type = DOM_ELEMENT_NODE;
		dom_node_get_node_type(child, &type);
		bool is_content = type == DOM_ELEMENT_NODE;
		if (type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE) {
			dom_string *data = NULL;
			if (dom_characterdata_get_data(child, &data) == DOM_NO_ERR && data != NULL) {
				is_content = dom_string_byte_length(data) != 0;
				dom_string_unref(data);
			}
		}
		if (is_content) {
			dom_node_unref(child);
			return false;
		}
		dom_node *next = NULL;
		dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		child = next;
	}
	return true;
}

static bool is_form_control(dom_node *element)
{
	return has_tag(element, "button") || has_tag(element, "input") || has_tag(element, "select") ||
		has_tag(element, "textarea") || has_tag(element, "optgroup") || has_tag(element, "option") ||
		has_tag(element, "fieldset");
}

static bool is_checked(dom_node *element)
{
	bool is_on = false;
	if (has_tag(element, "input")) {
		if (!is_attribute_value(element, "type", "checkbox") && !is_attribute_value(element, "type", "radio")) {
			return false;
		}
		return dom_html_input_element_get_checked((dom_html_input_element *)element, &is_on) == DOM_NO_ERR && is_on;
	}
	if (has_tag(element, "option")) {
		return dom_html_option_element_get_selected((dom_html_option_element *)element, &is_on) == DOM_NO_ERR && is_on;
	}
	return false;
}

static bool is_writable(dom_node *element)
{
	if (has_tag(element, "input") || has_tag(element, "textarea")) {
		return !has_attribute(element, "readonly") && !has_attribute(element, "disabled");
	}
	dom_string *editable = attribute(element, known_name("contenteditable"));
	if (editable == NULL) {
		return false;
	}
	bool is_on = !is_text_equal(dom_string_data(editable), dom_string_byte_length(editable), "false", 5, true);
	dom_string_unref(editable);
	return is_on;
}

static bool is_root(dom_node *element)
{
	dom_node *parent = NULL;
	dom_node_type type = DOM_ELEMENT_NODE;
	if (dom_node_get_parent_node(element, &parent) != DOM_NO_ERR || parent == NULL) {
		return false;
	}
	dom_node_get_node_type(parent, &type);
	dom_node_unref(parent);
	return type == DOM_DOCUMENT_NODE;
}

static bool has_relative(const struct complex *complex, dom_node *anchor, const struct match_context *context);

static bool matches_pseudo(const struct simple *simple, dom_node *element, const struct match_context *context)
{
	switch (simple->pseudo) {
	case PSEUDO_NOT:
		return !matches_list(simple->list, element, context);
	case PSEUDO_IS:
		return matches_list(simple->list, element, context);
	case PSEUDO_HAS:
		for (size_t i = 0; i < simple->list->count; i++) {
			if (has_relative(&simple->list->items[i], element, context)) {
				return true;
			}
		}
		return false;
	case PSEUDO_NTH_CHILD:
	case PSEUDO_NTH_LAST_CHILD:
		if (simple->list != NULL && !matches_list(simple->list, element, context)) {
			return false;
		}
		return is_nth(simple->a, simple->b,
			position_of(element, simple->pseudo == PSEUDO_NTH_LAST_CHILD, false, simple->list, context));
	case PSEUDO_NTH_OF_TYPE:
	case PSEUDO_NTH_LAST_OF_TYPE:
		return is_nth(simple->a, simple->b,
			position_of(element, simple->pseudo == PSEUDO_NTH_LAST_OF_TYPE, true, NULL, context));
	case PSEUDO_ONLY_CHILD:
	case PSEUDO_ONLY_OF_TYPE: {
		bool is_of_type = simple->pseudo == PSEUDO_ONLY_OF_TYPE;
		return position_of(element, false, is_of_type, NULL, context) == 1 &&
			position_of(element, true, is_of_type, NULL, context) == 1;
	}
	case PSEUDO_ROOT:
		return is_root(element);
	case PSEUDO_EMPTY:
		return is_empty(element);
	case PSEUDO_SCOPE:
		return element == context->scope;
	case PSEUDO_CHECKED:
		return is_checked(element);
	case PSEUDO_DISABLED:
		return is_form_control(element) && has_attribute(element, "disabled");
	case PSEUDO_ENABLED:
		return is_form_control(element) && !has_attribute(element, "disabled");
	case PSEUDO_LINK:
		return (has_tag(element, "a") || has_tag(element, "area") || has_tag(element, "link")) &&
			has_attribute(element, "href");
	case PSEUDO_REQUIRED:
	case PSEUDO_OPTIONAL:
		if (!has_tag(element, "input") && !has_tag(element, "select") && !has_tag(element, "textarea")) {
			return false;
		}
		return has_attribute(element, "required") == (simple->pseudo == PSEUDO_REQUIRED);
	case PSEUDO_READ_ONLY:
		return !is_writable(element);
	case PSEUDO_READ_WRITE:
		return is_writable(element);
	case PSEUDO_ALWAYS:
		return true;
	case PSEUDO_NEVER:
		return false;
	}
	return false;
}

static bool matches_simple(const struct simple *simple, dom_node *element, const struct match_context *context)
{
	switch (simple->kind) {
	case SIMPLE_ID: {
		dom_string *id = attribute(element, known_name("id"));
		if (id == NULL) {
			return false;
		}
		bool is_equal = is_text_equal(dom_string_data(id), dom_string_byte_length(id),
			simple->value, simple->value_length, false);
		dom_string_unref(id);
		return is_equal;
	}
	case SIMPLE_CLASS: {
		bool has = false;
		return dom_element_has_class(element, simple->class_name, &has) == DOM_NO_ERR && has;
	}
	case SIMPLE_ATTRIBUTE: {
		dom_string *value = attribute(element, simple->name);
		if (value == NULL) {
			return false;
		}
		bool is_match = is_value_match(simple, dom_string_data(value), dom_string_byte_length(value));
		dom_string_unref(value);
		return is_match;
	}
	case SIMPLE_PSEUDO:
		return matches_pseudo(simple, element, context);
	}
	return false;
}

static bool matches_compound(const struct compound *compound, dom_node *element, const struct match_context *context)
{
	if (compound->is_never) {
		return false;
	}
	if (compound->tag != NULL && !has_name(element, compound->tag, compound->tag_length)) {
		return false;
	}
	for (size_t i = 0; i < compound->simple_count; i++) {
		if (!matches_simple(&compound->simples[i], element, context)) {
			return false;
		}
	}
	return true;
}

/* Whether other (an element) is related to element by combinator: its
 * parent, an ancestor, the element before it or one before it */
static bool is_related(dom_node *element, enum combinator combinator, dom_node *other)
{
	bool is_ancestor_wanted = combinator == COMBINATOR_DESCENDANT || combinator == COMBINATOR_CHILD;
	bool is_once = combinator == COMBINATOR_CHILD || combinator == COMBINATOR_NEXT;
	dom_node *at = is_ancestor_wanted ? parent_element(element) : sibling_element(element, false);
	while (at != NULL) {
		bool is_it = at == other;
		dom_node *next = is_once || is_it ? NULL : is_ancestor_wanted ? parent_element(at) : sibling_element(at, false);
		dom_node_unref(at);
		if (is_it) {
			if (next != NULL) {
				dom_node_unref(next);
			}
			return true;
		}
		at = next;
	}
	return false;
}

/* Whether element matches the compounds of complex up to index (that one
 * at element); anchor is the element of :has(), or NULL */
static bool matches_from(const struct complex *complex, size_t index, dom_node *element, dom_node *anchor,
		const struct match_context *context)
{
	const struct compound *compound = &complex->compounds[index];
	if (!matches_compound(compound, element, context)) {
		return false;
	}
	if (index == 0) {
		return complex->leading == COMBINATOR_NONE || is_related(element, complex->leading, anchor);
	}
	enum combinator combinator = compound->left;
	bool is_ancestor_wanted = combinator == COMBINATOR_DESCENDANT || combinator == COMBINATOR_CHILD;
	bool is_once = combinator == COMBINATOR_CHILD || combinator == COMBINATOR_NEXT;
	dom_node *at = is_ancestor_wanted ? parent_element(element) : sibling_element(element, false);
	while (at != NULL) {
		if (matches_from(complex, index - 1, at, anchor, context)) {
			dom_node_unref(at);
			return true;
		}
		dom_node *next = is_once ? NULL : is_ancestor_wanted ? parent_element(at) : sibling_element(at, false);
		dom_node_unref(at);
		at = next;
	}
	return false;
}

static bool matches_list(const struct selector_list *list, dom_node *element, const struct match_context *context)
{
	for (size_t i = 0; i < list->count; i++) {
		const struct complex *complex = &list->items[i];
		if (matches_from(complex, complex->count - 1, element, NULL, context)) {
			return true;
		}
	}
	return false;
}

/* :has(): whether an element below anchor, or after it, matches complex */
static bool has_relative(const struct complex *complex, dom_node *anchor, const struct match_context *context)
{
	bool is_below = complex->leading == COMBINATOR_DESCENDANT || complex->leading == COMBINATOR_CHILD;
	dom_node *root = NULL;
	dom_node *node = NULL;
	if (is_below) {
		root = dom_node_ref(anchor);
		node = next_in_tree(anchor, root, true);
	} else if (dom_node_get_parent_node(anchor, &root) != DOM_NO_ERR || root == NULL) {
		return false;
	} else {
		node = next_in_tree(anchor, root, false);
	}
	bool has = false;
	while (node != NULL && !has) {
		has = is_element(node) && matches_from(complex, complex->count - 1, node, anchor, context);
		dom_node *next = next_in_tree(node, root, true);
		dom_node_unref(node);
		node = next;
	}
	if (node != NULL) {
		dom_node_unref(node);
	}
	dom_node_unref(root);
	return has;
}

/* The selectors in argument 0, parsed into arena; throws a SyntaxError */
static struct selector_list *selectors_argument(duk_context *ctx, struct arena *arena)
{
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, 0, &length);
	struct selector_list *list = parse_selectors(arena, text, length);
	if (list == NULL) {
		bool is_memory = arena->has_failed;
		arena_free(arena);
		if (is_memory) {
			duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
		}
		duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "'%s' is not a valid selector", text);
	}
	return list;
}

static void context_for(struct match_context *context, dom_node *root)
{
	dom_node_type type = DOM_ELEMENT_NODE;
	context->scope = root;
	dom_node_get_node_type(root, &type);
	if (type == DOM_DOCUMENT_NODE) {
		dom_element *element = NULL;
		dom_document_get_document_element(root, &element);
		if (element != NULL) {
			/* the document holds its element */
			dom_node_unref(element);
		}
		context->scope = (dom_node *)element;
	}
}

/* The static NodeList's item(index): the array's element, or null */
static duk_ret_t static_node_list_item(duk_context *ctx)
{
	duk_uarridx_t index = duk_to_uint32(ctx, 0);
	duk_push_this(ctx);
	if (!duk_get_prop_index(ctx, -1, index)) {
		duk_pop(ctx);
		duk_push_null(ctx);
	}
	return 1;
}

/* The prototype of querySelectorAll's static NodeLists, which are arrays:
 * a NodeList whose length, items and iteration are the array's (item,
 * and the page's own Array methods); made once per global object */
static void push_static_node_list_prototype(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, STATIC_NODE_LIST_MAGIC);
	if (duk_is_object(ctx, -1)) {
		duk_remove(ctx, -2);
		return;
	}
	duk_pop(ctx);
	/* ... global */
	duk_push_object(ctx);
	duk_get_global_string(ctx, PROTO_MAGIC);
	duk_get_prop_string(ctx, -1, PROTO_NAME(NODELIST));
	duk_remove(ctx, -2);
	duk_set_prototype(ctx, -2);
	/* ... global prototype */
	duk_get_global_string(ctx, "Array");
	duk_get_prop_string(ctx, -1, "prototype");
	duk_remove(ctx, -2);
	/* ... global prototype Array.prototype */
	for (const char *name : {"forEach", "entries", "keys", "values"}) {
		duk_get_prop_string(ctx, -1, name);
		duk_put_prop_string(ctx, -3, name);
	}
	/* [Symbol.iterator]: values */
	duk_get_global_string(ctx, "Symbol");
	duk_get_prop_string(ctx, -1, "iterator");
	duk_remove(ctx, -2);
	duk_get_prop_string(ctx, -2, "values");
	duk_put_prop(ctx, -4);
	duk_pop(ctx);
	duk_push_c_function(ctx, static_node_list_item, 1);
	duk_put_prop_string(ctx, -2, "item");
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, STATIC_NODE_LIST_MAGIC);
	duk_remove(ctx, -2);
}

duk_ret_t dukky_selectors_query(duk_context *ctx, struct dom_node *root, bool is_all)
{
	struct arena arena = {};
	struct selector_list *list = selectors_argument(ctx, &arena);
	struct match_context context;
	context_for(&context, root);
	duk_uarridx_t count = 0;
	if (is_all) {
		duk_push_array(ctx);
	}
	dom_node *node = next_in_tree(root, root, true);
	while (node != NULL) {
		if (is_element(node) && matches_list(list, node, &context)) {
			if (!is_all) {
				break;
			}
			dukky_push_node(ctx, node);
			duk_put_prop_index(ctx, -2, count++);
		}
		dom_node *next = next_in_tree(node, root, true);
		dom_node_unref(node);
		node = next;
	}
	arena_free(&arena);
	if (is_all) {
		/* a static NodeList */
		push_static_node_list_prototype(ctx);
		duk_set_prototype(ctx, -2);
		return 1;
	}
	if (node == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	dukky_push_node(ctx, node);
	dom_node_unref(node);
	return 1;
}

duk_ret_t dukky_selectors_matches(duk_context *ctx, struct dom_node *element)
{
	struct arena arena = {};
	struct selector_list *list = selectors_argument(ctx, &arena);
	struct match_context context = {element};
	bool is_match = matches_list(list, element, &context);
	arena_free(&arena);
	duk_push_boolean(ctx, is_match);
	return 1;
}

duk_ret_t dukky_selectors_closest(duk_context *ctx, struct dom_node *element)
{
	struct arena arena = {};
	struct selector_list *list = selectors_argument(ctx, &arena);
	struct match_context context = {element};
	dom_node *at = dom_node_ref(element);
	while (at != NULL && !matches_list(list, at, &context)) {
		dom_node *parent = parent_element(at);
		dom_node_unref(at);
		at = parent;
	}
	arena_free(&arena);
	if (at == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	dukky_push_node(ctx, at);
	dom_node_unref(at);
	return 1;
}

/* getElementsByClassName: the class names of one argument string, kept for
 * the life of the browser (each string once), since libdom's collections
 * don't free their context */
struct class_names {
	struct class_names *next;
	lwc_string *text;
	size_t count;
	lwc_string *names[];
};

static struct class_names *class_names_known;

static struct class_names *class_names_of(const char *text, size_t length)
{
	lwc_string *interned = NULL;
	if (lwc_intern_string(text, length, &interned) != lwc_error_ok) {
		return NULL;
	}
	for (struct class_names *known = class_names_known; known != NULL; known = known->next) {
		if (known->text == interned) {
			lwc_string_unref(interned);
			return known;
		}
	}
	size_t count = 0;
	for (size_t at = 0; at < length;) {
		while (at < length && is_space(text[at])) {
			at++;
		}
		if (at < length) {
			count++;
		}
		while (at < length && !is_space(text[at])) {
			at++;
		}
	}
	struct class_names *names = static_cast<struct class_names *>(
		calloc(1, sizeof *names + count * sizeof *names->names));
	if (names == NULL) {
		lwc_string_unref(interned);
		return NULL;
	}
	names->text = interned;
	for (size_t at = 0; at < length;) {
		while (at < length && is_space(text[at])) {
			at++;
		}
		size_t start = at;
		while (at < length && !is_space(text[at])) {
			at++;
		}
		if (at > start && lwc_intern_string(text + start, at - start, &names->names[names->count]) == lwc_error_ok) {
			names->count++;
		}
	}
	names->next = class_names_known;
	class_names_known = names;
	return names;
}

static bool has_class_names(struct dom_node_internal *node, void *context)
{
	const struct class_names *names = static_cast<const struct class_names *>(context);
	if (names->count == 0) {
		return false;
	}
	for (size_t i = 0; i < names->count; i++) {
		bool has = false;
		if (dom_element_has_class((dom_element *)node, names->names[i], &has) != DOM_NO_ERR || !has) {
			return false;
		}
	}
	return true;
}

duk_ret_t dukky_selectors_by_class_name(duk_context *ctx, struct dom_node *root)
{
	duk_size_t length = 0;
	const char *text = duk_to_lstring(ctx, 0, &length);
	struct class_names *names = class_names_of(text, length);
	dom_document *document = NULL;
	dom_node_type type = DOM_ELEMENT_NODE;
	dom_node_get_node_type(root, &type);
	if (type == DOM_DOCUMENT_NODE) {
		document = (dom_document *)dom_node_ref(root);
	} else if (dom_node_get_owner_document(root, &document) != DOM_NO_ERR) {
		document = NULL;
	}
	if (names == NULL || document == NULL) {
		if (document != NULL) {
			dom_node_unref(document);
		}
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	struct dom_html_collection *collection = NULL;
	dom_exception err = _dom_html_collection_create((struct dom_html_document *)document,
		(struct dom_node_internal *)root, has_class_names, names, &collection);
	dom_node_unref(document);
	if (err != DOM_NO_ERR) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	dukky_push_generics(ctx, "makeListProxy");
	duk_push_pointer(ctx, collection);
	dukky_create_object(ctx, PROTO_NAME(HTMLCOLLECTION), 1);
	dom_html_collection_unref(collection);
	if (dukky_pcall(ctx, 1, false) != 0) {
		NSLOG(dukky, DEBUG, "Unable to construct the collection");
		return 0;
	}
	return 1;
}

/* ParentNode.children: the element children, a live HTMLCollection (the
 * same each time, kept on the node's object) */
static bool is_element_child(struct dom_node_internal *node, void *root)
{
	dom_node_type type = DOM_ELEMENT_NODE;
	dom_node *parent = NULL;
	if (dom_node_get_node_type((dom_node *)node, &type) != DOM_NO_ERR || type != DOM_ELEMENT_NODE ||
			dom_node_get_parent_node((dom_node *)node, &parent) != DOM_NO_ERR || parent == NULL) {
		return false;
	}
	dom_node_unref(parent);
	return parent == root;
}

#define CHILDREN_MAGIC MAGIC(PARENT_NODE_CHILDREN)
duk_ret_t dukky_push_children(duk_context *ctx, struct dom_node *root)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, CHILDREN_MAGIC);
	if (duk_is_object(ctx, -1)) {
		return 1;
	}
	duk_pop(ctx);
	dom_document *document = NULL;
	dom_node_type type = DOM_ELEMENT_NODE;
	dom_node_get_node_type(root, &type);
	if (type == DOM_DOCUMENT_NODE) {
		document = (dom_document *)dom_node_ref(root);
	} else if (dom_node_get_owner_document(root, &document) != DOM_NO_ERR) {
		document = NULL;
	}
	if (document == NULL) {
		return duk_error(ctx, DUK_ERR_ERROR, "the node has no document");
	}
	struct dom_html_collection *collection = NULL;
	dom_exception err = _dom_html_collection_create((struct dom_html_document *)document,
		(struct dom_node_internal *)root, is_element_child, root, &collection);
	dom_node_unref(document);
	if (err != DOM_NO_ERR) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	dukky_push_generics(ctx, "makeListProxy");
	duk_push_pointer(ctx, collection);
	dukky_create_object(ctx, PROTO_NAME(HTMLCOLLECTION), 1);
	dom_html_collection_unref(collection);
	if (dukky_pcall(ctx, 1, false) != 0) {
		NSLOG(dukky, DEBUG, "Unable to construct the collection");
		return 0;
	}
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, CHILDREN_MAGIC);
	return 1;
}
