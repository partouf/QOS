/* NetSurf on QOS: TextDecoder and TextEncoder (the Encoding Standard,
 * https://encoding.spec.whatwg.org/) for TextDecoder.bnd and
 * TextEncoder.bnd (in ports/netsurf): TextDecoder decodes UTF-8, UTF-16LE
 * and UTF-16BE (Monaco builds its HTML as UTF-16 code units), TextEncoder
 * encodes UTF-8, as the standard has it. Copied to
 * content/handlers/javascript/duktape by ports/netsurf.sh. A label of
 * another encoding is a RangeError. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include <new>

/* NetSurf's and its libraries' headers are C */
extern "C" {
#include <dom/dom.h>

#include "javascript/duktape/duktape.h"
#include "duktape/binding.h"
#include "duktape/private.h"
#include "javascript/duktape/dukky.h"
}

namespace encoding {

constexpr uint32_t REPLACEMENT = 0xFFFD;
constexpr uint32_t BYTE_ORDER_MARK = 0xFEFF;

enum class Encoding { UTF8, UTF16LE, UTF16BE };

struct Label {
	const char *label;
	Encoding encoding;
};

/* The Encoding Standard's labels of the encodings here */
const Label LABELS[] = {
	{"unicode-1-1-utf-8", Encoding::UTF8}, {"unicode11utf8", Encoding::UTF8},
	{"unicode20utf8", Encoding::UTF8}, {"utf-8", Encoding::UTF8}, {"utf8", Encoding::UTF8},
	{"x-unicode20utf8", Encoding::UTF8},
	{"unicodefffe", Encoding::UTF16BE}, {"utf-16be", Encoding::UTF16BE},
	{"csunicode", Encoding::UTF16LE}, {"iso-10646-ucs-2", Encoding::UTF16LE}, {"ucs-2", Encoding::UTF16LE},
	{"unicode", Encoding::UTF16LE}, {"unicodefeff", Encoding::UTF16LE}, {"utf-16", Encoding::UTF16LE},
	{"utf-16le", Encoding::UTF16LE},
};

static const char *name_of(Encoding encoding)
{
	return encoding == Encoding::UTF16LE ? "utf-16le" : encoding == Encoding::UTF16BE ? "utf-16be" : "utf-8";
}

/* Bytes being made, growing on the heap; freed with release() (no
 * destructor: Duktape's errors leave frames with longjmp) */
struct Bytes {
	uint8_t *data = nullptr;
	size_t length = 0;
	size_t capacity = 0;
	bool has_failed = false;

	void release()
	{
		free(data);
		data = nullptr;
		length = 0;
		capacity = 0;
	}

	void add(const uint8_t *bytes, size_t count)
	{
		if (has_failed) {
			return;
		}
		if (length + count > capacity) {
			size_t next = std::max<size_t>({64, capacity * 2, length + count});
			auto grown = static_cast<uint8_t *>(realloc(data, next));
			if (grown == nullptr) {
				has_failed = true;
				return;
			}
			data = grown;
			capacity = next;
		}
		memcpy(data + length, bytes, count);
		length += count;
	}

	void add_code_point(uint32_t code)
	{
		uint8_t bytes[4];
		size_t count;
		if (code < 0x80) {
			bytes[0] = static_cast<uint8_t>(code);
			count = 1;
		} else if (code < 0x800) {
			bytes[0] = static_cast<uint8_t>(0xC0 | (code >> 6));
			bytes[1] = static_cast<uint8_t>(0x80 | (code & 0x3F));
			count = 2;
		} else if (code < 0x10000) {
			bytes[0] = static_cast<uint8_t>(0xE0 | (code >> 12));
			bytes[1] = static_cast<uint8_t>(0x80 | ((code >> 6) & 0x3F));
			bytes[2] = static_cast<uint8_t>(0x80 | (code & 0x3F));
			count = 3;
		} else {
			bytes[0] = static_cast<uint8_t>(0xF0 | (code >> 18));
			bytes[1] = static_cast<uint8_t>(0x80 | ((code >> 12) & 0x3F));
			bytes[2] = static_cast<uint8_t>(0x80 | ((code >> 6) & 0x3F));
			bytes[3] = static_cast<uint8_t>(0x80 | (code & 0x3F));
			count = 4;
		}
		add(bytes, count);
	}
};

/* The Encoding Standard's UTF-8 decoder, a byte at a time */
struct Utf8Decoder {
	uint32_t code_point = 0;
	int bytes_seen = 0;
	int bytes_needed = 0;
	uint8_t lower = 0x80;
	uint8_t upper = 0xBF;

