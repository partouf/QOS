/* NetSurf's JavaScript on QuickJS: Duktape's API (duktape.h) on top of
 * QuickJS. Replaces content/handlers/javascript/duktape/duktape.c as duktape.cpp
 * (ports/netsurf.sh).
 *
 * How Duktape's model maps onto QuickJS:
 *  - a heap is a JSRuntime, a thread a JSContext of it; each thread keeps a
 *    value stack of JSValues as Duktape's, a frame per C function call
 *    (index 0 its first argument, negative indices from the top);
 *  - C functions are QuickJS closures calling them through call_c (their
 *    arguments become a new frame, duk_push_this gives their this);
 *  - duk_error leaves the C function with longjmp to the catch point of the
 *    call into it (call_c, the protected calls), which turns it into a
 *    QuickJS exception; a QuickJS exception inside an API call does the same;
 *  - hidden keys (Duktape strings starting with 0xFF) are QuickJS private
 *    symbols, pointers objects of a class of their own (a pointer as a key is
 *    its address as text, as in Duktape);
 *  - objects made with duk_push_object are of a class whose QuickJS finalizer
 *    keeps their Duktape finalizer and the pointers in their hidden keys
 *    (QuickJS frees an object's properties before its finalizer runs): the
 *    finalizer is called later, at the next top-level call or duk_gc, with an
 *    object carrying those hidden keys again;
 *  - duk_set_global_object makes the object the context's global object
 *    (JS_SetGlobalObject, ports/quickjs/qos.patch), with what the context's
 *    own global object had and it lacks (the built-ins: Map, Promise, ...);
 *  - pending jobs (promises) run after each top-level call.
 * Strings handed out to C (duk_get_string, duk_to_string, ...) live until
 * the top-level call after next (Duktape: while the value is reachable). */
#include "duktape.h"

#include <inttypes.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

#define HIDDEN_PREFIX 0xFF

/* Where duk_error and exceptions go: the innermost call into C code or
 * protected call */
struct catchpoint {
	jmp_buf jump;
	struct catchpoint *outer;
};

struct duk_heap;

struct duk_hthread {
	JSContext *js;
	struct duk_heap *heap;
	JSValue *values;
	duk_idx_t size;
	duk_idx_t top;
	duk_idx_t bottom;	/* of the current frame */
	JSValue this_value;	/* of the current C call */
	bool is_constructing;	/* the current C call is new's */
	JSValue global;		/* duk_push_global_object's */
	struct catchpoint *catchpoint;
	bool is_dead;		/* its thread object is gone: freed at the next safe point */
	struct duk_hthread *next;
};

/* A hidden key and the pointer it held, kept for the object's finalizer */
struct hidden_pointer {
	JSAtom key;
	void *pointer;
};

/* What an object of the object class keeps beside its properties */
struct object_extra {
	duk_c_function finalizer;
	struct hidden_pointer *hidden;
	int hidden_count;
};

/* A finalizer to run, of an object that is gone */
struct pending_finalizer {
	duk_c_function finalizer;
	struct hidden_pointer *hidden;
	int hidden_count;
	struct pending_finalizer *next;
};

/* A hidden key's private symbol */
struct hidden_key {
	char *name;
	size_t length;
	JSValue symbol;
	JSAtom atom;
	struct hidden_key *next;
};

/* A C string handed out to C code, freed two top-level calls later */
/* (freed through the runtime: the context it came from may be gone by then,
   a thread's or, in duk_destroy_heap, all of them) */
struct handed_string {
	const char *text;
	struct handed_string *next;
};

struct duk_heap {
	JSRuntime *runtime;
	struct duk_hthread *main;
	struct duk_hthread *threads;	/* the others */
	duk_memory_functions memory;
	duk_fatal_function fatal;
	struct pending_finalizer *pending;
	struct hidden_key *hidden_keys;
	struct handed_string *strings[2];	/* this top-level call's, the one before's */
	int depth;			/* calls in progress */
	struct rejection *rejections;	/* not handled yet */
	struct duk_hthread *running;	/* whose call into JavaScript runs */
};

/* A promise rejected with no handler: reported when the top-level call ends
 * if it still has none then */
struct rejection {
	struct rejection *next;
	JSContext *js;
	JSValue promise;
	JSValue reason;
};

/* A C function's closure data */
struct c_function {
	duk_c_function function;
	duk_idx_t nargs;
	void *self;	/* the function object (its identity only) */
};

static JSClassID object_class;
static JSClassID pointer_class;
static JSClassID thread_class;

/* -- Small helpers ---------------------------------------------------- */

static struct duk_heap *heap_of_runtime(JSRuntime *runtime)
{
	return static_cast<struct duk_heap *>(JS_GetRuntimeOpaque(runtime));
}

static void fatal(struct duk_hthread *thread, const char *message)
{
	if (thread->heap->fatal != NULL) {
		thread->heap->fatal(thread->heap->memory.udata, message);
	}
	fprintf(stderr, "duktape on quickjs: fatal: %s\n", message);
	abort();
}

/* The stack index of idx in the current frame, -1 if there is none */
static duk_idx_t slot_of(struct duk_hthread *thread, duk_idx_t idx)
{
	duk_idx_t slot = idx < 0 ? thread->top + idx : thread->bottom + idx;
	return slot >= thread->bottom && slot < thread->top ? slot : -1;
}

static JSValueConst value_at(struct duk_hthread *thread, duk_idx_t idx)
{
	duk_idx_t slot = slot_of(thread, idx);
	return slot < 0 ? JS_UNDEFINED : thread->values[slot];
}

static duk_idx_t require_slot(struct duk_hthread *thread, duk_idx_t idx)
{
	duk_idx_t slot = slot_of(thread, idx);
	if (slot < 0) {
		duk_error(thread, DUK_ERR_RANGE_ERROR, "invalid stack index %d", idx);
	}
	return slot;
}

/* Takes value over */
static void push(struct duk_hthread *thread, JSValue value)
{
	if (thread->top == thread->size) {
		duk_idx_t size = thread->size == 0 ? 64 : thread->size * 2;
		JSValue *values = static_cast<JSValue *>(realloc(thread->values, (size_t)size * sizeof(*values)));
		if (values == NULL) {
			JS_FreeValue(thread->js, value);
			fatal(thread, "out of memory for the value stack");
		}
		thread->values = values;
		thread->size = size;
	}
	thread->values[thread->top++] = value;
}

static void pop_to(struct duk_hthread *thread, duk_idx_t slot)
{
	while (thread->top > slot) {
		JS_FreeValue(thread->js, thread->values[--thread->top]);
	}
}

/* Leaves the current C call or protected call with the pending exception */
__attribute__((noreturn)) static void throw_pending(struct duk_hthread *thread)
{
	if (thread->catchpoint == NULL) {
		fatal(thread, "error outside a protected call");
	}
	longjmp(thread->catchpoint->jump, 1);
}

/* value, or a throw if it is the exception */
static JSValue checked(struct duk_hthread *thread, JSValue value)
{
	if (JS_IsException(value)) {
		throw_pending(thread);
	}
	return value;
}

static int checked_int(struct duk_hthread *thread, int result)
{
	if (result < 0) {
		throw_pending(thread);
	}
	return result;
}

/* A C string of a JS string, handed out until two top-level calls later */
static const char *hand_out(struct duk_hthread *thread, JSValueConst string, duk_size_t *length)
{
	size_t got = 0;
	const char *text = JS_ToCStringLen(thread->js, &got, string);
	struct handed_string *handed;
	if (text == NULL) {
		throw_pending(thread);
	}
	handed = static_cast<struct handed_string *>(malloc(sizeof(*handed)));
	if (handed == NULL) {
		JS_FreeCString(thread->js, text);
		fatal(thread, "out of memory");
	}
	handed->text = text;
	handed->next = thread->heap->strings[0];
	thread->heap->strings[0] = handed;
	if (length != NULL) {
		*length = got;
	}
	return text;
}

static void free_strings(JSRuntime *runtime, struct handed_string *strings)
{
	while (strings != NULL) {
		struct handed_string *next = strings->next;
		JS_FreeCStringRT(runtime, strings->text);
		free(strings);
		strings = next;
	}
}

/* -- Hidden keys and pointers ------------------------------------------ */

static bool is_hidden(const char *key, size_t length)
{
	return length > 0 && (unsigned char)key[0] == HIDDEN_PREFIX;
}

static struct hidden_key *hidden_key(struct duk_hthread *thread, const char *name, size_t length)
{
	struct hidden_key *key;
	for (key = thread->heap->hidden_keys; key != NULL; key = key->next) {
		if (key->length == length && memcmp(key->name, name, length) == 0) {
			return key;
		}
	}
	key = static_cast<struct hidden_key *>(calloc(1, sizeof(*key)));
	if (key == NULL || (key->name = static_cast<char *>(malloc(length + 1))) == NULL) {
		fatal(thread, "out of memory");
	}
	memcpy(key->name, name, length);
	key->name[length] = '\0';
	key->length = length;
	key->symbol = JS_NewPrivateSymbol(thread->js, key->name + 1);
	key->atom = JS_ValueToAtom(thread->js, key->symbol);
	key->next = thread->heap->hidden_keys;
	thread->heap->hidden_keys = key;
	return key;
}

static JSValue new_pointer(struct duk_hthread *thread, void *pointer)
{
	JSValue object = checked(thread, JS_NewObjectClass(thread->js, pointer_class));
	JS_SetOpaque(object, pointer);
	return object;
}

static bool is_pointer(JSValueConst value)
{
	return JS_GetClassID(value) == pointer_class;
}

static void *pointer_of(JSValueConst value)
{
	return is_pointer(value) ? JS_GetOpaque(value, pointer_class) : NULL;
}

