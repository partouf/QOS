/* NetSurf on QOS: HTMLElement.dataset (HTML's DOMStringMap), for
 * HTMLElement.bnd and DOMStringMap.bnd (in ports/netsurf). Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh.
 *
 * A Proxy whose target is the element's DOMStringMap object and whose
 * traps (here, native) work on its data-* attributes, as the named
 * properties of a [LegacyOverrideBuiltIns] interface: data-foo-bar is the
 * property fooBar. Keys that aren't data attributes' (symbols, toString,
 * ...) go to the target through Reflect. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}

/* On an element's object: its DOMStringMap proxy ([SameObject]) */
#define DATASET_MAGIC MAGIC(DATASET)
/* On the global object: the traps, the same for every element */
#define DATASET_HANDLER_MAGIC MAGIC(DATASET_HANDLER)
/* On the traps' object: the realm's Reflect */
#define REFLECT_MAGIC MAGIC(DATASET_REFLECT)

namespace dataset {

/* Text being made, on the heap; freed with release() (no destructor:
 * Duktape's errors leave frames with longjmp) */
struct Text {
	char *data = nullptr;
	size_t length = 0;
	size_t capacity = 0;
	bool has_failed = false;

	void add(char c)
	{
		if (has_failed) {
			return;
		}
		if (length + 1 >= capacity) {
			size_t next = capacity != 0 ? capacity * 2 : 32;
			auto grown = static_cast<char *>(realloc(data, next));
			if (grown == nullptr) {
				has_failed = true;
				return;
			}
			data = grown;
			capacity = next;
		}
		data[length++] = c;
		data[length] = '\0';
	}

	void release()
	{
		free(data);
		data = nullptr;
		length = 0;
		capacity = 0;
	}
};

static bool is_upper(char c)
{
	return c >= 'A' && c <= 'Z';
}

static bool is_lower(char c)
{
	return c >= 'a' && c <= 'z';
}

/* The property of the attribute data-foo-bar: fooBar. False for attributes
 * that aren't data attributes, or have ASCII capitals */
static bool property_of(const char *attribute, size_t length, Text &property)
{
	if (length < 5 || strncmp(attribute, "data-", 5) != 0) {
		return false;
	}
	for (size_t i = 0; i < length; i++) {
		if (is_upper(attribute[i])) {
			return false;
		}
	}
	for (size_t i = 5; i < length; i++) {
		if (attribute[i] == '-' && i + 1 < length && is_lower(attribute[i + 1])) {
			property.add(static_cast<char>(attribute[i + 1] - 'a' + 'A'));
			i++;
		} else {
			property.add(attribute[i]);
		}
	}
	return true;
}

/* The attribute of the property fooBar: data-foo-bar. False when the name
 * has a '-' before an ASCII lower case letter (no property is like that) */
static bool attribute_of(const char *property, size_t length, Text &attribute)
{
	for (size_t i = 0; i + 1 < length; i++) {
		if (property[i] == '-' && is_lower(property[i + 1])) {
			return false;
		}
	}
	for (const char *prefix = "data-"; *prefix != '\0'; prefix++) {
		attribute.add(*prefix);
	}
	for (size_t i = 0; i < length; i++) {
		if (is_upper(property[i])) {
			attribute.add('-');
			attribute.add(static_cast<char>(property[i] - 'A' + 'a'));
		} else {
			attribute.add(property[i]);
		}
	}
	return true;
}

/* The element of the DOMStringMap at idx */
static dom_node *element_of(duk_context *ctx, duk_idx_t idx)
{
	duk_get_prop_string(ctx, idx, PRIVATE_MAGIC);
	auto priv = static_cast<dom_string_map_private_t *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	return priv != nullptr ? priv->element : nullptr;
}

/* The attribute's name of the key at idx (a string), as a dom_string; NULL
 * if the key is no data attribute's */
static dom_string *attribute_name(duk_context *ctx, duk_idx_t idx)
{
	duk_size_t length = 0;
	const char *key = duk_get_lstring(ctx, idx, &length);
	Text attribute;
	dom_string *name = nullptr;
	if (key != nullptr && attribute_of(key, length, attribute) && !attribute.has_failed) {
		if (dom_string_create(reinterpret_cast<const uint8_t *>(attribute.data), attribute.length, &name) !=
				DOM_NO_ERR) {
			name = nullptr;
		}
	}
	attribute.release();
	return name;
}

/* The value of the data attribute of the key at idx; NULL if there's none */
static dom_string *value_of(duk_context *ctx, dom_node *element, duk_idx_t idx)
{
	dom_string *value = nullptr;
	if (element == nullptr || !duk_is_string(ctx, idx)) {
		return nullptr;
	}
	dom_string *name = attribute_name(ctx, idx);
	if (name == nullptr) {
		return nullptr;
	}
	if (dom_element_get_attribute(element, name, &value) != DOM_NO_ERR) {
		value = nullptr;
	}
	dom_string_unref(name);
	return value;
}

/* Reflect.method(arguments 0..count-1) */
static duk_ret_t forward(duk_context *ctx, const char *method, duk_idx_t count)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, REFLECT_MAGIC);
	duk_get_prop_string(ctx, -1, method);
	duk_dup(ctx, -2);
	for (duk_idx_t i = 0; i < count; i++) {
		duk_dup(ctx, i);
	}
	duk_call_method(ctx, count);
	return 1;
}