	enum class Result { CONTINUE, CODE_POINT, ERROR, ERROR_AGAIN };

	void reset()
	{
		code_point = 0;
		bytes_seen = 0;
		bytes_needed = 0;
		lower = 0x80;
		upper = 0xBF;
	}

	/* ERROR_AGAIN: an error, and the byte is to be read again */
	Result step(uint8_t byte, uint32_t &out)
	{
		if (bytes_needed == 0) {
			if (byte <= 0x7F) {
				out = byte;
				return Result::CODE_POINT;
			}
			if (byte >= 0xC2 && byte <= 0xDF) {
				bytes_needed = 1;
				code_point = byte & 0x1F;
			} else if (byte >= 0xE0 && byte <= 0xEF) {
				if (byte == 0xE0) {
					lower = 0xA0;
				}
				if (byte == 0xED) {
					upper = 0x9F;
				}
				bytes_needed = 2;
				code_point = byte & 0x0F;
			} else if (byte >= 0xF0 && byte <= 0xF4) {
				if (byte == 0xF0) {
					lower = 0x90;
				}
				if (byte == 0xF4) {
					upper = 0x8F;
				}
				bytes_needed = 3;
				code_point = byte & 0x07;
			} else {
				return Result::ERROR;
			}
			return Result::CONTINUE;
		}
		if (byte < lower || byte > upper) {
			reset();
			return Result::ERROR_AGAIN;
		}
		lower = 0x80;
		upper = 0xBF;
		code_point = (code_point << 6) | (byte & 0x3F);
		bytes_seen++;
		if (bytes_seen != bytes_needed) {
			return Result::CONTINUE;
		}
		out = code_point;
		reset();
		return Result::CODE_POINT;
	}

	/* The end of the input: an error if a sequence is not finished */
	bool is_unfinished()
	{
		bool is_open = bytes_needed != 0;
		reset();
		return is_open;
	}
};

/* The Encoding Standard's shared UTF-16 decoder, a byte at a time */
struct Utf16Decoder {
	bool is_big_endian = false;
	int lead_byte = -1;
	int lead_surrogate = -1;

	using Result = Utf8Decoder::Result;

	void reset()
	{
		lead_byte = -1;
		lead_surrogate = -1;
	}

	Result step(uint8_t byte, uint32_t &out)
	{
		if (lead_byte < 0) {
			lead_byte = byte;
			return Result::CONTINUE;
		}
		const uint32_t unit = is_big_endian ? (static_cast<uint32_t>(lead_byte) << 8) + byte
			: (static_cast<uint32_t>(byte) << 8) + static_cast<uint32_t>(lead_byte);
		lead_byte = -1;
		if (lead_surrogate >= 0) {
			const auto lead = static_cast<uint32_t>(lead_surrogate);
			lead_surrogate = -1;
			if (unit >= 0xDC00 && unit <= 0xDFFF) {
				out = 0x10000 + ((lead - 0xD800) << 10) + (unit - 0xDC00);
				return Result::CODE_POINT;
			}
			/* an error, and this code unit again: keep it as the
			 * pending byte pair (the caller reads this byte again) */
			lead_byte = is_big_endian ? static_cast<int>(unit >> 8) : static_cast<int>(unit & 0xFF);
			return Result::ERROR_AGAIN;
		}
		if (unit >= 0xD800 && unit <= 0xDBFF) {
			lead_surrogate = static_cast<int>(unit);
			return Result::CONTINUE;
		}
		if (unit >= 0xDC00 && unit <= 0xDFFF) {
			return Result::ERROR;
		}
		out = unit;
		return Result::CODE_POINT;
	}