/* The key a value names: a pointer by its address as text (Duktape's) */
static JSAtom atom_of(struct duk_hthread *thread, JSValueConst key)
{
	JSAtom atom;
	if (is_pointer(key)) {
		char text[32];
		snprintf(text, sizeof(text), "%p", pointer_of(key));
		atom = JS_NewAtom(thread->js, text);
	} else {
		atom = JS_ValueToAtom(thread->js, key);
	}
	if (atom == JS_ATOM_NULL) {
		throw_pending(thread);
	}
	return atom;
}

/* The atom of a C string key (hidden or not); hidden ones aren't freed */
static JSAtom atom_of_string(struct duk_hthread *thread, const char *key, bool *is_owned)
{
	size_t length = strlen(key);
	if (is_hidden(key, length)) {
		*is_owned = false;
		return hidden_key(thread, key, length)->atom;
	}
	*is_owned = true;
	return JS_NewAtomLen(thread->js, key, length);
}

/* A hidden key's pointer, kept for the object's finalizer */
static void note_hidden_pointer(struct duk_hthread *thread, JSValueConst object, JSAtom key,
	JSValueConst value)
{
	struct object_extra *extra;
	int i;
	if (JS_GetClassID(object) != object_class || !is_pointer(value)) {
		return;
	}
	extra = static_cast<struct object_extra *>(JS_GetOpaque(object, object_class));
	if (extra == NULL) {
		extra = static_cast<struct object_extra *>(calloc(1, sizeof(*extra)));
		if (extra == NULL) {
			fatal(thread, "out of memory");
		}
		JS_SetOpaque(object, extra);
	}
	for (i = 0; i < extra->hidden_count; i++) {
		if (extra->hidden[i].key == key) {
			extra->hidden[i].pointer = pointer_of(value);
			return;
		}
	}
	struct hidden_pointer *grown = static_cast<struct hidden_pointer *>(
		realloc(extra->hidden, (size_t)(extra->hidden_count + 1) * sizeof(*grown)));
	if (grown == NULL) {
		fatal(thread, "out of memory");
	}
	extra->hidden = grown;
	extra->hidden[extra->hidden_count].key = key;
	extra->hidden[extra->hidden_count].pointer = pointer_of(value);
	extra->hidden_count++;
}

static bool is_hidden_atom(struct duk_heap *heap, JSAtom atom)
{
	struct hidden_key *key;
	for (key = heap->hidden_keys; key != NULL; key = key->next) {
		if (key->atom == atom) {
			return true;
		}
	}
	return false;
}

/* -- Classes ----------------------------------------------------------- */

static void object_finalizer(JSRuntime *runtime, JSValueConst object)
{
	struct object_extra *extra = static_cast<struct object_extra *>(JS_GetOpaque(object, object_class));
	struct duk_heap *heap = heap_of_runtime(runtime);
	if (extra == NULL) {
		return;
	}
	if (extra->finalizer != NULL && heap != NULL) {
		struct pending_finalizer *pending = static_cast<struct pending_finalizer *>(malloc(sizeof(*pending)));
		if (pending != NULL) {
			pending->finalizer = extra->finalizer;
			pending->hidden = extra->hidden;
			pending->hidden_count = extra->hidden_count;
			pending->next = heap->pending;
			heap->pending = pending;
			free(extra);
			return;
		}
	}
	free(extra->hidden);
	free(extra);
}

static void thread_finalizer(JSRuntime *runtime, JSValueConst object)
{
	struct duk_hthread *thread = static_cast<struct duk_hthread *>(JS_GetOpaque(object, thread_class));
	(void)runtime;
	if (thread != NULL) {
		thread->is_dead = true;
	}
}

static void register_classes(JSRuntime *runtime)
{
	static const JSClassDef object_def = {.class_name = "Object", .finalizer = object_finalizer, .gc_mark = nullptr, .call = nullptr, .exotic = nullptr};
	static const JSClassDef pointer_def = {.class_name = "Pointer", .finalizer = nullptr, .gc_mark = nullptr, .call = nullptr, .exotic = nullptr};
	static const JSClassDef thread_def = {.class_name = "Thread", .finalizer = thread_finalizer, .gc_mark = nullptr, .call = nullptr, .exotic = nullptr};
	if (object_class == 0) {
		JS_NewClassID(runtime, &object_class);
		JS_NewClassID(runtime, &pointer_class);
		JS_NewClassID(runtime, &thread_class);
	}
	JS_NewClass(runtime, object_class, &object_def);
	JS_NewClass(runtime, pointer_class, &pointer_def);
	JS_NewClass(runtime, thread_class, &thread_def);
}

/* Objects of the object class get Object.prototype as plain objects do */
static void set_class_prototypes(JSContext *js)
{
	JSValue global = JS_GetGlobalObject(js);
	JSValue object = JS_GetPropertyStr(js, global, "Object");
	JSValue prototype = JS_GetPropertyStr(js, object, "prototype");
	JS_SetClassProto(js, object_class, prototype);	/* takes it over */
	JS_FreeValue(js, object);
	JS_FreeValue(js, global);
}

/* -- Calling C functions ------------------------------------------------ */

static JSValue throw_code(JSContext *js, duk_errcode_t code, const char *message)
{
	switch (code < 0 ? -code : code) {
	case DUK_ERR_EVAL_ERROR: return JS_ThrowSyntaxError(js, "%s", message);
	case DUK_ERR_RANGE_ERROR: return JS_ThrowRangeError(js, "%s", message);
	case DUK_ERR_REFERENCE_ERROR: return JS_ThrowReferenceError(js, "%s", message);
	case DUK_ERR_SYNTAX_ERROR: return JS_ThrowSyntaxError(js, "%s", message);
	case DUK_ERR_TYPE_ERROR: return JS_ThrowTypeError(js, "%s", message);
	case DUK_ERR_URI_ERROR: return JS_ThrowSyntaxError(js, "%s", message);
	default: return JS_ThrowPlainError(js, "%s", message);
	}
}

/* Runs a C function (or a safe call's) with a catch point: false if it
 * left through duk_error or an exception (pending then) */
static bool run_caught(struct duk_hthread *thread, duk_c_function function, duk_safe_call_function safe,
	void *udata, duk_ret_t *returned)
{
	struct catchpoint catchpoint;
	catchpoint.outer = thread->catchpoint;
	thread->catchpoint = &catchpoint;
	if (setjmp(catchpoint.jump) != 0) {
		thread->catchpoint = catchpoint.outer;
		return false;
	}
	*returned = function != NULL ? function(thread) : safe(thread, udata);
	thread->catchpoint = catchpoint.outer;
	return true;
}

/* Calls function with the arguments as a new frame and this */
static JSValue call_c(struct duk_hthread *thread, duk_c_function function, duk_idx_t nargs,
	JSValueConst this_value, int argc, JSValueConst *argv)
{
	duk_idx_t old_bottom = thread->bottom;
	duk_idx_t frame = thread->top;
	JSValue old_this = thread->this_value;
	JSValue result;
	duk_ret_t returned = 0;
	int count = nargs == DUK_VARARGS ? argc : nargs;
	int i;

	for (i = 0; i < count; i++) {
		push(thread, i < argc ? JS_DupValue(thread->js, argv[i]) : JS_UNDEFINED);
	}
	thread->bottom = frame;
	thread->this_value = JS_DupValue(thread->js, this_value);
	thread->heap->depth++;
	if (run_caught(thread, function, NULL, NULL, &returned)) {
		if (returned > 0) {
			result = thread->top > thread->bottom ? JS_DupValue(thread->js, thread->values[thread->top - 1])
				: JS_UNDEFINED;
		} else if (returned == 0) {
			result = JS_UNDEFINED;
		} else {
			result = throw_code(thread->js, -returned, "error in a C function");
		}
	} else {
		result = JS_EXCEPTION;
	}
	thread->heap->depth--;
	pop_to(thread, frame);
	JS_FreeValue(thread->js, thread->this_value);
	thread->this_value = old_this;
	thread->bottom = old_bottom;
	return result;
}

/* Whether this_value is new.target of a construction of c's function: the
 * function, or a constructor that inherits from it (a class extending it).
 * QuickJS hands a constructed C closure new.target as this, nothing else
 * tells; a static method called on a constructor (URL.parse()) has another
 * function as this. A Proxy ends the walk (its trap would run). */
static bool is_new_target_of(JSContext *js, JSValueConst this_value, const struct c_function *c)
{
	if (!JS_IsFunction(js, this_value) || !JS_IsConstructor(js, this_value)) {
		return false;
	}
	bool is_it = false;
	JSValue at = JS_DupValue(js, this_value);
	while (JS_IsObject(at) && !JS_IsProxy(at)) {
		if (JS_VALUE_GET_PTR(at) == c->self) {
			is_it = true;
			break;
		}
		JSValue next = JS_GetPrototype(js, at);
		JS_FreeValue(js, at);
		at = next;
	}
	JS_FreeValue(js, at);
	return is_it;
}

/* A C function called, or constructed with new: QuickJS hands a constructed
 * C closure its new.target as this. As Duktape, new gives the function a new
 * object (its prototype the function's prototype property) as this, and
 * that object is the result unless the function returns an object. */
static JSValue closure_call(JSContext *js, JSValueConst this_value, int argc, JSValueConst *argv,
	int magic, void *opaque)
{
	/* As in Duktape, the thread whose call runs, not the function's realm:
	 * QuickJS calls a C function through a built-in (Function.prototype.call,
	 * Reflect.apply, ...) in the built-in's realm, here the heap's, whose
	 * global object isn't the page's */
	struct duk_hthread *thread = static_cast<struct duk_hthread *>(JS_GetContextOpaque(js));
	struct c_function *c = static_cast<struct c_function *>(opaque);
	if (thread->heap->running != NULL) {
		thread = thread->heap->running;
	}
	JSValue prototype;
	JSValue object;
	JSValue result;
	(void)magic;
	bool was_constructing = thread->is_constructing;
	if (!is_new_target_of(js, this_value, c)) {
		thread->is_constructing = false;
		result = call_c(thread, c->function, c->nargs, this_value, argc, argv);
		thread->is_constructing = was_constructing;
		return result;
	}
	prototype = JS_GetPropertyStr(js, this_value, "prototype");
	if (JS_IsException(prototype)) {
		return prototype;
	}
	object = JS_NewObjectProto(js, JS_IsObject(prototype) ? prototype : JS_NULL);
	JS_FreeValue(js, prototype);
	if (JS_IsException(object)) {
		return object;
	}
	thread->is_constructing = true;
	result = call_c(thread, c->function, c->nargs, object, argc, argv);
	thread->is_constructing = was_constructing;
	if (JS_IsException(result) || JS_IsObject(result)) {
		JS_FreeValue(js, object);
		return result;
	}
	JS_FreeValue(js, result);
	return object;
}