/* Sets the data attribute of the key at key_idx to the value at value_idx;
 * a SyntaxError if the key can't be a data attribute's */
static void set_attribute(duk_context *ctx, dom_node *element, duk_idx_t key_idx, duk_idx_t value_idx)
{
	duk_size_t value_length = 0;
	const char *value_text = duk_to_lstring(ctx, value_idx, &value_length);
	dom_string *name = attribute_name(ctx, key_idx);
	dom_string *value = nullptr;
	if (name == nullptr) {
		duk_error(ctx, DUK_ERR_SYNTAX_ERROR, "SyntaxError: '%s' can't be a data attribute's name",
			duk_safe_to_string(ctx, key_idx));
	}
	if (dom_string_create(reinterpret_cast<const uint8_t *>(value_text), value_length, &value) != DOM_NO_ERR) {
		dom_string_unref(name);
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	dom_exception err = element != nullptr ? dom_element_set_attribute(element, name, value) : DOM_NO_ERR;
	dom_string_unref(name);
	dom_string_unref(value);
	if (err != DOM_NO_ERR) {
		duk_error(ctx, DUK_ERR_ERROR, "InvalidCharacterError: '%s' can't be an attribute's name",
			duk_safe_to_string(ctx, key_idx));
	}
}

/* -- The traps: target, key, ... ---------------------------------------- */

static duk_ret_t trap_get(duk_context *ctx)
{
	dom_string *value = value_of(ctx, element_of(ctx, 0), 1);
	if (value == nullptr) {
		return forward(ctx, "get", 3);
	}
	duk_push_lstring(ctx, dom_string_data(value), dom_string_byte_length(value));
	dom_string_unref(value);
	return 1;
}

static duk_ret_t trap_has(duk_context *ctx)
{
	dom_string *value = value_of(ctx, element_of(ctx, 0), 1);
	if (value == nullptr) {
		return forward(ctx, "has", 2);
	}
	dom_string_unref(value);
	duk_push_boolean(ctx, true);
	return 1;
}

static duk_ret_t trap_set(duk_context *ctx)
{
	if (!duk_is_string(ctx, 1)) {
		return forward(ctx, "set", 4);
	}
	set_attribute(ctx, element_of(ctx, 0), 1, 2);
	duk_push_boolean(ctx, true);
	return 1;
}

static duk_ret_t trap_delete(duk_context *ctx)
{
	dom_node *element = element_of(ctx, 0);
	dom_string *value = value_of(ctx, element, 1);
	if (value == nullptr) {
		return forward(ctx, "deleteProperty", 2);
	}
	dom_string_unref(value);
	dom_string *name = attribute_name(ctx, 1);
	if (name != nullptr) {
		dom_element_remove_attribute(element, name);
		dom_string_unref(name);
	}
	duk_push_boolean(ctx, true);
	return 1;
}

static duk_ret_t trap_get_own_property_descriptor(duk_context *ctx)
{
	dom_string *value = value_of(ctx, element_of(ctx, 0), 1);
	if (value == nullptr) {
		return forward(ctx, "getOwnPropertyDescriptor", 2);
	}
	duk_push_object(ctx);
	duk_push_lstring(ctx, dom_string_data(value), dom_string_byte_length(value));
	dom_string_unref(value);
	duk_put_prop_string(ctx, -2, "value");
	duk_push_boolean(ctx, true);
	duk_put_prop_string(ctx, -2, "writable");
	duk_push_boolean(ctx, true);
	duk_put_prop_string(ctx, -2, "enumerable");
	duk_push_boolean(ctx, true);
	duk_put_prop_string(ctx, -2, "configurable");
	return 1;
}

/* A string key defines through the named setter: with a value, not get/set */
static duk_ret_t trap_define_property(duk_context *ctx)
{
	if (!duk_is_string(ctx, 1)) {
		return forward(ctx, "defineProperty", 3);
	}
	duk_get_prop_string(ctx, 2, "get");
	duk_get_prop_string(ctx, 2, "set");
	bool is_accessor = !duk_is_undefined(ctx, -1) || !duk_is_undefined(ctx, -2);
	duk_pop_2(ctx);
	if (is_accessor) {
		duk_push_boolean(ctx, false);
		return 1;
	}
	duk_get_prop_string(ctx, 2, "value");
	set_attribute(ctx, element_of(ctx, 0), 1, -1);
	duk_pop(ctx);
	duk_push_boolean(ctx, true);
	return 1;
}

/* The data attributes' properties, in the attributes' order, then the
 * target's own keys */
static duk_ret_t trap_own_keys(duk_context *ctx)
{
	dom_node *element = element_of(ctx, 0);
	dom_namednodemap *attributes = nullptr;
	uint32_t count = 0;
	duk_uarridx_t at = 0;
	forward(ctx, "ownKeys", 1);
	duk_push_array(ctx);
	if (element != nullptr && dom_node_get_attributes(element, &attributes) == DOM_NO_ERR && attributes != nullptr) {
		dom_namednodemap_get_length(attributes, &count);
		for (uint32_t i = 0; i < count; i++) {
			dom_node *attribute = nullptr;
			dom_string *name = nullptr;
			Text property;
			if (dom_namednodemap_item(attributes, i, &attribute) != DOM_NO_ERR || attribute == nullptr) {
				continue;
			}
			if (dom_attr_get_name(reinterpret_cast<dom_attr *>(attribute), &name) == DOM_NO_ERR && name != nullptr) {
				if (property_of(dom_string_data(name), dom_string_byte_length(name), property) &&
						!property.has_failed) {
					duk_push_lstring(ctx, property.data != nullptr ? property.data : "", property.length);
					duk_put_prop_index(ctx, -2, at++);
				}
				dom_string_unref(name);
			}
			property.release();
			dom_node_unref(attribute);
		}
		dom_namednodemap_unref(attributes);
	}
	/* ... target's keys, names */
	duk_size_t own = duk_get_length(ctx, -2);
	for (duk_size_t i = 0; i < own; i++) {
		duk_get_prop_index(ctx, -2, static_cast<duk_uarridx_t>(i));
		duk_put_prop_index(ctx, -2, at++);
	}
	return 1;
}

/* The traps, made once per global object */
static void push_handler(duk_context *ctx)
{
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, DATASET_HANDLER_MAGIC);
	if (duk_is_object(ctx, -1)) {
		duk_remove(ctx, -2);
		return;
	}
	duk_pop(ctx);
	duk_push_object(ctx);
	static const struct {
		const char *name;
		duk_c_function function;
		duk_idx_t count;
	} traps[] = {
		{"get", trap_get, 3},
		{"has", trap_has, 2},
		{"set", trap_set, 4},
		{"deleteProperty", trap_delete, 2},
		{"getOwnPropertyDescriptor", trap_get_own_property_descriptor, 2},
		{"defineProperty", trap_define_property, 3},
		{"ownKeys", trap_own_keys, 1},
	};
	for (const auto &trap : traps) {
		duk_push_c_function(ctx, trap.function, trap.count);
		duk_put_prop_string(ctx, -2, trap.name);
	}
	duk_get_global_string(ctx, "Reflect");
	duk_put_prop_string(ctx, -2, REFLECT_MAGIC);
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, DATASET_HANDLER_MAGIC);
	duk_remove(ctx, -2);
}

}

/* The dataset of the element (this): the same object each time */
duk_ret_t dukky_dataset_push(duk_context *ctx, struct dom_node *element)
{
	duk_push_this(ctx);
	duk_get_prop_string(ctx, -1, DATASET_MAGIC);
	if (duk_is_object(ctx, -1)) {
		duk_remove(ctx, -2);
		return 1;
	}
	duk_pop(ctx);
	duk_push_pointer(ctx, element);
	if (dukky_create_object(ctx, PROTO_NAME(DOMSTRINGMAP), 1) != DUK_EXEC_SUCCESS) {
		return duk_error(ctx, DUK_ERR_ERROR, "the dataset couldn't be made");
	}
	dataset::push_handler(ctx);
	duk_push_proxy(ctx, 0);
	duk_dup(ctx, -1);
	duk_put_prop_string(ctx, -3, DATASET_MAGIC);
	duk_remove(ctx, -2);
	return 1;
}