	bool is_unfinished()
	{
		bool is_open = lead_byte >= 0 || lead_surrogate >= 0;
		reset();
		return is_open;
	}
};

struct TextDecoder {
	Encoding encoding = Encoding::UTF8;
	Utf8Decoder decoder;
	Utf16Decoder utf16;
	bool is_fatal = false;
	bool is_ignoring_bom = false;
	bool is_not_flushing = false;	/* the last decode() was a stream's */
	bool has_bom_been_seen = false;
};

/* The UTF-8 of the string at idx (an empty one if it isn't given), as a
 * USVString: QuickJS gives a lone surrogate as 3 bytes (ED A0..BF xx),
 * they become U+FFFD */
static Bytes scalar_text(duk_context *ctx, duk_idx_t idx)
{
	Bytes bytes;
	duk_size_t length = 0;
	if (duk_get_top(ctx) <= idx || duk_is_undefined(ctx, idx)) {
		return bytes;
	}
	auto text = reinterpret_cast<const uint8_t *>(duk_safe_to_lstring(ctx, idx, &length));
	for (size_t at = 0; at < length;) {
		if (text[at] == 0xED && at + 2 < length && text[at + 1] >= 0xA0) {
			bytes.add_code_point(REPLACEMENT);
			at += 3;
			continue;
		}
		bytes.add(text + at, 1);
		at++;
	}
	return bytes;
}

/* The length of the UTF-8 sequence that starts with byte */
static size_t sequence_length(uint8_t byte)
{
	if (byte < 0x80) {
		return 1;
	}
	if (byte < 0xE0) {
		return 2;
	}
	if (byte < 0xF0) {
		return 3;
	}
	return 4;
}

/* The encoding of a label; false if it isn't one here */
static bool encoding_of_label(const char *label, size_t length, Encoding &encoding)
{
	/* ASCII whitespace around it goes, ASCII letters are compared in lower case */
	auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; };
	while (length > 0 && is_space(label[0])) {
		label++;
		length--;
	}
	while (length > 0 && is_space(label[length - 1])) {
		length--;
	}
	for (const Label &each : LABELS) {
		if (strlen(each.label) == length && strncasecmp(each.label, label, length) == 0) {
			encoding = each.encoding;
			return true;
		}
	}
	return false;
}

static bool option(duk_context *ctx, duk_idx_t options, const char *name)
{
	if (duk_get_top(ctx) <= options || !duk_is_object(ctx, options)) {
		return false;
	}
	duk_get_prop_string(ctx, options, name);
	bool value = duk_to_boolean(ctx, -1);
	duk_pop(ctx);
	return value;
}

static TextDecoder *decoder_of(void *decoder)
{
	return static_cast<TextDecoder *>(decoder);
}

/* The private data of the object on top of the stack */
template <typename Private>
Private *private_of(duk_context *ctx)
{
	duk_get_prop_string(ctx, -1, PRIVATE_MAGIC);
	auto priv = static_cast<Private *>(duk_get_pointer(ctx, -1));
	duk_pop(ctx);
	return priv;
}

}

/* -- TextDecoder ------------------------------------------------------- */

void *dukky_encoding_decoder_create(void)
{
	auto decoder = static_cast<encoding::TextDecoder *>(malloc(sizeof(encoding::TextDecoder)));
	if (decoder != nullptr) {
		new (decoder) encoding::TextDecoder();
	}
	return decoder;
}

void dukky_encoding_decoder_destroy(void *decoder)
{
	free(decoder);
}