static void closure_finalize(void *opaque)
{
	free(opaque);
}

/* -- Pending finalizers, dead threads, jobs ----------------------------- */

static void free_thread(struct duk_hthread *thread);

static void run_pending_finalizers(struct duk_hthread *thread)
{
	struct duk_heap *heap = thread->heap;
	while (heap->pending != NULL) {
		struct pending_finalizer *pending = heap->pending;
		JSValue object;
		int i;
		heap->pending = pending->next;
		object = JS_NewObject(thread->js);
		for (i = 0; !JS_IsException(object) && i < pending->hidden_count; i++) {
			JSValue pointer = JS_NewObjectClass(thread->js, pointer_class);
			JS_SetOpaque(pointer, pending->hidden[i].pointer);
			JS_DefinePropertyValue(thread->js, object, pending->hidden[i].key, pointer, JS_PROP_C_W_E);
		}
		if (!JS_IsException(object)) {
			JSValue result = call_c(thread, pending->finalizer, 1, JS_UNDEFINED, 1,
				(JSValueConst[]){object});
			if (JS_IsException(result)) {
				JS_FreeValue(thread->js, JS_GetException(thread->js));
			}
			JS_FreeValue(thread->js, result);
			JS_FreeValue(thread->js, object);
		}
		free(pending->hidden);
		free(pending);
	}
}

static void free_dead_threads(struct duk_heap *heap)
{
	struct duk_hthread **link = &heap->threads;
	while (*link != NULL) {
		struct duk_hthread *thread = *link;
		if (thread->is_dead) {
			*link = thread->next;
			free_thread(thread);
		} else {
			link = &thread->next;
		}
	}
}

/* Before and after a call from C code that isn't inside a call already */
static void begin_top_level(struct duk_hthread *thread)
{
	struct duk_heap *heap = thread->heap;
	if (heap->depth != 0) {
		return;
	}
	free_strings(heap->runtime, heap->strings[1]);
	heap->strings[1] = heap->strings[0];
	heap->strings[0] = NULL;
}

/* An exception nothing caught, as NetSurf reports one (dukky.c) */
static void report_uncaught(JSContext *js, JSValue error)
{
	struct duk_hthread *thread = static_cast<struct duk_hthread *>(JS_GetContextOpaque(js));
	push(thread, error);
	dukky_report_uncaught(thread);
	duk_pop(thread);
}

static void track_rejection(JSContext *js, JSValueConst promise, JSValueConst reason, bool is_handled, void *opaque)
{
	struct duk_heap *heap = static_cast<struct duk_heap *>(opaque);
	if (is_handled) {
		for (struct rejection **at = &heap->rejections; *at != NULL; at = &(*at)->next) {
			struct rejection *rejection = *at;
			if (JS_VALUE_GET_PTR(rejection->promise) == JS_VALUE_GET_PTR(promise)) {
				*at = rejection->next;
				JS_FreeValue(rejection->js, rejection->promise);
				JS_FreeValue(rejection->js, rejection->reason);
				free(rejection);
				return;
			}
		}
		return;
	}
	struct rejection *rejection = static_cast<struct rejection *>(malloc(sizeof *rejection));
	if (rejection == NULL) {
		return;
	}
	*rejection = (struct rejection){heap->rejections, js, JS_DupValue(js, promise), JS_DupValue(js, reason)};
	heap->rejections = rejection;
}

static void report_rejections(struct duk_heap *heap)
{
	while (heap->rejections != NULL) {
		struct rejection *rejection = heap->rejections;
		heap->rejections = rejection->next;
		JS_FreeValue(rejection->js, rejection->promise);
		report_uncaught(rejection->js, rejection->reason);
		free(rejection);
	}
}

static void end_top_level(struct duk_hthread *thread)
{
	struct duk_heap *heap = thread->heap;
	JSContext *job_context;
	if (heap->depth != 0) {
		return;
	}
	heap->depth++;
	struct duk_hthread *outer = heap->running;
	heap->running = thread;	/* the jobs it made, most likely */
	for (;;) {
		int ran = JS_ExecutePendingJob(heap->runtime, &job_context);
		if (ran < 0) {
			report_uncaught(job_context, JS_GetException(job_context));
		} else if (ran == 0 && heap->rejections != NULL) {
			report_rejections(heap);
		} else if (ran == 0) {
			break;
		}
	}
	heap->running = outer;
	heap->depth--;
	run_pending_finalizers(heap->main);
	free_dead_threads(heap);
}

#ifndef DUKTAPE_ON_QUICKJS_NO_TIMEOUT
static int interrupt(JSContext *js, void *opaque)
{
	struct duk_heap *heap = static_cast<struct duk_heap *>(opaque);
	(void)js;
	return dukky_check_timeout(heap->memory.udata) ? 1 : 0;
}
#endif

/* -- Heaps and threads -------------------------------------------------- */

static struct duk_hthread *new_thread(struct duk_heap *heap, JSContext *js)
{
	struct duk_hthread *thread = static_cast<struct duk_hthread *>(calloc(1, sizeof(*thread)));
	if (thread == NULL) {
		return NULL;
	}
	thread->js = js;
	thread->heap = heap;
	thread->this_value = JS_UNDEFINED;
	thread->global = JS_GetGlobalObject(js);
	JS_SetContextOpaque(js, thread);
	set_class_prototypes(js);
	return thread;
}

static void free_thread(struct duk_hthread *thread)
{
	pop_to(thread, 0);
	free(thread->values);
	JS_FreeValue(thread->js, thread->this_value);
	JS_FreeValue(thread->js, thread->global);
	JS_SetContextOpaque(thread->js, NULL);
	JS_FreeContext(thread->js);
	free(thread);
}

duk_context *duk_create_heap(duk_alloc_function alloc_func, duk_realloc_function realloc_func,
	duk_free_function free_func, void *heap_udata, duk_fatal_function fatal_handler)
{
	struct duk_heap *heap = static_cast<struct duk_heap *>(calloc(1, sizeof(*heap)));
	JSContext *js;
	if (heap == NULL) {
		return NULL;
	}
	heap->memory = (duk_memory_functions){alloc_func, realloc_func, free_func, heap_udata};
	heap->fatal = fatal_handler;
	heap->runtime = JS_NewRuntime();
	if (heap->runtime == NULL) {
		free(heap);
		return NULL;
	}
	JS_SetRuntimeOpaque(heap->runtime, heap);
	register_classes(heap->runtime);
#ifndef DUKTAPE_ON_QUICKJS_NO_TIMEOUT
	JS_SetInterruptHandler(heap->runtime, interrupt, heap);
#endif
	JS_SetHostPromiseRejectionTracker(heap->runtime, track_rejection, heap);
	js = JS_NewContext(heap->runtime);
	if (js == NULL || (heap->main = new_thread(heap, js)) == NULL) {
		if (js != NULL) {
			JS_FreeContext(js);
		}
		JS_FreeRuntime(heap->runtime);
		free(heap);
		return NULL;
	}
	return heap->main;
}

void duk_destroy_heap(duk_context *ctx)
{
	struct duk_heap *heap = ctx->heap;
	struct hidden_key *key;
	JSContext *js;
	struct duk_hthread *last;
	while (heap->rejections != NULL) {
		struct rejection *rejection = heap->rejections;
		heap->rejections = rejection->next;
		JS_FreeValue(rejection->js, rejection->promise);
		JS_FreeValue(rejection->js, rejection->reason);
		free(rejection);
	}
	run_pending_finalizers(heap->main);
	while (heap->threads != NULL) {
		struct duk_hthread *thread = heap->threads;
		heap->threads = thread->next;
		free_thread(thread);
	}
	free_thread(heap->main);
	heap->main = NULL;
	/* what went with the contexts still has finalizers to run: in a context
	   of their own, then the keys go */
	js = JS_NewContext(heap->runtime);
	last = js != NULL ? new_thread(heap, js) : NULL;
	if (last != NULL) {
		JS_RunGC(heap->runtime);
		run_pending_finalizers(last);
	}
	for (key = heap->hidden_keys; key != NULL;) {
		struct hidden_key *next = key->next;
		if (last != NULL) {
			JS_FreeAtom(last->js, key->atom);
			JS_FreeValue(last->js, key->symbol);
		}
		free(key->name);
		free(key);
		key = next;
	}
	heap->hidden_keys = NULL;
	free_strings(heap->runtime, heap->strings[0]);
	free_strings(heap->runtime, heap->strings[1]);
	if (last != NULL) {
		free_thread(last);
	}
	while (heap->pending != NULL) {
		struct pending_finalizer *pending = heap->pending;
		heap->pending = pending->next;
		free(pending->hidden);
		free(pending);
	}
	JS_SetRuntimeOpaque(heap->runtime, NULL);
	JS_FreeRuntime(heap->runtime);
	free(heap);
}

void duk_get_memory_functions(duk_context *ctx, duk_memory_functions *out_funcs)
{
	*out_funcs = ctx->heap->memory;
}

void duk_gc(duk_context *ctx, duk_uint_t flags)
{
	(void)flags;
	JS_RunGC(ctx->heap->runtime);
	if (ctx->heap->depth == 0) {
		run_pending_finalizers(ctx->heap->main);
		free_dead_threads(ctx->heap);
	}
}

