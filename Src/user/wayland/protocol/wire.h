#pragma once

// Wayland's wire format, for both sides
// (https://wayland.freedesktop.org/docs/html/ch04.html#sect-Protocol-Wire-Format).
// A message is a header of two words (the object; then the size in bytes,
// header included, in the upper 16 bits and the opcode in the lower) and its
// arguments, each a whole number of 32-bit words in the machine's byte order.
// File descriptors don't travel in the bytes: here they are Handles, taken in
// order from a list beside the bytes (how that list travels is still open,
// Docs/Wayland.md). Plain C++: it includes nothing from QOS.
//
// What each message carries comes from the generated tables
// (protocol.h, tools/wayland_protocol.py): decode() checks a message against
// its MessageSpec and fills Arguments, which the generated handlers turn into
// typed calls; the generated senders write with MessageWriter.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace wayland::wire {

enum class ObjectId : std::uint32_t {
	NONE = 0,
};

// Ids from here on are made by the server, those below by the client
constexpr std::uint32_t FIRST_SERVER_ID = 0xFF000000;

// What stands for a file descriptor
enum class Handle : std::uint32_t {};

// A signed number with 8 bits after the point
struct Fixed {
	std::int32_t raw;
};

constexpr Fixed fixed_from_int(const std::int32_t whole)
{
	return Fixed{static_cast<std::int32_t>(static_cast<std::uint32_t>(whole) << 8)};
}

// Rounded towards minus infinity
constexpr std::int32_t whole_part(const Fixed number)
{
	return number.raw >> 8;
}

constexpr std::uint32_t HEADER_BYTES = 8;
// The size is 16 bits and a whole number of words
constexpr std::uint32_t MOST_MESSAGE_BYTES = 0xFFFC;

struct Header {
	ObjectId object;
	std::uint16_t opcode;
	std::uint16_t size;	// bytes, the header's included
};

struct Message {
	Header header;
	std::span<const std::byte> body;	// the arguments
};

enum class WireError : std::uint8_t {
	BAD_SIZE,		// a header's size below 8 or not a multiple of 4
	SHORT_MESSAGE,		// the arguments run past the message's end
	LONG_MESSAGE,		// bytes left after the last argument
	BAD_STRING,		// a string without its terminating NUL
	NULL_NOT_ALLOWED,	// a null string or object where the protocol has none
	MISSING_HANDLE,		// fewer handles than the message carries
	UNKNOWN_OPCODE,
	NO_ROOM,		// fewer Arguments than the message has
};

// The first message in bytes; nullopt if it isn't all there yet
[[nodiscard]] std::expected<std::optional<Message>, WireError> first_message(std::span<const std::byte> bytes);

enum class ArgumentType : std::uint8_t {
	INT,
	UINT,
	FIXED,
	STRING,
	OBJECT,
	NEW_ID,
	ARRAY,
	HANDLE,
};

struct Interface;

struct ArgumentSpec {
	ArgumentType type;
	bool is_nullable;		// STRING, OBJECT
	const Interface *interface;	// OBJECT, NEW_ID; nullptr: any (a NEW_ID then names it in the message)
};

struct MessageSpec {
	std::string_view name;
	std::uint32_t since;		// the first version of the interface with it
	bool is_destructor;
	std::span<const ArgumentSpec> arguments;
};

struct Interface {
	std::string_view name;
	std::uint32_t version;		// the newest this side knows
	std::span<const MessageSpec> requests;	// index: the opcode
	std::span<const MessageSpec> events;
};

// One decoded argument; what is filled depends on its ArgumentType
struct Argument {
	std::uint32_t value;		// INT, UINT, FIXED, OBJECT, NEW_ID: the word; HANDLE: the handle
	std::uint32_t version;		// NEW_ID without an interface in its spec
	std::string_view text;		// STRING (without its NUL); NEW_ID without an interface: the interface's name
	std::span<const std::byte> array;	// ARRAY
	bool is_null;			// STRING
};

// A NEW_ID whose interface the message names (wl_registry.bind)
struct NewObject {
	std::string_view interface;
	std::uint32_t version;
	ObjectId id;
};

// The arguments of a message's body after spec, its handles taken in order
// from handles -> how many handles it used
[[nodiscard]] std::expected<std::uint32_t, WireError> decode(const MessageSpec &spec, std::span<const std::byte> body,
	std::span<const Handle> handles, std::span<Argument> arguments);

// The same for a request or event of interface by its opcode
[[nodiscard]] std::expected<std::uint32_t, WireError> decode_request(const Interface &interface, std::uint16_t opcode,
	std::span<const std::byte> body, std::span<const Handle> handles, std::span<Argument> arguments);
[[nodiscard]] std::expected<std::uint32_t, WireError> decode_event(const Interface &interface, std::uint16_t opcode,
	std::span<const std::byte> body, std::span<const Handle> handles, std::span<Argument> arguments);

// What one side has to send
struct Output {
	std::vector<std::byte> bytes;
	std::vector<Handle> handles;
};

// Writes one message to the end of an Output; finish() completes it. A
// message that can't be sent leaves nothing behind.
class MessageWriter {
public:
	MessageWriter(Output &output, ObjectId object, std::uint16_t opcode);
	MessageWriter(const MessageWriter &) = delete;
	MessageWriter &operator=(const MessageWriter &) = delete;

	void put_int(std::int32_t number);
	void put_uint(std::uint32_t number);
	void put_fixed(Fixed number);
	void put_string(std::optional<std::string_view> text);	// nullopt: the null string
	void put_object(ObjectId object);
	void put_new_id(ObjectId object);
	void put_new_object(const NewObject &object);
	void put_array(std::span<const std::byte> bytes);
	void put_handle(Handle handle);

	// false if the message was larger than MOST_MESSAGE_BYTES or had a string
	// with a NUL in it: then it is taken out again
	[[nodiscard]] bool finish();

private:
	void put_word(std::uint32_t word);
	void put_bytes(std::span<const std::byte> bytes);

	Output &output_;
	std::size_t start_;
	std::size_t handles_start_;
	bool is_bad_ = false;
};

// What the generated handlers derive from: the side that receives a
// message calls it with the decoded arguments
class RequestReceiver {
public:
	virtual ~RequestReceiver() = default;
	virtual void receive_request(ObjectId self, std::uint16_t opcode, std::span<const Argument> arguments) = 0;
};

class EventReceiver {
public:
	virtual ~EventReceiver() = default;
	virtual void receive_event(ObjectId self, std::uint16_t opcode, std::span<const Argument> arguments) = 0;
};

} // namespace wayland::wire
