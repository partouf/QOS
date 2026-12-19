// Wayland's wire format (see wire.h)

#include "wire.h"

#include <cstring>

namespace wayland::wire::detail {

constexpr std::size_t WORD_BYTES = 4;

std::uint32_t read_word(const std::span<const std::byte> bytes, const std::size_t offset)
{
	std::uint32_t word;
	std::memcpy(&word, bytes.data() + offset, sizeof(word));
	return word;
}

constexpr std::size_t padded(const std::size_t bytes)
{
	return (bytes + WORD_BYTES - 1) & ~(WORD_BYTES - 1);
}

// Reads the arguments of a body, one after the other
class BodyReader {
public:
	explicit BodyReader(const std::span<const std::byte> body) : body_{body} {}

	std::expected<std::uint32_t, WireError> word()
	{
		if (body_.size() - offset_ < WORD_BYTES) {
			return std::unexpected{WireError::SHORT_MESSAGE};
		}
		const auto word = read_word(body_, offset_);
		offset_ += WORD_BYTES;
		return word;
	}

	// A length-prefixed run of bytes, padded to whole words
	std::expected<std::span<const std::byte>, WireError> bytes()
	{
		const auto length = word();
		if (!length) {
			return std::unexpected{length.error()};
		}
		if (*length > body_.size() - offset_ || padded(*length) > body_.size() - offset_) {
			return std::unexpected{WireError::SHORT_MESSAGE};
		}
		const auto bytes = body_.subspan(offset_, *length);
		offset_ += padded(*length);
		return bytes;
	}

	// The null string has length 0; any other ends with its NUL
	std::expected<std::optional<std::string_view>, WireError> string()
	{
		const auto bytes = this->bytes();
		if (!bytes) {
			return std::unexpected{bytes.error()};
		}
		if (bytes->empty()) {
			return std::nullopt;
		}
		if (bytes->back() != std::byte{0}) {
			return std::unexpected{WireError::BAD_STRING};
		}
		return std::string_view{reinterpret_cast<const char *>(bytes->data()), bytes->size() - 1};
	}

	bool is_at_end() const
	{
		return offset_ == body_.size();
	}

private:
	std::span<const std::byte> body_;
	std::size_t offset_ = 0;
};

std::expected<void, WireError> decode_one(const ArgumentSpec &spec, BodyReader &reader, std::span<const Handle> &handles,
	Argument &argument)
{
	switch (spec.type) {
	case ArgumentType::STRING: {
		const auto text = reader.string();
		if (!text) {
			return std::unexpected{text.error()};
		}
		if (!*text && !spec.is_nullable) {
			return std::unexpected{WireError::NULL_NOT_ALLOWED};
		}
		argument.is_null = !*text;
		argument.text = text->value_or(std::string_view{});
		return {};
	}
	case ArgumentType::ARRAY: {
		const auto bytes = reader.bytes();
		if (!bytes) {
			return std::unexpected{bytes.error()};
		}
		argument.array = *bytes;
		return {};
	}
	case ArgumentType::HANDLE:
		if (handles.empty()) {
			return std::unexpected{WireError::MISSING_HANDLE};
		}
		argument.value = static_cast<std::uint32_t>(handles.front());
		handles = handles.subspan(1);
		return {};
	case ArgumentType::NEW_ID:
		if (!spec.interface) {
			const auto name = reader.string();
			if (!name) {
				return std::unexpected{name.error()};
			}
			if (!*name) {
				return std::unexpected{WireError::NULL_NOT_ALLOWED};
			}
			argument.text = **name;
			const auto version = reader.word();
			if (!version) {
				return std::unexpected{version.error()};
			}
			argument.version = *version;
		}
		break;
	case ArgumentType::INT:
	case ArgumentType::UINT:
	case ArgumentType::FIXED:
	case ArgumentType::OBJECT:
		break;
	}
	const auto word = reader.word();
	if (!word) {
		return std::unexpected{word.error()};
	}
	const bool is_object = spec.type == ArgumentType::OBJECT || spec.type == ArgumentType::NEW_ID;
	const bool may_be_null = spec.type == ArgumentType::OBJECT && spec.is_nullable;
	if (is_object && *word == 0 && !may_be_null) {
		return std::unexpected{WireError::NULL_NOT_ALLOWED};
	}
	argument.value = *word;
	return {};
}

std::expected<std::uint32_t, WireError> decode_from(const std::span<const MessageSpec> messages, const std::uint16_t opcode,
	const std::span<const std::byte> body, const std::span<const Handle> handles, const std::span<Argument> arguments)
{
	if (opcode >= messages.size()) {
		return std::unexpected{WireError::UNKNOWN_OPCODE};
	}
	return decode(messages[opcode], body, handles, arguments);
}

} // namespace wayland::wire::detail