/* A new thread with the caller's global object, as an object on the stack */
duk_idx_t duk_push_thread(duk_context *ctx)
{
	JSContext *js = JS_NewContext(ctx->heap->runtime);
	struct duk_hthread *thread;
	JSValue object;
	if (js == NULL || (thread = new_thread(ctx->heap, js)) == NULL) {
		duk_error(ctx, DUK_ERR_ERROR, "no memory for a thread");
	}
	JS_FreeValue(js, thread->global);
	thread->global = JS_DupValue(js, ctx->global);
	thread->next = ctx->heap->threads;
	ctx->heap->threads = thread;
	object = checked(ctx, JS_NewObjectClass(ctx->js, thread_class));
	JS_SetOpaque(object, thread);
	push(ctx, object);
	return duk_get_top(ctx) - 1;
}

duk_context *duk_require_context(duk_context *ctx, duk_idx_t idx)
{
	struct duk_hthread *thread = static_cast<struct duk_hthread *>(JS_GetOpaque(value_at(ctx, idx), thread_class));
	if (thread == NULL) {
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "not a thread");
	}
	return thread;
}

/* The object on the top becomes the global object; it gets what the
 * context's own global object has and it lacks (the built-ins) */
void duk_set_global_object(duk_context *ctx)
{
	JSValue object = JS_DupValue(ctx->js, value_at(ctx, -1));
	JSValue own_global = JS_GetGlobalObject(ctx->js);
	JSPropertyEnum *names = NULL;
	uint32_t count = 0;
	uint32_t i;
	duk_pop(ctx);
	if (JS_GetOwnPropertyNames(ctx->js, &names, &count, own_global,
		    JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) == 0) {
		for (i = 0; i < count; i++) {
			JSPropertyDescriptor descriptor;
			int has = JS_GetOwnProperty(ctx->js, NULL, object, names[i].atom);
			if (has == 0 && JS_GetOwnProperty(ctx->js, &descriptor, own_global, names[i].atom) > 0) {
				if (JS_IsUndefined(descriptor.getter) && JS_IsUndefined(descriptor.setter)) {
					JS_DefinePropertyValue(ctx->js, object, names[i].atom,
						JS_DupValue(ctx->js, descriptor.value),
						descriptor.flags & JS_PROP_C_W_E);
				}
				JS_FreeValue(ctx->js, descriptor.value);
				JS_FreeValue(ctx->js, descriptor.getter);
				JS_FreeValue(ctx->js, descriptor.setter);
			}
		}
		JS_FreePropertyEnum(ctx->js, names, count);
	}
	JS_SetPropertyStr(ctx->js, object, "globalThis", JS_DupValue(ctx->js, object));
	JS_SetGlobalObject(ctx->js, object);
	JS_FreeValue(ctx->js, own_global);
	JS_FreeValue(ctx->js, ctx->global);
	ctx->global = object;
}

/* -- The value stack ---------------------------------------------------- */

duk_idx_t duk_get_top(duk_context *ctx)
{
	return ctx->top - ctx->bottom;
}

void duk_set_top(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = idx < 0 ? ctx->top + idx : ctx->bottom + idx;
	if (slot < ctx->bottom) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "invalid stack top %d", idx);
	}
	while (ctx->top < slot) {
		push(ctx, JS_UNDEFINED);
	}
	pop_to(ctx, slot);
}

duk_idx_t duk_normalize_index(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = slot_of(ctx, idx);
	return slot < 0 ? -1 : slot - ctx->bottom;
}

void duk_pop_n(duk_context *ctx, duk_idx_t count)
{
	if (count > ctx->top - ctx->bottom) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "popping more than the frame has");
	}
	pop_to(ctx, ctx->top - count);
}

void duk_pop(duk_context *ctx)
{
	duk_pop_n(ctx, 1);
}

void duk_pop_2(duk_context *ctx)
{
	duk_pop_n(ctx, 2);
}

void duk_pop_3(duk_context *ctx)
{
	duk_pop_n(ctx, 3);
}

void duk_dup(duk_context *ctx, duk_idx_t from_idx)
{
	push(ctx, JS_DupValue(ctx->js, ctx->values[require_slot(ctx, from_idx)]));
}

void duk_dup_top(duk_context *ctx)
{
	duk_dup(ctx, -1);
}

void duk_insert(duk_context *ctx, duk_idx_t to_idx)
{
	duk_idx_t slot = require_slot(ctx, to_idx);
	JSValue top = ctx->values[ctx->top - 1];
	memmove(&ctx->values[slot + 1], &ctx->values[slot], (size_t)(ctx->top - 1 - slot) * sizeof(JSValue));
	ctx->values[slot] = top;
}

void duk_replace(duk_context *ctx, duk_idx_t to_idx)
{
	duk_idx_t slot = require_slot(ctx, to_idx);
	JSValue top = ctx->values[--ctx->top];
	JS_FreeValue(ctx->js, ctx->values[slot]);
	ctx->values[slot] = top;
}

void duk_remove(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = require_slot(ctx, idx);
	JS_FreeValue(ctx->js, ctx->values[slot]);
	memmove(&ctx->values[slot], &ctx->values[slot + 1], (size_t)(ctx->top - 1 - slot) * sizeof(JSValue));
	ctx->top--;
}

/* -- Pushing ------------------------------------------------------------- */

void duk_push_undefined(duk_context *ctx)
{
	push(ctx, JS_UNDEFINED);
}

void duk_push_null(duk_context *ctx)
{
	push(ctx, JS_NULL);
}

void duk_push_boolean(duk_context *ctx, duk_bool_t val)
{
	push(ctx, JS_NewBool(ctx->js, val != 0));
}

void duk_push_bool(duk_context *ctx, duk_bool_t val)
{
	duk_push_boolean(ctx, val);
}

void duk_push_int(duk_context *ctx, duk_int_t val)
{
	push(ctx, JS_NewInt32(ctx->js, val));
}

void duk_push_uint(duk_context *ctx, duk_uint_t val)
{
	push(ctx, JS_NewUint32(ctx->js, val));
}

void duk_push_number(duk_context *ctx, duk_double_t val)
{
	push(ctx, JS_NewFloat64(ctx->js, val));
}

const char *duk_push_lstring(duk_context *ctx, const char *str, duk_size_t len)
{
	if (str == NULL) {
		str = "";
		len = 0;
	}
	if (is_hidden(str, len)) {
		struct hidden_key *key = hidden_key(ctx, str, len);
		push(ctx, JS_DupValue(ctx->js, key->symbol));
		return key->name;
	}
	push(ctx, checked(ctx, JS_NewStringLen(ctx->js, str, len)));
	return hand_out(ctx, ctx->values[ctx->top - 1], NULL);
}

const char *duk_push_string(duk_context *ctx, const char *str)
{
	if (str == NULL) {
		duk_push_null(ctx);
		return NULL;
	}
	return duk_push_lstring(ctx, str, strlen(str));
}

static const char *push_vsprintf(duk_context *ctx, const char *fmt, va_list args)
{
	va_list copy;
	int length;
	char *text;
	const char *pushed;
	va_copy(copy, args);
	length = vsnprintf(NULL, 0, fmt, copy);
	va_end(copy);
	text = static_cast<char *>(malloc((size_t)(length < 0 ? 0 : length) + 1));
	if (text == NULL) {
		fatal(ctx, "out of memory");
	}
	vsnprintf(text, (size_t)length + 1, fmt, args);
	pushed = duk_push_lstring(ctx, text, (size_t)length);
	free(text);
	return pushed;
}

const char *duk_push_sprintf(duk_context *ctx, const char *fmt, ...)
{
	va_list args;
	const char *pushed;
	va_start(args, fmt);
	pushed = push_vsprintf(ctx, fmt, args);
	va_end(args);
	return pushed;
}

void duk_push_pointer(duk_context *ctx, void *p)
{
	push(ctx, new_pointer(ctx, p));
}

duk_idx_t duk_push_object(duk_context *ctx)
{
	push(ctx, checked(ctx, JS_NewObjectClass(ctx->js, object_class)));
	return duk_get_top(ctx) - 1;
}

duk_idx_t duk_push_array(duk_context *ctx)
{
	push(ctx, checked(ctx, JS_NewArray(ctx->js)));
	return duk_get_top(ctx) - 1;
}

duk_idx_t duk_push_c_function(duk_context *ctx, duk_c_function func, duk_idx_t nargs)
{
	struct c_function *c = static_cast<struct c_function *>(malloc(sizeof(*c)));
	JSValue function;
	if (c == NULL) {
		fatal(ctx, "out of memory");
	}
	c->function = func;
	c->nargs = nargs;
	function = JS_NewCClosure(ctx->js, closure_call, NULL, closure_finalize,
		nargs == DUK_VARARGS ? 0 : nargs, 0, c);
	if (JS_IsException(function)) {
		free(c);
		throw_pending(ctx);
	}
	JS_SetConstructorBit(ctx->js, function, true);	/* as Duktape's */
	c->self = JS_VALUE_GET_PTR(function);
	push(ctx, function);
	/* duk_set_finalizer needs the C function back */
	struct hidden_key *key = hidden_key(ctx, "\xFF" "c_function", 11);
	JS_DefinePropertyValue(ctx->js, function, key->atom, new_pointer(ctx, (void *)(uintptr_t)func), 0);
	return duk_get_top(ctx) - 1;
}

void duk_push_this(duk_context *ctx)
{
	push(ctx, JS_DupValue(ctx->js, ctx->this_value));
}

void duk_push_global_object(duk_context *ctx)
{
	push(ctx, JS_DupValue(ctx->js, ctx->global));
}

/* An ArrayBuffer's memory: freed with it (size 0), else resized */
static void *buffer_memory(JSRuntime *runtime, void *opaque, void *pointer, size_t size)
{
	(void)runtime;
	(void)opaque;
	if (size == 0) {
		free(pointer);
		return NULL;
	}
	return realloc(pointer, size);
}

