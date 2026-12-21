/* NetSurf's JavaScript on QuickJS: the part of Duktape's API (2.x) that
 * NetSurf's dukky.c, its bindings and nsgenbind's generated code use, so
 * that they build unchanged. The implementation, duk_quickjs.cpp (C++), keeps
 * Duktape's value stack per thread on top of QuickJS's values. Replaces
 * content/handlers/javascript/duktape/duktape.h (ports/netsurf.sh). */
#ifndef DUKTAPE_H_INCLUDED
#define DUKTAPE_H_INCLUDED

/* what Duktape's own header brings, which its users count on */
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct duk_hthread duk_context;

typedef int duk_idx_t;
typedef int duk_ret_t;
typedef int duk_bool_t;
typedef int duk_int_t;
typedef unsigned int duk_uint_t;
typedef int32_t duk_int32_t;
typedef uint32_t duk_uint32_t;
typedef double duk_double_t;
typedef size_t duk_size_t;
typedef uint32_t duk_uarridx_t;
typedef int duk_errcode_t;

typedef duk_ret_t (*duk_c_function)(duk_context *ctx);
typedef duk_ret_t (*duk_safe_call_function)(duk_context *ctx, void *udata);
typedef void *(*duk_alloc_function)(void *udata, duk_size_t size);
typedef void *(*duk_realloc_function)(void *udata, void *ptr, duk_size_t size);
typedef void (*duk_free_function)(void *udata, void *ptr);
typedef void (*duk_fatal_function)(void *udata, const char *msg);

typedef struct duk_memory_functions {
	duk_alloc_function alloc_func;
	duk_realloc_function realloc_func;
	duk_free_function free_func;
	void *udata;
} duk_memory_functions;

#define DUK_VARARGS ((duk_int_t) (-1))

#define DUK_ERR_NONE 0
#define DUK_ERR_ERROR 1
#define DUK_ERR_EVAL_ERROR 2
#define DUK_ERR_RANGE_ERROR 3
#define DUK_ERR_REFERENCE_ERROR 4
#define DUK_ERR_SYNTAX_ERROR 5
#define DUK_ERR_TYPE_ERROR 6
#define DUK_ERR_URI_ERROR 7

#define DUK_RET_ERROR (-DUK_ERR_ERROR)
#define DUK_RET_EVAL_ERROR (-DUK_ERR_EVAL_ERROR)
#define DUK_RET_RANGE_ERROR (-DUK_ERR_RANGE_ERROR)
#define DUK_RET_REFERENCE_ERROR (-DUK_ERR_REFERENCE_ERROR)
#define DUK_RET_SYNTAX_ERROR (-DUK_ERR_SYNTAX_ERROR)
#define DUK_RET_TYPE_ERROR (-DUK_ERR_TYPE_ERROR)
#define DUK_RET_URI_ERROR (-DUK_ERR_URI_ERROR)

#define DUK_EXEC_SUCCESS 0
#define DUK_EXEC_ERROR 1

#define DUK_TYPE_NONE 0
#define DUK_TYPE_UNDEFINED 1
#define DUK_TYPE_NULL 2
#define DUK_TYPE_BOOLEAN 3
#define DUK_TYPE_NUMBER 4
#define DUK_TYPE_STRING 5
#define DUK_TYPE_OBJECT 6
#define DUK_TYPE_BUFFER 7
#define DUK_TYPE_POINTER 8
#define DUK_TYPE_LIGHTFUNC 9

/* duk_pcompile*: what the source is */
#define DUK_COMPILE_EVAL (1U << 3)
#define DUK_COMPILE_FUNCTION (1U << 4)
#define DUK_COMPILE_STRICT (1U << 5)

#define DUK_GC_COMPACT (1U << 0)

#define DUK_BUFOBJ_UINT8ARRAY 3
#define DUK_BUFOBJ_UINT8CLAMPEDARRAY 4

#define DUK_DEFPROP_WRITABLE (1U << 0)
#define DUK_DEFPROP_ENUMERABLE (1U << 1)
#define DUK_DEFPROP_CONFIGURABLE (1U << 2)
#define DUK_DEFPROP_HAVE_WRITABLE (1U << 3)
#define DUK_DEFPROP_HAVE_ENUMERABLE (1U << 4)
#define DUK_DEFPROP_HAVE_CONFIGURABLE (1U << 5)
#define DUK_DEFPROP_HAVE_VALUE (1U << 6)
#define DUK_DEFPROP_HAVE_GETTER (1U << 7)
#define DUK_DEFPROP_HAVE_SETTER (1U << 8)
#define DUK_DEFPROP_FORCE (1U << 9)