namespace wayland::wire {

std::expected<std::optional<Message>, WireError> first_message(const std::span<const std::byte> bytes)
{
	if (bytes.size() < HEADER_BYTES) {
		return std::nullopt;
	}
	const auto object = detail::read_word(bytes, 0);
	const auto size_and_opcode = detail::read_word(bytes, detail::WORD_BYTES);
	const auto size = static_cast<std::uint16_t>(size_and_opcode >> 16);
	if (size < HEADER_BYTES || size % detail::WORD_BYTES != 0) {
		return std::unexpected{WireError::BAD_SIZE};
	}
	if (bytes.size() < size) {
		return std::nullopt;
	}
	return Message{
		.header = {.object = ObjectId{object}, .opcode = static_cast<std::uint16_t>(size_and_opcode & 0xFFFF), .size = size},
		.body = bytes.subspan(HEADER_BYTES, size - HEADER_BYTES),
	};
}

std::expected<std::uint32_t, WireError> decode(const MessageSpec &spec, const std::span<const std::byte> body,
	const std::span<const Handle> handles, const std::span<Argument> arguments)
{
	if (arguments.size() < spec.arguments.size()) {
		return std::unexpected{WireError::NO_ROOM};
	}
	detail::BodyReader reader{body};
	auto handles_left = handles;
	for (std::size_t i = 0; i < spec.arguments.size(); ++i) {
		arguments[i] = Argument{};
		const auto done = detail::decode_one(spec.arguments[i], reader, handles_left, arguments[i]);
		if (!done) {
			return std::unexpected{done.error()};
		}
	}
	if (!reader.is_at_end()) {
		return std::unexpected{WireError::LONG_MESSAGE};
	}
	return static_cast<std::uint32_t>(handles.size() - handles_left.size());
}

std::expected<std::uint32_t, WireError> decode_request(const Interface &interface, const std::uint16_t opcode,
	const std::span<const std::byte> body, const std::span<const Handle> handles, const std::span<Argument> arguments)
{
	return detail::decode_from(interface.requests, opcode, body, handles, arguments);
}

std::expected<std::uint32_t, WireError> decode_event(const Interface &interface, const std::uint16_t opcode,
	const std::span<const std::byte> body, const std::span<const Handle> handles, const std::span<Argument> arguments)
{
	return detail::decode_from(interface.events, opcode, body, handles, arguments);
}

MessageWriter::MessageWriter(Output &output, const ObjectId object, const std::uint16_t opcode)
	: output_{output}, start_{output.bytes.size()}, handles_start_{output.handles.size()}
{
	put_word(static_cast<std::uint32_t>(object));
	put_word(opcode);	// the size comes in finish()
}

void MessageWriter::put_int(const std::int32_t number)
{
	put_word(static_cast<std::uint32_t>(number));
}

void MessageWriter::put_uint(const std::uint32_t number)
{
	put_word(number);
}

void MessageWriter::put_fixed(const Fixed number)
{
	put_word(static_cast<std::uint32_t>(number.raw));
}

void MessageWriter::put_string(const std::optional<std::string_view> text)
{
	if (!text) {
		put_word(0);
		return;
	}
	if (text->find('\0') != std::string_view::npos || text->size() >= MOST_MESSAGE_BYTES) {
		is_bad_ = true;
		return;
	}
	put_word(static_cast<std::uint32_t>(text->size() + 1));
	put_bytes(std::as_bytes(std::span{text->data(), text->size()}));
	output_.bytes.resize(output_.bytes.size() + detail::padded(text->size() + 1) - text->size(), std::byte{0});
}

void MessageWriter::put_object(const ObjectId object)
{
	put_word(static_cast<std::uint32_t>(object));
}

void MessageWriter::put_new_id(const ObjectId object)
{
	put_word(static_cast<std::uint32_t>(object));
}

void MessageWriter::put_new_object(const NewObject &object)
{
	put_string(object.interface);
	put_word(object.version);
	put_word(static_cast<std::uint32_t>(object.id));
}

void MessageWriter::put_array(const std::span<const std::byte> bytes)
{
	if (bytes.size() >= MOST_MESSAGE_BYTES) {
		is_bad_ = true;
		return;
	}
	put_word(static_cast<std::uint32_t>(bytes.size()));
	put_bytes(bytes);
	output_.bytes.resize(output_.bytes.size() + detail::padded(bytes.size()) - bytes.size(), std::byte{0});
}

void MessageWriter::put_handle(const Handle handle)
{
	output_.handles.push_back(handle);
}

bool MessageWriter::finish()
{
	const auto size = output_.bytes.size() - start_;
	if (is_bad_ || size > MOST_MESSAGE_BYTES) {
		output_.bytes.resize(start_);
		output_.handles.resize(handles_start_);
		return false;
	}
	const auto opcode = detail::read_word(output_.bytes, start_ + detail::WORD_BYTES);
	const auto size_and_opcode = static_cast<std::uint32_t>(size) << 16 | opcode;
	std::memcpy(output_.bytes.data() + start_ + detail::WORD_BYTES, &size_and_opcode, sizeof(size_and_opcode));
	return true;
}

void MessageWriter::put_word(const std::uint32_t word)
{
	put_bytes(std::as_bytes(std::span{&word, 1}));
}

void MessageWriter::put_bytes(const std::span<const std::byte> bytes)
{
	output_.bytes.insert(output_.bytes.end(), bytes.begin(), bytes.end());
}

} // namespace wayland::wire