void *duk_push_buffer(duk_context *ctx, duk_size_t size, duk_bool_t dynamic)
{
	uint8_t *memory = static_cast<uint8_t *>(calloc(1, size == 0 ? 1 : size));
	JSValue buffer;
	(void)dynamic;
	if (memory == NULL) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "no memory for a buffer");
	}
	buffer = JS_NewArrayBuffer(ctx->js, memory, size, 0, buffer_memory, NULL, false);
	if (JS_IsException(buffer)) {
		free(memory);
		throw_pending(ctx);
	}
	push(ctx, buffer);
	return memory;
}

void duk_push_buffer_object(duk_context *ctx, duk_idx_t idx_buffer, duk_size_t byte_offset,
	duk_size_t byte_length, duk_uint_t flags)
{
	JSValue arguments[3];
	JSTypedArrayEnum type = flags == DUK_BUFOBJ_UINT8ARRAY ? JS_TYPED_ARRAY_UINT8 : JS_TYPED_ARRAY_UINT8C;
	arguments[0] = value_at(ctx, idx_buffer);
	arguments[1] = JS_NewInt64(ctx->js, (int64_t)byte_offset);
	arguments[2] = JS_NewInt64(ctx->js, (int64_t)byte_length);
	push(ctx, checked(ctx, JS_NewTypedArray(ctx->js, 3, arguments, type)));
}

static JSValue new_error(duk_context *ctx, duk_errcode_t code, const char *message)
{
	JSValue error = throw_code(ctx->js, code, message);
	(void)error;
	return JS_GetException(ctx->js);
}

duk_idx_t duk_push_error_object(duk_context *ctx, duk_errcode_t err_code, const char *fmt, ...)
{
	va_list args;
	char message[512];
	va_start(args, fmt);
	vsnprintf(message, sizeof(message), fmt, args);
	va_end(args);
	push(ctx, new_error(ctx, err_code, message));
	return duk_get_top(ctx) - 1;
}

void duk_push_context_dump(duk_context *ctx)
{
	char text[256];
	snprintf(text, sizeof(text), "ctx: top=%d, bottom=%d (QuickJS)", duk_get_top(ctx), ctx->bottom);
	duk_push_string(ctx, text);
}

/* -- Types and values ----------------------------------------------------- */

duk_int_t duk_get_type(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = slot_of(ctx, idx);
	JSValueConst value;
	if (slot < 0) {
		return DUK_TYPE_NONE;
	}
	value = ctx->values[slot];
	if (JS_IsUndefined(value)) {
		return DUK_TYPE_UNDEFINED;
	}
	if (JS_IsNull(value)) {
		return DUK_TYPE_NULL;
	}
	if (JS_IsBool(value)) {
		return DUK_TYPE_BOOLEAN;
	}
	if (JS_IsNumber(value)) {
		return DUK_TYPE_NUMBER;
	}
	if (JS_IsString(value) || JS_IsSymbol(value)) {
		return DUK_TYPE_STRING;
	}
	if (is_pointer(value)) {
		return DUK_TYPE_POINTER;
	}
	return DUK_TYPE_OBJECT;
}

duk_bool_t duk_check_type(duk_context *ctx, duk_idx_t idx, duk_int_t type)
{
	return duk_get_type(ctx, idx) == type;
}

duk_bool_t duk_is_undefined(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_UNDEFINED;
}

duk_bool_t duk_is_null(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_NULL;
}

duk_bool_t duk_is_boolean(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_BOOLEAN;
}

duk_bool_t duk_is_number(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_NUMBER;
}

duk_bool_t duk_is_string(duk_context *ctx, duk_idx_t idx)
{
	return JS_IsString(value_at(ctx, idx));
}

duk_idx_t duk_push_proxy(duk_context *ctx, duk_uint_t proxy_flags)
{
	(void)proxy_flags;
	JSValue proxy = checked(ctx, JS_NewProxy(ctx->js, value_at(ctx, -2), value_at(ctx, -1)));
	duk_pop_2(ctx);
	push(ctx, proxy);
	return duk_get_top(ctx) - 1;
}

/* value at idx1 instanceof the constructor at idx2 (an error if that isn't
 * one) */
duk_bool_t duk_instanceof(duk_context *ctx, duk_idx_t idx1, duk_idx_t idx2)
{
	int result = JS_IsInstanceOf(ctx->js, value_at(ctx, idx1), value_at(ctx, idx2));
	return checked_int(ctx, result) > 0;
}

/* QOS (not Duktape's): [...] -> [... promise resolve reject] */
duk_idx_t duk_push_promise(duk_context *ctx)
{
	JSValue functions[2];
	JSValue promise = checked(ctx, JS_NewPromiseCapability(ctx->js, functions));
	push(ctx, promise);
	push(ctx, functions[0]);
	push(ctx, functions[1]);
	return duk_get_top(ctx) - 3;
}

/* Whether the C function running was called with new */
duk_bool_t duk_is_constructor_call(duk_context *ctx)
{
	return ctx->is_constructing;
}

duk_bool_t duk_is_function(duk_context *ctx, duk_idx_t idx)
{
	return JS_IsFunction(ctx->js, value_at(ctx, idx));
}

/* A DataView's bytes, from its buffer, byteOffset and byteLength */
static void *data_view_bytes(duk_context *ctx, JSValueConst view, duk_size_t *out_size)
{
	static uint8_t empty[1];
	JSValue buffer = JS_GetPropertyStr(ctx->js, view, "buffer");
	JSValue offset_value = JS_GetPropertyStr(ctx->js, view, "byteOffset");
	JSValue length_value = JS_GetPropertyStr(ctx->js, view, "byteLength");
	int64_t offset = 0;
	int64_t length = 0;
	size_t size = 0;
	uint8_t *data = NULL;
	if (JS_ToInt64(ctx->js, &offset, offset_value) == 0 && JS_ToInt64(ctx->js, &length, length_value) == 0) {
		data = JS_GetArrayBuffer(ctx->js, &size, buffer);
	}
	if (JS_HasException(ctx->js)) {
		JS_FreeValue(ctx->js, JS_GetException(ctx->js));
		data = NULL;
	} else if (data == NULL) {
		data = empty;
	} else if (offset >= 0 && length >= 0 && (size_t)(offset + length) <= size) {
		data += offset;
		if (out_size != NULL) {
			*out_size = (duk_size_t)length;
		}
	} else {
		data = NULL;
	}
	JS_FreeValue(ctx->js, buffer);
	JS_FreeValue(ctx->js, offset_value);
	JS_FreeValue(ctx->js, length_value);
	return data;
}

/* The bytes of an ArrayBuffer, a typed array or a DataView, NULL for
 * anything else */
void *duk_get_buffer_data(duk_context *ctx, duk_idx_t idx, duk_size_t *out_size)
{
	static uint8_t empty[1];
	JSValueConst value = value_at(ctx, idx);
	size_t size = 0;
	size_t offset = 0;
	size_t length = 0;
	size_t element = 0;
	uint8_t *data;
	JSValue buffer;
	if (out_size != NULL) {
		*out_size = 0;
	}
	if (!JS_IsObject(value)) {
		return NULL;
	}
	data = JS_GetArrayBuffer(ctx->js, &size, value);
	if (data == NULL && !JS_HasException(ctx->js)) {
		return empty;	/* an ArrayBuffer of no bytes */
	}
	if (data == NULL && JS_IsDataView(value)) {
		JS_FreeValue(ctx->js, JS_GetException(ctx->js));
		return data_view_bytes(ctx, value, out_size);
	}
	if (data == NULL) {
		JS_FreeValue(ctx->js, JS_GetException(ctx->js));
		buffer = JS_GetTypedArrayBuffer(ctx->js, value, &offset, &length, &element);
		if (JS_IsException(buffer)) {
			JS_FreeValue(ctx->js, JS_GetException(ctx->js));
			return NULL;
		}
		/* the typed array holds its buffer */
		data = JS_GetArrayBuffer(ctx->js, &size, buffer);
		JS_FreeValue(ctx->js, buffer);
		if (data == NULL) {
			if (JS_HasException(ctx->js)) {
				JS_FreeValue(ctx->js, JS_GetException(ctx->js));
				return NULL;
			}
			return empty;
		}
		data += offset;
		size = length;
	}
	if (out_size != NULL) {
		*out_size = size;
	}
	return data;
}

duk_bool_t duk_is_object(duk_context *ctx, duk_idx_t idx)
{
	return JS_IsObject(value_at(ctx, idx));
}

duk_bool_t duk_is_array(duk_context *ctx, duk_idx_t idx)
{
	return JS_IsArray(value_at(ctx, idx));
}

duk_bool_t duk_get_boolean(duk_context *ctx, duk_idx_t idx)
{
	JSValueConst value = value_at(ctx, idx);
	return JS_IsBool(value) && JS_ToBool(ctx->js, value) == 1;
}

/* Duktape's clamping of a number to an integer: NaN is 0 */
static double number_of(duk_context *ctx, JSValueConst value)
{
	double number = 0;
	if (JS_IsNumber(value)) {
		JS_ToFloat64(ctx->js, &number, value);
	}
	return number;
}

static duk_int_t clamp_int(double number)
{
	if (number != number) {
		return 0;
	}
	if (number <= (double)INT32_MIN) {
		return INT32_MIN;
	}
	if (number >= (double)INT32_MAX) {
		return INT32_MAX;
	}
	return (duk_int_t)number;
}

static duk_uint_t clamp_uint(double number)
{
	if (number != number || number <= 0) {
		return 0;
	}
	if (number >= (double)UINT32_MAX) {
		return UINT32_MAX;
	}
	return (duk_uint_t)number;
}

duk_int_t duk_get_int(duk_context *ctx, duk_idx_t idx)
{
	return clamp_int(number_of(ctx, value_at(ctx, idx)));
}

duk_uint_t duk_get_uint(duk_context *ctx, duk_idx_t idx)
{
	return clamp_uint(number_of(ctx, value_at(ctx, idx)));
}