/* new TextDecoder(label, options) */
duk_ret_t dukky_encoding_decoder_constructor(duk_context *ctx)
{
	bool is_fatal = encoding::option(ctx, 1, "fatal");
	bool is_ignoring_bom = encoding::option(ctx, 1, "ignoreBOM");
	encoding::Encoding encoding = encoding::Encoding::UTF8;
	if (duk_get_top(ctx) >= 1 && !duk_is_undefined(ctx, 0)) {
		duk_size_t length = 0;
		const char *label = duk_safe_to_lstring(ctx, 0, &length);
		if (!encoding::encoding_of_label(label, length, encoding)) {
			return duk_error(ctx, DUK_ERR_RANGE_ERROR,
				"TextDecoder: '%s' isn't supported (UTF-8 and UTF-16 only)", label);
		}
	}
	if (dukky_create_object(ctx, PROTO_NAME(TEXTDECODER), 0) != DUK_EXEC_SUCCESS) {
		return duk_error(ctx, DUK_ERR_ERROR, "TextDecoder couldn't be made");
	}
	auto priv = encoding::private_of<text_decoder_private_t>(ctx);
	encoding::TextDecoder *decoder = priv != nullptr ? encoding::decoder_of(priv->decoder) : nullptr;
	if (decoder == nullptr) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	decoder->is_fatal = is_fatal;
	decoder->is_ignoring_bom = is_ignoring_bom;
	decoder->encoding = encoding;
	decoder->utf16.is_big_endian = encoding == encoding::Encoding::UTF16BE;
	return 1;
}

duk_ret_t dukky_encoding_decoder_fatal(duk_context *ctx, void *decoder)
{
	duk_push_boolean(ctx, decoder != nullptr && encoding::decoder_of(decoder)->is_fatal);
	return 1;
}

duk_ret_t dukky_encoding_decoder_ignore_bom(duk_context *ctx, void *decoder)
{
	duk_push_boolean(ctx, decoder != nullptr && encoding::decoder_of(decoder)->is_ignoring_bom);
	return 1;
}

duk_ret_t dukky_encoding_name(duk_context *ctx)
{
	duk_push_string(ctx, "utf-8");
	return 1;
}

duk_ret_t dukky_encoding_decoder_name(duk_context *ctx, void *decoder)
{
	duk_push_string(ctx, encoding::name_of(decoder != nullptr ? encoding::decoder_of(decoder)->encoding
		: encoding::Encoding::UTF8));
	return 1;
}

/* decode(input, options) */
duk_ret_t dukky_encoding_decoder_decode(duk_context *ctx, void *pointer)
{
	encoding::TextDecoder *decoder = encoding::decoder_of(pointer);
	const uint8_t *input = nullptr;
	duk_size_t length = 0;
	if (decoder == nullptr) {
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	if (duk_get_top(ctx) >= 1 && !duk_is_undefined(ctx, 0)) {
		input = static_cast<const uint8_t *>(duk_get_buffer_data(ctx, 0, &length));
		if (input == nullptr) {
			return duk_error(ctx, DUK_ERR_TYPE_ERROR,
				"TextDecoder.decode: the input isn't an ArrayBuffer or a view of one");
		}
	}
	if (!decoder->is_not_flushing) {
		decoder->decoder.reset();
		decoder->utf16.reset();
		decoder->has_bom_been_seen = false;
	}
	const bool is_utf16 = decoder->encoding != encoding::Encoding::UTF8;
	decoder->is_not_flushing = encoding::option(ctx, 1, "stream");

	encoding::Bytes output;
	bool has_error = false;
	auto emit = [&](uint32_t code) {
		/* the byte order mark at the start goes, unless ignoreBOM */
		if (!decoder->has_bom_been_seen) {
			decoder->has_bom_been_seen = true;
			if (code == encoding::BYTE_ORDER_MARK && !decoder->is_ignoring_bom) {
				return;
			}
		}
		output.add_code_point(code);
	};
	for (size_t at = 0; at < length && !has_error;) {
		uint32_t code = 0;
		switch (is_utf16 ? decoder->utf16.step(input[at], code) : decoder->decoder.step(input[at], code)) {
		case encoding::Utf8Decoder::Result::CODE_POINT:
			emit(code);
			at++;
			break;
		case encoding::Utf8Decoder::Result::CONTINUE:
			at++;
			break;
		case encoding::Utf8Decoder::Result::ERROR:
			has_error = decoder->is_fatal;
			emit(encoding::REPLACEMENT);
			at++;
			break;
		case encoding::Utf8Decoder::Result::ERROR_AGAIN:
			has_error = decoder->is_fatal;
			emit(encoding::REPLACEMENT);
			break;
		}
	}
	if (!has_error && !decoder->is_not_flushing &&
		(is_utf16 ? decoder->utf16.is_unfinished() : decoder->decoder.is_unfinished())) {
		has_error = decoder->is_fatal;
		emit(encoding::REPLACEMENT);
	}
	if (has_error || output.has_failed) {
		bool is_memory = !has_error;
		output.release();
		decoder->decoder.reset();
		decoder->utf16.reset();
		decoder->is_not_flushing = false;
		if (is_memory) {
			return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
		}
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "TextDecoder: the data is not valid %s",
			encoding::name_of(decoder->encoding));
	}
	duk_push_lstring(ctx, output.length != 0 ? reinterpret_cast<const char *>(output.data) : "", output.length);
	output.release();
	return 1;
}