/* NetSurf's check whether a script ran too long (dukky.c): asked while
 * scripts run, true ends the script */
extern duk_bool_t dukky_check_timeout(void *udata);

/* NetSurf's report of an exception nothing caught (dukky.c), the error on
 * top of the stack: one thrown in a promise's job, or a promise rejected
 * with no handler when the top-level call ends */
extern void dukky_report_uncaught(duk_context *ctx);

/* Heaps and threads */
duk_context *duk_create_heap(duk_alloc_function alloc_func, duk_realloc_function realloc_func,
	duk_free_function free_func, void *heap_udata, duk_fatal_function fatal_handler);
void duk_destroy_heap(duk_context *ctx);
void duk_get_memory_functions(duk_context *ctx, duk_memory_functions *out_funcs);
void duk_gc(duk_context *ctx, duk_uint_t flags);
duk_idx_t duk_push_thread(duk_context *ctx);
duk_context *duk_require_context(duk_context *ctx, duk_idx_t idx);
void duk_set_global_object(duk_context *ctx);

/* The value stack */
duk_idx_t duk_get_top(duk_context *ctx);
void duk_set_top(duk_context *ctx, duk_idx_t idx);
duk_idx_t duk_normalize_index(duk_context *ctx, duk_idx_t idx);
void duk_pop(duk_context *ctx);
void duk_pop_2(duk_context *ctx);
void duk_pop_3(duk_context *ctx);
void duk_pop_n(duk_context *ctx, duk_idx_t count);
void duk_dup(duk_context *ctx, duk_idx_t from_idx);
void duk_dup_top(duk_context *ctx);
void duk_insert(duk_context *ctx, duk_idx_t to_idx);
void duk_replace(duk_context *ctx, duk_idx_t to_idx);
void duk_remove(duk_context *ctx, duk_idx_t idx);

/* Pushing */
void duk_push_undefined(duk_context *ctx);
void duk_push_null(duk_context *ctx);
void duk_push_boolean(duk_context *ctx, duk_bool_t val);
void duk_push_bool(duk_context *ctx, duk_bool_t val);
void duk_push_int(duk_context *ctx, duk_int_t val);
void duk_push_uint(duk_context *ctx, duk_uint_t val);
void duk_push_number(duk_context *ctx, duk_double_t val);
const char *duk_push_string(duk_context *ctx, const char *str);
const char *duk_push_lstring(duk_context *ctx, const char *str, duk_size_t len);
const char *duk_push_sprintf(duk_context *ctx, const char *fmt, ...);
void duk_push_pointer(duk_context *ctx, void *p);
duk_idx_t duk_push_object(duk_context *ctx);
duk_idx_t duk_push_array(duk_context *ctx);
duk_idx_t duk_push_c_function(duk_context *ctx, duk_c_function func, duk_idx_t nargs);
void duk_push_this(duk_context *ctx);
void duk_push_global_object(duk_context *ctx);
void *duk_push_buffer(duk_context *ctx, duk_size_t size, duk_bool_t dynamic);
void duk_push_buffer_object(duk_context *ctx, duk_idx_t idx_buffer, duk_size_t byte_offset,
	duk_size_t byte_length, duk_uint_t flags);
duk_idx_t duk_push_error_object(duk_context *ctx, duk_errcode_t err_code, const char *fmt, ...);
void duk_push_context_dump(duk_context *ctx);