const char *duk_get_string(duk_context *ctx, duk_idx_t idx)
{
	JSValueConst value = value_at(ctx, idx);
	return JS_IsString(value) ? hand_out(ctx, value, NULL) : NULL;
}

const char *duk_get_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len)
{
	JSValueConst value = value_at(ctx, idx);
	if (!JS_IsString(value)) {
		if (out_len != NULL) {
			*out_len = 0;
		}
		return NULL;
	}
	return hand_out(ctx, value, out_len);
}

void *duk_get_pointer(duk_context *ctx, duk_idx_t idx)
{
	return pointer_of(value_at(ctx, idx));
}

void *duk_get_heapptr(duk_context *ctx, duk_idx_t idx)
{
	JSValueConst value = value_at(ctx, idx);
	return JS_IsObject(value) ? JS_VALUE_GET_PTR(value) : NULL;
}

duk_size_t duk_get_length(duk_context *ctx, duk_idx_t idx)
{
	JSValueConst value = value_at(ctx, idx);
	int64_t length = 0;
	if (JS_IsString(value) || JS_IsObject(value)) {
		JSValue got = JS_GetPropertyStr(ctx->js, value, "length");
		if (JS_IsException(got)) {
			JS_FreeValue(ctx->js, JS_GetException(ctx->js));
			return 0;
		}
		JS_ToInt64(ctx->js, &length, got);
		JS_FreeValue(ctx->js, got);
	}
	return length < 0 ? 0 : (duk_size_t)length;
}

__attribute__((noreturn)) static void type_error(duk_context *ctx, duk_idx_t idx, const char *expected)
{
	duk_error(ctx, DUK_ERR_TYPE_ERROR, "%s required, found something else (stack index %d)", expected, idx);
}

duk_bool_t duk_require_boolean(duk_context *ctx, duk_idx_t idx)
{
	if (!duk_is_boolean(ctx, idx)) {
		type_error(ctx, idx, "boolean");
	}
	return duk_get_boolean(ctx, idx);
}

duk_double_t duk_require_number(duk_context *ctx, duk_idx_t idx)
{
	if (!duk_is_number(ctx, idx)) {
		type_error(ctx, idx, "number");
	}
	return number_of(ctx, value_at(ctx, idx));
}

duk_int_t duk_require_int(duk_context *ctx, duk_idx_t idx)
{
	return clamp_int(duk_require_number(ctx, idx));
}

const char *duk_require_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len)
{
	JSValueConst value = value_at(ctx, idx);
	if (!JS_IsString(value)) {
		type_error(ctx, idx, "string");
	}
	return hand_out(ctx, value, out_len);
}

const char *duk_require_string(duk_context *ctx, duk_idx_t idx)
{
	return duk_require_lstring(ctx, idx, NULL);
}

duk_bool_t duk_opt_boolean(duk_context *ctx, duk_idx_t idx, duk_bool_t def_value)
{
	duk_int_t type = duk_get_type(ctx, idx);
	if (type == DUK_TYPE_NONE || type == DUK_TYPE_UNDEFINED) {
		return def_value;
	}
	return duk_require_boolean(ctx, idx);
}

/* Replaces the value at slot */
static void replace_slot(duk_context *ctx, duk_idx_t slot, JSValue value)
{
	JS_FreeValue(ctx->js, ctx->values[slot]);
	ctx->values[slot] = value;
}

duk_bool_t duk_to_boolean(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = require_slot(ctx, idx);
	int truth = is_pointer(ctx->values[slot]) ? pointer_of(ctx->values[slot]) != NULL
		: checked_int(ctx, JS_ToBool(ctx->js, ctx->values[slot]));
	replace_slot(ctx, slot, JS_NewBool(ctx->js, truth != 0));
	return truth != 0;
}

static double to_number(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = require_slot(ctx, idx);
	double number = 0;
	checked_int(ctx, JS_ToFloat64(ctx->js, &number, ctx->values[slot]));
	replace_slot(ctx, slot, JS_NewFloat64(ctx->js, number));
	return number;
}

duk_double_t duk_to_number(duk_context *ctx, duk_idx_t idx)
{
	return to_number(ctx, idx);
}

duk_int_t duk_to_int(duk_context *ctx, duk_idx_t idx)
{
	return clamp_int(to_number(ctx, idx));
}

duk_uint_t duk_to_uint(duk_context *ctx, duk_idx_t idx)
{
	return clamp_uint(to_number(ctx, idx));
}

duk_uint32_t duk_to_uint32(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = require_slot(ctx, idx);
	uint32_t number = 0;
	checked_int(ctx, JS_ToUint32(ctx->js, &number, ctx->values[slot]));
	replace_slot(ctx, slot, JS_NewUint32(ctx->js, number));
	return number;
}

static JSValue joined(duk_context *ctx, JSValueConst *values, duk_idx_t count);

/* ToString, a pointer as its address (Duktape's) */
static JSValue string_of(duk_context *ctx, JSValueConst value)
{
	if (is_pointer(value)) {
		char text[32];
		snprintf(text, sizeof(text), "%p", pointer_of(value));
		return JS_NewString(ctx->js, text);
	}
	if (JS_IsSymbol(value)) {
		return JS_NewString(ctx->js, "[hidden]");
	}
	return JS_ToString(ctx->js, value);
}

const char *duk_to_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len)
{
	duk_idx_t slot = require_slot(ctx, idx);
	replace_slot(ctx, slot, checked(ctx, string_of(ctx, ctx->values[slot])));
	return hand_out(ctx, ctx->values[slot], out_len);
}

const char *duk_to_string(duk_context *ctx, duk_idx_t idx)
{
	return duk_to_lstring(ctx, idx, NULL);
}

const char *duk_safe_to_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len)
{
	duk_idx_t slot = require_slot(ctx, idx);
	JSValue string = string_of(ctx, ctx->values[slot]);
	if (JS_IsException(string)) {
		JS_FreeValue(ctx->js, JS_GetException(ctx->js));
		string = JS_NewString(ctx->js, "Error");
	}
	replace_slot(ctx, slot, checked(ctx, string));
	return hand_out(ctx, ctx->values[slot], out_len);
}

const char *duk_safe_to_string(duk_context *ctx, duk_idx_t idx)
{
	return duk_safe_to_lstring(ctx, idx, NULL);
}

/* An error's stack as text (after its message), else its text */
const char *duk_safe_to_stacktrace(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = require_slot(ctx, idx);
	JSValueConst value = ctx->values[slot];
	if (JS_IsError(value)) {
		JSValue stack = JS_GetPropertyStr(ctx->js, value, "stack");
		if (JS_IsString(stack)) {
			JSValue parts[3] = {JS_DupValue(ctx->js, value), JS_NewString(ctx->js, "\n"), stack};
			JSValue text = joined(ctx, parts, 3);
			JS_FreeValue(ctx->js, parts[0]);
			JS_FreeValue(ctx->js, parts[1]);
			JS_FreeValue(ctx->js, parts[2]);
			if (!JS_IsException(text)) {
				replace_slot(ctx, slot, text);
				return hand_out(ctx, ctx->values[slot], NULL);
			}
			JS_FreeValue(ctx->js, JS_GetException(ctx->js));
		} else {
			JS_FreeValue(ctx->js, stack);
			if (JS_IsException(stack)) {
				JS_FreeValue(ctx->js, JS_GetException(ctx->js));
			}
		}
	}
	return duk_safe_to_string(ctx, idx);
}

/* The texts of count values joined (each by ToString) */
static JSValue joined(duk_context *ctx, JSValueConst *values, duk_idx_t count)
{
	char *text = NULL;
	size_t length = 0;
	duk_idx_t i;
	JSValue result;
	for (i = 0; i < count; i++) {
		JSValue part = string_of(ctx, values[i]);
		size_t part_length = 0;
		const char *part_text;
		char *grown;
		if (JS_IsException(part)) {
			free(text);
			return part;
		}
		part_text = JS_ToCStringLen(ctx->js, &part_length, part);
		JS_FreeValue(ctx->js, part);
		if (part_text == NULL) {
			free(text);
			return JS_EXCEPTION;
		}
		grown = static_cast<char *>(realloc(text, length + part_length + 1));
		if (grown == NULL) {
			JS_FreeCString(ctx->js, part_text);
			free(text);
			fatal(ctx, "out of memory");
		}
		text = grown;
		memcpy(text + length, part_text, part_length);
		length += part_length;
		JS_FreeCString(ctx->js, part_text);
	}
	result = JS_NewStringLen(ctx->js, text != NULL ? text : "", length);
	free(text);
	return result;
}

void duk_concat(duk_context *ctx, duk_idx_t count)
{
	JSValue result;
	if (count > duk_get_top(ctx)) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "concatenating more than the frame has");
	}
	result = checked(ctx, joined(ctx, &ctx->values[ctx->top - count], count));
	pop_to(ctx, ctx->top - count);
	push(ctx, result);
}

duk_bool_t duk_strict_equals(duk_context *ctx, duk_idx_t idx1, duk_idx_t idx2)
{
	JSValueConst a = value_at(ctx, idx1);
	JSValueConst b = value_at(ctx, idx2);
	if (slot_of(ctx, idx1) < 0 || slot_of(ctx, idx2) < 0) {
		return 0;
	}
	if (is_pointer(a) && is_pointer(b)) {
		return pointer_of(a) == pointer_of(b);
	}
	return JS_IsStrictEqual(ctx->js, a, b);
}

/* -- Properties ------------------------------------------------------------- */

static duk_bool_t get_prop_atom(duk_context *ctx, JSValueConst object, JSAtom key)
{
	JSValue value = checked(ctx, JS_GetProperty(ctx->js, object, key));
	bool exists = !JS_IsUndefined(value) || (JS_IsObject(object) && JS_HasProperty(ctx->js, object, key) > 0);
	push(ctx, value);
	return exists;
}