/* -- TextEncoder ------------------------------------------------------- */

/* new TextEncoder() */
duk_ret_t dukky_encoding_encoder_constructor(duk_context *ctx)
{
	if (dukky_create_object(ctx, PROTO_NAME(TEXTENCODER), 0) != DUK_EXEC_SUCCESS) {
		return duk_error(ctx, DUK_ERR_ERROR, "TextEncoder couldn't be made");
	}
	return 1;
}

/* encode(input): a Uint8Array of its UTF-8 */
duk_ret_t dukky_encoding_encoder_encode(duk_context *ctx)
{
	encoding::Bytes text = encoding::scalar_text(ctx, 0);
	if (text.has_failed) {
		text.release();
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	size_t length = text.length;
	void *bytes = duk_push_buffer(ctx, length, false);
	if (length != 0) {
		memcpy(bytes, text.data, length);
	}
	text.release();
	duk_push_buffer_object(ctx, -1, 0, length, DUK_BUFOBJ_UINT8ARRAY);
	return 1;
}

/* encodeInto(source, destination): as much of source's UTF-8 as fits in
 * destination, whole code points; {read (UTF-16 units), written} */
duk_ret_t dukky_encoding_encoder_encode_into(duk_context *ctx)
{
	duk_size_t capacity = 0;
	auto destination = static_cast<uint8_t *>(duk_get_buffer_data(ctx, 1, &capacity));
	if (duk_get_top(ctx) < 2 || destination == nullptr) {
		return duk_error(ctx, DUK_ERR_TYPE_ERROR, "TextEncoder.encodeInto: the destination isn't a Uint8Array");
	}
	encoding::Bytes text = encoding::scalar_text(ctx, 0);
	if (text.has_failed) {
		text.release();
		return duk_error(ctx, DUK_ERR_RANGE_ERROR, "out of memory");
	}
	size_t read = 0;
	size_t written = 0;
	for (size_t at = 0; at < text.length;) {
		size_t length = encoding::sequence_length(text.data[at]);
		if (written + length > capacity) {
			break;
		}
		memcpy(destination + written, text.data + at, length);
		written += length;
		at += length;
		read += length == 4 ? 2 : 1;	/* UTF-16 units */
	}
	text.release();
	duk_push_object(ctx);
	duk_push_number(ctx, static_cast<double>(read));
	duk_put_prop_string(ctx, -2, "read");
	duk_push_number(ctx, static_cast<double>(written));
	duk_put_prop_string(ctx, -2, "written");
	return 1;
}