/* Types and values */
duk_int_t duk_get_type(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_check_type(duk_context *ctx, duk_idx_t idx, duk_int_t type);
duk_bool_t duk_is_undefined(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_null(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_boolean(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_number(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_string(duk_context *ctx, duk_idx_t idx);
const char *duk_get_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len);
duk_bool_t duk_is_object(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_function(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_constructor_call(duk_context *ctx);
duk_bool_t duk_instanceof(duk_context *ctx, duk_idx_t idx1, duk_idx_t idx2);
/* QOS (not Duktape's): [...] -> [... promise resolve reject] */
duk_idx_t duk_push_promise(duk_context *ctx);
void *duk_get_buffer_data(duk_context *ctx, duk_idx_t idx, duk_size_t *out_size);
void duk_json_decode(duk_context *ctx, duk_idx_t idx);
/* [... target handler] -> [... proxy] (Duktape 2's; flags: 0) */
duk_idx_t duk_push_proxy(duk_context *ctx, duk_uint_t proxy_flags);
duk_bool_t duk_is_array(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_get_boolean(duk_context *ctx, duk_idx_t idx);
duk_int_t duk_get_int(duk_context *ctx, duk_idx_t idx);
duk_uint_t duk_get_uint(duk_context *ctx, duk_idx_t idx);
const char *duk_get_string(duk_context *ctx, duk_idx_t idx);
void *duk_get_pointer(duk_context *ctx, duk_idx_t idx);
void *duk_get_heapptr(duk_context *ctx, duk_idx_t idx);	/* an object's identity (logs) */
duk_size_t duk_get_length(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_require_boolean(duk_context *ctx, duk_idx_t idx);
duk_int_t duk_require_int(duk_context *ctx, duk_idx_t idx);
duk_double_t duk_require_number(duk_context *ctx, duk_idx_t idx);
const char *duk_require_string(duk_context *ctx, duk_idx_t idx);
const char *duk_require_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len);
duk_bool_t duk_opt_boolean(duk_context *ctx, duk_idx_t idx, duk_bool_t def_value);
duk_bool_t duk_to_boolean(duk_context *ctx, duk_idx_t idx);
duk_double_t duk_to_number(duk_context *ctx, duk_idx_t idx);
duk_int_t duk_to_int(duk_context *ctx, duk_idx_t idx);
duk_uint_t duk_to_uint(duk_context *ctx, duk_idx_t idx);
duk_uint32_t duk_to_uint32(duk_context *ctx, duk_idx_t idx);
const char *duk_to_string(duk_context *ctx, duk_idx_t idx);
const char *duk_to_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len);
const char *duk_safe_to_string(duk_context *ctx, duk_idx_t idx);
const char *duk_safe_to_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len);
const char *duk_safe_to_stacktrace(duk_context *ctx, duk_idx_t idx);
void duk_concat(duk_context *ctx, duk_idx_t count);
duk_bool_t duk_strict_equals(duk_context *ctx, duk_idx_t idx1, duk_idx_t idx2);

/* Properties */
duk_bool_t duk_get_prop(duk_context *ctx, duk_idx_t obj_idx);
duk_bool_t duk_get_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key);
duk_bool_t duk_get_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx);
duk_bool_t duk_put_prop(duk_context *ctx, duk_idx_t obj_idx);
duk_bool_t duk_put_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key);
duk_bool_t duk_put_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx);
duk_bool_t duk_del_prop(duk_context *ctx, duk_idx_t obj_idx);
duk_bool_t duk_del_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key);
duk_bool_t duk_del_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx);
duk_bool_t duk_has_prop(duk_context *ctx, duk_idx_t obj_idx);
void duk_def_prop(duk_context *ctx, duk_idx_t obj_idx, duk_uint_t flags);
duk_bool_t duk_get_global_string(duk_context *ctx, const char *key);
duk_bool_t duk_put_global_string(duk_context *ctx, const char *key);
void duk_get_prototype(duk_context *ctx, duk_idx_t idx);
void duk_set_prototype(duk_context *ctx, duk_idx_t idx);
void duk_set_finalizer(duk_context *ctx, duk_idx_t idx);

/* Calls, compiling, errors */
void duk_call(duk_context *ctx, duk_idx_t nargs);
void duk_call_method(duk_context *ctx, duk_idx_t nargs);
void duk_new(duk_context *ctx, duk_idx_t nargs);
duk_int_t duk_pcall(duk_context *ctx, duk_idx_t nargs);
duk_int_t duk_pcall_method(duk_context *ctx, duk_idx_t nargs);
duk_int_t duk_safe_call(duk_context *ctx, duk_safe_call_function func, void *udata, duk_idx_t nargs,
	duk_idx_t nrets);
duk_int_t duk_pcompile(duk_context *ctx, duk_uint_t flags);
duk_int_t duk_pcompile_lstring_filename(duk_context *ctx, duk_uint_t flags, const char *src, duk_size_t len);
/* (They don't return: a duk_ret_t as Duktape's, for "return duk_error(...)";
 * err_code may also be a DUK_RET_* code) */
__attribute__((noreturn, format(printf, 3, 4)))
duk_ret_t duk_error(duk_context *ctx, duk_errcode_t err_code, const char *fmt, ...);
__attribute__((noreturn, format(printf, 2, 3)))
duk_ret_t duk_generic_error(duk_context *ctx, const char *fmt, ...);
__attribute__((noreturn)) duk_ret_t duk_throw(duk_context *ctx);

#ifdef __cplusplus
}
#endif

#endif