/* Puts value (taken over) at key, noting a hidden pointer for finalizers */
static void put_prop_atom(duk_context *ctx, JSValueConst object, JSAtom key, JSValue value)
{
	if (is_hidden_atom(ctx->heap, key)) {
		note_hidden_pointer(ctx, object, key, value);
	}
	checked_int(ctx, JS_SetProperty(ctx->js, object, key, value));
}

duk_bool_t duk_get_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, obj_idx)]);
	JSAtom key = atom_of(ctx, value_at(ctx, -1));
	duk_bool_t exists;
	duk_pop(ctx);
	exists = get_prop_atom(ctx, object, key);
	JS_FreeAtom(ctx->js, key);
	JS_FreeValue(ctx->js, object);
	return exists;
}

duk_bool_t duk_get_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key)
{
	JSValueConst object = ctx->values[require_slot(ctx, obj_idx)];
	bool is_owned;
	JSAtom atom = atom_of_string(ctx, key, &is_owned);
	JSValue held = JS_DupValue(ctx->js, object);
	duk_bool_t exists = get_prop_atom(ctx, held, atom);
	JS_FreeValue(ctx->js, held);
	if (is_owned) {
		JS_FreeAtom(ctx->js, atom);
	}
	return exists;
}

duk_bool_t duk_get_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, obj_idx)]);
	JSAtom atom = JS_NewAtomUInt32(ctx->js, arr_idx);
	duk_bool_t exists = get_prop_atom(ctx, object, atom);
	JS_FreeAtom(ctx->js, atom);
	JS_FreeValue(ctx->js, object);
	return exists;
}

duk_bool_t duk_put_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, obj_idx)]);
	JSAtom key = atom_of(ctx, value_at(ctx, -2));
	JSValue value = JS_DupValue(ctx->js, value_at(ctx, -1));
	duk_pop_2(ctx);
	put_prop_atom(ctx, object, key, value);
	JS_FreeAtom(ctx->js, key);
	JS_FreeValue(ctx->js, object);
	return 1;
}

duk_bool_t duk_put_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, obj_idx)]);
	bool is_owned;
	JSAtom atom = atom_of_string(ctx, key, &is_owned);
	JSValue value = JS_DupValue(ctx->js, value_at(ctx, -1));
	duk_pop(ctx);
	put_prop_atom(ctx, object, atom, value);
	if (is_owned) {
		JS_FreeAtom(ctx->js, atom);
	}
	JS_FreeValue(ctx->js, object);
	return 1;
}

duk_bool_t duk_put_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, obj_idx)]);
	JSValue value = JS_DupValue(ctx->js, value_at(ctx, -1));
	duk_pop(ctx);
	checked_int(ctx, JS_SetPropertyUint32(ctx->js, object, arr_idx, value));
	JS_FreeValue(ctx->js, object);
	return 1;
}

static duk_bool_t del_prop_atom(duk_context *ctx, duk_idx_t obj_idx, JSAtom key)
{
	JSValueConst object = ctx->values[require_slot(ctx, obj_idx)];
	return checked_int(ctx, JS_DeleteProperty(ctx->js, object, key, 0)) != 0;
}

duk_bool_t duk_del_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	JSAtom key = atom_of(ctx, value_at(ctx, -1));
	duk_bool_t deleted = del_prop_atom(ctx, obj_idx, key);
	JS_FreeAtom(ctx->js, key);
	duk_pop(ctx);
	return deleted;
}

duk_bool_t duk_del_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key)
{
	bool is_owned;
	JSAtom atom = atom_of_string(ctx, key, &is_owned);
	duk_bool_t deleted = del_prop_atom(ctx, obj_idx, atom);
	if (is_owned) {
		JS_FreeAtom(ctx->js, atom);
	}
	return deleted;
}

duk_bool_t duk_del_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx)
{
	JSAtom atom = JS_NewAtomUInt32(ctx->js, arr_idx);
	duk_bool_t deleted = del_prop_atom(ctx, obj_idx, atom);
	JS_FreeAtom(ctx->js, atom);
	return deleted;
}

duk_bool_t duk_has_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, obj_idx)]);
	JSAtom key = atom_of(ctx, value_at(ctx, -1));
	int has;
	duk_pop(ctx);
	if (!JS_IsObject(object)) {
		JS_FreeAtom(ctx->js, key);
		JS_FreeValue(ctx->js, object);
		duk_error(ctx, DUK_ERR_TYPE_ERROR, "has_prop on a value that isn't an object");
	}
	has = JS_HasProperty(ctx->js, object, key);
	JS_FreeAtom(ctx->js, key);
	JS_FreeValue(ctx->js, object);
	return checked_int(ctx, has) != 0;
}

/* Stack: ... key [value] [getter] [setter], as flags say */
void duk_def_prop(duk_context *ctx, duk_idx_t obj_idx, duk_uint_t flags)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, obj_idx)]);
	int count = 1 + ((flags & DUK_DEFPROP_HAVE_VALUE) != 0) + ((flags & DUK_DEFPROP_HAVE_GETTER) != 0)
		+ ((flags & DUK_DEFPROP_HAVE_SETTER) != 0);
	duk_idx_t at = -count;
	JSAtom key = atom_of(ctx, value_at(ctx, at++));
	JSValueConst value = JS_UNDEFINED;
	JSValueConst getter = JS_UNDEFINED;
	JSValueConst setter = JS_UNDEFINED;
	int js_flags = 0;
	int result;
	if (flags & DUK_DEFPROP_HAVE_VALUE) {
		value = value_at(ctx, at++);
		js_flags |= JS_PROP_HAS_VALUE;
	}
	if (flags & DUK_DEFPROP_HAVE_GETTER) {
		getter = value_at(ctx, at++);
		js_flags |= JS_PROP_HAS_GET;
	}
	if (flags & DUK_DEFPROP_HAVE_SETTER) {
		setter = value_at(ctx, at++);
		js_flags |= JS_PROP_HAS_SET;
	}
	if (flags & DUK_DEFPROP_HAVE_WRITABLE) {
		js_flags |= JS_PROP_HAS_WRITABLE | ((flags & DUK_DEFPROP_WRITABLE) ? JS_PROP_WRITABLE : 0);
	}
	if (flags & DUK_DEFPROP_HAVE_ENUMERABLE) {
		js_flags |= JS_PROP_HAS_ENUMERABLE | ((flags & DUK_DEFPROP_ENUMERABLE) ? JS_PROP_ENUMERABLE : 0);
	}
	if (flags & DUK_DEFPROP_HAVE_CONFIGURABLE) {
		js_flags |= JS_PROP_HAS_CONFIGURABLE
			| ((flags & DUK_DEFPROP_CONFIGURABLE) ? JS_PROP_CONFIGURABLE : 0);
	}
	if (is_hidden_atom(ctx->heap, key) && (flags & DUK_DEFPROP_HAVE_VALUE)) {
		note_hidden_pointer(ctx, object, key, value);
	}
	result = JS_DefineProperty(ctx->js, object, key, value, getter, setter, js_flags | JS_PROP_THROW);
	JS_FreeAtom(ctx->js, key);
	JS_FreeValue(ctx->js, object);
	duk_pop_n(ctx, count);
	checked_int(ctx, result);
}

duk_bool_t duk_get_global_string(duk_context *ctx, const char *key)
{
	bool is_owned;
	JSAtom atom = atom_of_string(ctx, key, &is_owned);
	JSValue global = JS_DupValue(ctx->js, ctx->global);
	duk_bool_t exists = get_prop_atom(ctx, global, atom);
	JS_FreeValue(ctx->js, global);
	if (is_owned) {
		JS_FreeAtom(ctx->js, atom);
	}
	return exists;
}

duk_bool_t duk_put_global_string(duk_context *ctx, const char *key)
{
	bool is_owned;
	JSAtom atom = atom_of_string(ctx, key, &is_owned);
	JSValue value = JS_DupValue(ctx->js, value_at(ctx, -1));
	JSValue global = JS_DupValue(ctx->js, ctx->global);
	duk_pop(ctx);
	put_prop_atom(ctx, global, atom, value);
	JS_FreeValue(ctx->js, global);
	if (is_owned) {
		JS_FreeAtom(ctx->js, atom);
	}
	return 1;
}

void duk_get_prototype(duk_context *ctx, duk_idx_t idx)
{
	JSValue prototype = JS_GetPrototype(ctx->js, ctx->values[require_slot(ctx, idx)]);
	push(ctx, checked(ctx, prototype));
}

void duk_set_prototype(duk_context *ctx, duk_idx_t idx)
{
	JSValue object = JS_DupValue(ctx->js, ctx->values[require_slot(ctx, idx)]);
	JSValue prototype = JS_DupValue(ctx->js, value_at(ctx, -1));
	int result;
	duk_pop(ctx);
	result = JS_SetPrototype(ctx->js, object, prototype);
	JS_FreeValue(ctx->js, prototype);
	JS_FreeValue(ctx->js, object);
	checked_int(ctx, result);
}

/* The function on the top runs when the object is gone (a C function) */
void duk_set_finalizer(duk_context *ctx, duk_idx_t idx)
{
	JSValueConst object = ctx->values[require_slot(ctx, idx)];
	struct hidden_key *key = hidden_key(ctx, "\xFF" "c_function", 11);
	JSValue held = JS_GetProperty(ctx->js, value_at(ctx, -1), key->atom);
	duk_c_function function = (duk_c_function)(uintptr_t)pointer_of(held);
	JS_FreeValue(ctx->js, held);
	if (JS_GetClassID(object) == object_class && function != NULL) {
		struct object_extra *extra = static_cast<struct object_extra *>(JS_GetOpaque(object, object_class));
		if (extra == NULL) {
			extra = static_cast<struct object_extra *>(calloc(1, sizeof(*extra)));
			if (extra == NULL) {
				fatal(ctx, "out of memory");
			}
			JS_SetOpaque(object, extra);
		}
		extra->finalizer = function;
	}
	duk_pop(ctx);
}

/* -- Calls, compiling, errors ------------------------------------------------ */

/* Calls the value at func_slot with this and nargs arguments above it */
static JSValue call_slot(duk_context *ctx, duk_idx_t func_slot, JSValueConst this_value, int nargs)
{
	JSValueConst function = ctx->values[func_slot];
	struct duk_hthread *outer = ctx->heap->running;
	JSValue result;
	ctx->heap->running = ctx;
	if (JS_VALUE_GET_TAG(function) == JS_TAG_FUNCTION_BYTECODE) {
		result = JS_EvalFunction(ctx->js, JS_DupValue(ctx->js, function));
	} else {
		result = JS_Call(ctx->js, function, this_value, nargs, &ctx->values[ctx->top - nargs]);
	}
	ctx->heap->running = outer;
	return result;
}

/* A call; an error goes on to the caller's catch point */
static void call(duk_context *ctx, duk_idx_t nargs, bool has_this)
{
	duk_idx_t func_slot = ctx->top - nargs - (has_this ? 2 : 1);
	JSValue result;
	if (func_slot < ctx->bottom) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "calling with more arguments than the frame has");
	}
	begin_top_level(ctx);
	ctx->heap->depth++;
	result = call_slot(ctx, func_slot, has_this ? ctx->values[func_slot + 1] : JS_UNDEFINED, nargs);
	ctx->heap->depth--;
	pop_to(ctx, func_slot);
	if (JS_IsException(result)) {
		end_top_level(ctx);
		throw_pending(ctx);
	}
	push(ctx, result);
	end_top_level(ctx);
}

void duk_call(duk_context *ctx, duk_idx_t nargs)
{
	call(ctx, nargs, false);
}

/* new constructor(args): the constructor below its nargs arguments */
void duk_new(duk_context *ctx, duk_idx_t nargs)
{
	duk_idx_t func_slot = ctx->top - nargs - 1;
	JSValue result;
	if (func_slot < ctx->bottom) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "calling with more arguments than the frame has");
	}
	begin_top_level(ctx);
	ctx->heap->depth++;
	struct duk_hthread *outer = ctx->heap->running;
	ctx->heap->running = ctx;
	result = JS_CallConstructor(ctx->js, ctx->values[func_slot], nargs, &ctx->values[ctx->top - nargs]);
	ctx->heap->running = outer;
	ctx->heap->depth--;
	pop_to(ctx, func_slot);
	if (JS_IsException(result)) {
		end_top_level(ctx);
		throw_pending(ctx);
	}
	push(ctx, result);
	end_top_level(ctx);
}

void duk_call_method(duk_context *ctx, duk_idx_t nargs)
{
	call(ctx, nargs, true);
}

/* Protected calls: the exception, if any, is the result */
static duk_int_t protected_call(duk_context *ctx, duk_idx_t nargs, bool has_this)
{
	duk_idx_t func_slot = ctx->top - nargs - (has_this ? 2 : 1);
	JSValue result;
	if (func_slot < ctx->bottom) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "calling with more arguments than the frame has");
	}
	begin_top_level(ctx);
	ctx->heap->depth++;
	result = call_slot(ctx, func_slot, has_this ? ctx->values[func_slot + 1] : JS_UNDEFINED, nargs);
	ctx->heap->depth--;
	bool failed = JS_IsException(result);
	if (failed) {
		result = JS_GetException(ctx->js);
	}
	pop_to(ctx, func_slot);
	push(ctx, result);
	end_top_level(ctx);
	return failed ? DUK_EXEC_ERROR : DUK_EXEC_SUCCESS;
}

duk_int_t duk_pcall(duk_context *ctx, duk_idx_t nargs)
{
	return protected_call(ctx, nargs, false);
}

duk_int_t duk_pcall_method(duk_context *ctx, duk_idx_t nargs)
{
	return protected_call(ctx, nargs, true);
}

/* func sees the nargs values on the top as its frame; its nrets results
 * (or the error) replace them */
duk_int_t duk_safe_call(duk_context *ctx, duk_safe_call_function func, void *udata, duk_idx_t nargs,
	duk_idx_t nrets)
{
	duk_idx_t old_bottom = ctx->bottom;
	duk_idx_t frame = ctx->top - nargs;
	duk_int_t status = DUK_EXEC_SUCCESS;
	duk_ret_t returned = 0;
	duk_idx_t i;
	if (frame < ctx->bottom) {
		duk_error(ctx, DUK_ERR_RANGE_ERROR, "safe call with more arguments than the frame has");
	}
	begin_top_level(ctx);
	ctx->bottom = frame;
	ctx->heap->depth++;
	if (!run_caught(ctx, NULL, func, udata, &returned)) {
		status = DUK_EXEC_ERROR;
	} else if (returned < 0) {
		throw_code(ctx->js, -returned, "error in a safe call");
		status = DUK_EXEC_ERROR;
	}
	ctx->heap->depth--;
	ctx->bottom = old_bottom;
	if (status == DUK_EXEC_ERROR) {
		pop_to(ctx, frame);
		push(ctx, JS_GetException(ctx->js));
		for (i = 1; i < nrets; i++) {
			push(ctx, JS_UNDEFINED);
		}
	} else {
		/* the last returned values, padded or cut to nrets, where the frame began */
		duk_idx_t available = ctx->top - frame;
		duk_idx_t keep = returned < available ? returned : available;
		JSValue *results = static_cast<JSValue *>(calloc((size_t)(nrets > 0 ? nrets : 1), sizeof(JSValue)));
		if (results == NULL) {
			fatal(ctx, "out of memory");
		}
		for (i = 0; i < nrets; i++) {
			duk_idx_t from = ctx->top - keep + i;
			results[i] = i < keep ? JS_DupValue(ctx->js, ctx->values[from]) : JS_UNDEFINED;
		}
		pop_to(ctx, frame);
		for (i = 0; i < nrets; i++) {
			push(ctx, results[i]);
		}
		free(results);
	}
	end_top_level(ctx);
	return status;
}

/* Source text, NUL-terminated as QuickJS needs it */
static char *source_copy(duk_context *ctx, const char *prefix, const char *src, size_t len, const char *suffix)
{
	size_t prefix_length = strlen(prefix);
	size_t suffix_length = strlen(suffix);
	char *text = static_cast<char *>(malloc(prefix_length + len + suffix_length + 1));
	if (text == NULL) {
		fatal(ctx, "out of memory");
	}
	memcpy(text, prefix, prefix_length);
	memcpy(text + prefix_length, src, len);
	memcpy(text + prefix_length + len, suffix, suffix_length);
	text[prefix_length + len + suffix_length] = '\0';
	return text;
}

/* Compiles src (the file name on the top): a function to call */
static duk_int_t compile(duk_context *ctx, duk_uint_t flags, const char *src, size_t len)
{
	const char *filename = duk_safe_to_string(ctx, -1);
	char *text;
	JSValue compiled;
	if (flags & DUK_COMPILE_FUNCTION) {
		/* the source is a function expression: its value is the function */
		text = source_copy(ctx, "(", src, len, "\n)");
		compiled = JS_Eval(ctx->js, text, strlen(text), filename, JS_EVAL_TYPE_GLOBAL);
	} else {
		text = source_copy(ctx, "", src, len, "");
		compiled = JS_Eval(ctx->js, text, len, filename,
			JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY
				| ((flags & DUK_COMPILE_STRICT) ? JS_EVAL_FLAG_STRICT : 0));
	}
	free(text);
	duk_pop(ctx);
	if (JS_IsException(compiled)) {
		push(ctx, JS_GetException(ctx->js));
		return DUK_EXEC_ERROR;
	}
	push(ctx, compiled);
	return DUK_EXEC_SUCCESS;
}

duk_int_t duk_pcompile_lstring_filename(duk_context *ctx, duk_uint_t flags, const char *src, duk_size_t len)
{
	return compile(ctx, flags, src, len);
}

/* Stack: ... source filename */
duk_int_t duk_pcompile(duk_context *ctx, duk_uint_t flags)
{
	duk_size_t length = 0;
	const char *source;
	char *copy;
	duk_int_t result;
	duk_insert(ctx, -2);	/* ... filename source */
	source = duk_safe_to_lstring(ctx, -1, &length);
	copy = source_copy(ctx, "", source, length, "");
	duk_pop(ctx);		/* ... filename */
	result = compile(ctx, flags, copy, length);
	free(copy);
	return result;
}

duk_ret_t duk_error(duk_context *ctx, duk_errcode_t err_code, const char *fmt, ...)
{
	va_list args;
	char message[512];
	va_start(args, fmt);
	vsnprintf(message, sizeof(message), fmt, args);
	va_end(args);
	throw_code(ctx->js, err_code, message);
	throw_pending(ctx);
}

/* Throws the value on top of the stack */
duk_ret_t duk_throw(duk_context *ctx)
{
	duk_idx_t slot = require_slot(ctx, -1);
	JS_Throw(ctx->js, JS_DupValue(ctx->js, ctx->values[slot]));
	pop_to(ctx, slot);
	throw_pending(ctx);
}

duk_ret_t duk_generic_error(duk_context *ctx, const char *fmt, ...)
{
	va_list args;
	char message[512];
	va_start(args, fmt);
	vsnprintf(message, sizeof(message), fmt, args);
	va_end(args);
	throw_code(ctx->js, DUK_ERR_ERROR, message);
	throw_pending(ctx);
}

/* The JSON text at idx becomes its value; a SyntaxError if it isn't JSON */
void duk_json_decode(duk_context *ctx, duk_idx_t idx)
{
	duk_idx_t slot = require_slot(ctx, idx);
	size_t length = 0;
	const char *text = JS_ToCStringLen(ctx->js, &length, ctx->values[slot]);
	JSValue parsed;
	if (text == NULL) {
		throw_pending(ctx);
	}
	parsed = JS_ParseJSON(ctx->js, text, length, "<json>");
	JS_FreeCString(ctx->js, text);
	replace_slot(ctx, slot, checked(ctx, parsed));
}
