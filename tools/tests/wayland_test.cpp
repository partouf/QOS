// The Wayland server's protocol code (Src/user/wayland/protocol: wire.cpp
// and what tools/wayland_protocol.py generates from third_party/wayland):
// messages written and read back, the checks on what comes in, the typed
// handlers. The bytes are worked out by hand from the wire format.
#include "protocol.h"
#include "wire.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace wayland_test::detail {

namespace protocol = wayland::protocol;
namespace wire = wayland::wire;

int checks = 0;
int failures = 0;

void check(const char *name, const bool passed)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAIL %s\n", name);
	}
}

std::vector<std::byte> words(const std::initializer_list<std::uint32_t> values)
{
	std::vector<std::byte> bytes(values.size() * 4);
	std::memcpy(bytes.data(), std::data(values), bytes.size());
	return bytes;
}

// The words of a string as the wire has it: length with the NUL, padded
std::vector<std::uint32_t> string_words(const std::string_view text)
{
	std::vector<std::uint32_t> result{static_cast<std::uint32_t>(text.size() + 1)};
	std::vector<std::uint32_t> body((text.size() + 1 + 3) / 4, 0);
	std::memcpy(body.data(), text.data(), text.size());
	result.insert(result.end(), body.begin(), body.end());
	return result;
}

std::vector<std::byte> bytes_of(const std::vector<std::uint32_t> &values)
{
	std::vector<std::byte> bytes(values.size() * 4);
	std::memcpy(bytes.data(), values.data(), bytes.size());
	return bytes;
}

void test_header()
{
	const auto bytes = words({7, (12u << 16) | 3, 0x55});
	const auto message = wire::first_message(bytes);
	check("header: read", message && *message && (*message)->header.object == wire::ObjectId{7}
		&& (*message)->header.opcode == 3 && (*message)->header.size == 12 && (*message)->body.size() == 4);

	const auto partial = wire::first_message(std::span{bytes}.first(10));
	check("header: not all there", partial && !*partial);
	check("header: less than a header", wire::first_message(std::span{bytes}.first(4)) && !*wire::first_message(std::span{bytes}.first(4)));

	const auto small = words({7, (4u << 16) | 3});
	check("header: size below 8", !wire::first_message(small) && wire::first_message(small).error() == wire::WireError::BAD_SIZE);
	const auto odd = words({7, (10u << 16) | 3, 0});
	check("header: size not whole words", !wire::first_message(odd) && wire::first_message(odd).error() == wire::WireError::BAD_SIZE);
}

void test_fixed()
{
	check("fixed: 1", wire::fixed_from_int(1).raw == 256);
	check("fixed: -1", wire::fixed_from_int(-1).raw == -256);
	check("fixed: whole part of -0.5", wire::whole_part(wire::Fixed{-128}) == -1);
	check("fixed: whole part of 2.75", wire::whole_part(wire::Fixed{704}) == 2);
}

// wl_registry.global(name, interface, version), from the generated sender
void test_write_event()
{
	wire::Output out;
	check("write: global", protocol::wl_registry::events::global(out, wire::ObjectId{2}, 5, "wl_compositor", 6));
	std::vector<std::uint32_t> expected{2, 0, 5};
	const auto text = string_words("wl_compositor");
	expected.insert(expected.end(), text.begin(), text.end());
	expected.push_back(6);
	expected[1] = static_cast<std::uint32_t>(expected.size() * 4) << 16 | 0;	// opcode 0
	check("write: global's bytes", out.bytes == bytes_of(expected));
	check("write: no handles", out.handles.empty());

	// a string whose NUL fills the word exactly: "abc" is one word
	wire::Output exact;
	check("write: 3 characters", protocol::xdg_toplevel::requests::set_title(exact, wire::ObjectId{9}, "abc"));
	check("write: 3 characters' bytes", exact.bytes == bytes_of({9, (16u << 16) | 2, 4, 0x00636261}));
}

void test_write_failures()
{
	wire::Output out;
	check("write: first", protocol::wl_surface::requests::commit(out, wire::ObjectId{3}));
	const auto before = out.bytes;

	const std::string nul_inside{"a\0b", 3};
	check("write: a NUL in a string refused", !protocol::xdg_toplevel::requests::set_title(out, wire::ObjectId{9}, nul_inside));
	check("write: nothing of it left", out.bytes == before);

	const std::string long_title(wire::MOST_MESSAGE_BYTES, 'x');
	check("write: too large refused", !protocol::xdg_toplevel::requests::set_title(out, wire::ObjectId{9}, long_title));
	check("write: nothing of the large one left", out.bytes == before);

	const std::string one_word_too_many(wire::MOST_MESSAGE_BYTES - 12, 'x');
	check("write: one word too large refused", !protocol::xdg_toplevel::requests::set_title(out, wire::ObjectId{9}, one_word_too_many));
	check("write: nothing of that one left", out.bytes == before);

	const std::string largest(wire::MOST_MESSAGE_BYTES - 8 - 4 - 1, 'x');
	check("write: the largest message", protocol::xdg_toplevel::requests::set_title(out, wire::ObjectId{9}, largest));
	check("write: its size", out.bytes.size() == before.size() + wire::MOST_MESSAGE_BYTES);

	// a handle that can't go with its message goes back too
	wire::Output with_handle;
	check("write: keymap with a handle", protocol::wl_keyboard::events::keymap(with_handle, wire::ObjectId{4},
		protocol::wl_keyboard::KeymapFormat::XKB_V1, wire::Handle{77}, 1234));
	check("write: the handle beside the bytes", with_handle.handles.size() == 1 && with_handle.handles[0] == wire::Handle{77});
	check("write: keymap's bytes (no word for the handle)", with_handle.bytes == bytes_of({4, (16u << 16) | 0, 1, 1234}));
}

void test_decode()
{
	std::array<wire::Argument, protocol::MOST_ARGUMENTS> arguments{};

	// wl_registry.bind(name, untyped new_id): name, interface, version, id
	std::vector<std::uint32_t> bind{1};
	const auto text = string_words("wl_shm");
	bind.insert(bind.end(), text.begin(), text.end());
	bind.push_back(1);
	bind.push_back(5);
	const auto bind_bytes = bytes_of(bind);
	const auto used = wire::decode_request(protocol::wl_registry::interface, 0, bind_bytes, {}, arguments);
	check("decode: bind", used && *used == 0);
	check("decode: bind's values", arguments[0].value == 1 && arguments[1].text == "wl_shm" && arguments[1].version == 1
		&& arguments[1].value == 5);

	// wl_shm.create_pool(new_id, fd, size): the handle from beside
	const std::array handles{wire::Handle{40}, wire::Handle{41}};
	const auto pool = words({8, 4096});
	const auto pool_used = wire::decode_request(protocol::wl_shm::interface, 0, pool, handles, arguments);
	check("decode: create_pool takes one handle", pool_used && *pool_used == 1 && arguments[1].value == 40
		&& arguments[0].value == 8 && arguments[2].value == 4096);
	const auto no_handle = wire::decode_request(protocol::wl_shm::interface, 0, pool, {}, arguments);
	check("decode: create_pool without a handle", !no_handle && no_handle.error() == wire::WireError::MISSING_HANDLE);

	// wl_surface.attach(buffer nullable, x, y)
	const auto detach = words({0, 0xFFFFFFFF, 2});
	check("decode: attach a null buffer", wire::decode_request(protocol::wl_surface::interface, 1, detach, {}, arguments).has_value());
	check("decode: attach's x is -1", static_cast<std::int32_t>(arguments[1].value) == -1);

	// wl_surface.frame(new_id): never 0
	const auto frame_zero = words({0});
	const auto zero = wire::decode_request(protocol::wl_surface::interface, 3, frame_zero, {}, arguments);
	check("decode: a new id of 0", !zero && zero.error() == wire::WireError::NULL_NOT_ALLOWED);

	// wl_subcompositor.get_subsurface(id, surface, parent): parent may not be null
	const auto no_parent = words({9, 5, 0});
	const auto parent = wire::decode_request(protocol::wl_subcompositor::interface, 1, no_parent, {}, arguments);
	check("decode: a null object that may not be", !parent && parent.error() == wire::WireError::NULL_NOT_ALLOWED);

	// xdg_toplevel.set_title(string): not null, ends with its NUL
	const auto null_title = words({0});
	const auto null_result = wire::decode_request(protocol::xdg_toplevel::interface, 2, null_title, {}, arguments);
	check("decode: a null string that may not be", !null_result && null_result.error() == wire::WireError::NULL_NOT_ALLOWED);
	const auto no_nul = words({4, 0x64636261});
	const auto no_nul_result = wire::decode_request(protocol::xdg_toplevel::interface, 2, no_nul, {}, arguments);
	check("decode: a string without its NUL", !no_nul_result && no_nul_result.error() == wire::WireError::BAD_STRING);
	const auto too_long = words({9, 0x64636261});
	const auto too_long_result = wire::decode_request(protocol::xdg_toplevel::interface, 2, too_long, {}, arguments);
	check("decode: a string past the end", !too_long_result && too_long_result.error() == wire::WireError::SHORT_MESSAGE);
	const auto huge = words({0xFFFFFFFF, 0});
	const auto huge_result = wire::decode_request(protocol::xdg_toplevel::interface, 2, huge, {}, arguments);
	check("decode: a length near 2^32", !huge_result && huge_result.error() == wire::WireError::SHORT_MESSAGE);
	const auto title = bytes_of(string_words("hello"));
	check("decode: a title", wire::decode_request(protocol::xdg_toplevel::interface, 2, title, {}, arguments).has_value()
		&& arguments[0].text == "hello" && !arguments[0].is_null);

	// wl_data_offer.accept(serial, mime_type nullable)
	const auto accept_null = words({17, 0});
	check("decode: a nullable string's null", wire::decode_request(protocol::wl_data_offer::interface, 0, accept_null, {}, arguments).has_value()
		&& arguments[1].is_null);

	// sizes: too short, bytes left over
	const auto short_damage = words({1, 2, 3});
	const auto short_result = wire::decode_request(protocol::wl_surface::interface, 2, short_damage, {}, arguments);
	check("decode: arguments missing", !short_result && short_result.error() == wire::WireError::SHORT_MESSAGE);
	const auto long_commit = words({1});
	const auto long_result = wire::decode_request(protocol::wl_surface::interface, 6, long_commit, {}, arguments);
	check("decode: bytes left over", !long_result && long_result.error() == wire::WireError::LONG_MESSAGE);

	// an opcode the interface hasn't, and too few Arguments
	const auto unknown = wire::decode_request(protocol::wl_surface::interface, 200, {}, {}, arguments);
	check("decode: unknown opcode", !unknown && unknown.error() == wire::WireError::UNKNOWN_OPCODE);
	std::array<wire::Argument, 1> one{};
	const auto no_room = wire::decode_request(protocol::wl_surface::interface, 2, words({1, 2, 3, 4}), {}, one);
	check("decode: no room", !no_room && no_room.error() == wire::WireError::NO_ROOM);

	// an array: xdg_toplevel.configure(width, height, states)
	const auto configure = words({640, 480, 8, 1, 4});
	check("decode: configure's states", wire::decode_event(protocol::xdg_toplevel::interface, 0, configure, {}, arguments).has_value()
		&& arguments[2].array.size() == 8);
	const auto odd_array = words({640, 480, 5, 1});
	const auto odd_result = wire::decode_event(protocol::xdg_toplevel::interface, 0, odd_array, {}, arguments);
	check("decode: an array's padding missing", !odd_result && odd_result.error() == wire::WireError::SHORT_MESSAGE);
}

// What a server's surface does with the requests it gets
class Surface final : public protocol::wl_surface::RequestHandler {
public:
	std::string calls;

protected:
	void destroy(wire::ObjectId) override { calls += "destroy;"; }
	void attach(wire::ObjectId self, wire::ObjectId buffer, std::int32_t x, std::int32_t y) override
	{
		calls += "attach " + std::to_string(static_cast<std::uint32_t>(self)) + " " + std::to_string(static_cast<std::uint32_t>(buffer))
			+ " " + std::to_string(x) + " " + std::to_string(y) + ";";
	}
	void damage(wire::ObjectId, std::int32_t, std::int32_t, std::int32_t, std::int32_t) override { calls += "damage;"; }
	void frame(wire::ObjectId, wire::ObjectId callback) override
	{
		calls += "frame " + std::to_string(static_cast<std::uint32_t>(callback)) + ";";
	}
	void set_opaque_region(wire::ObjectId, wire::ObjectId) override { calls += "opaque;"; }
	void set_input_region(wire::ObjectId, wire::ObjectId) override { calls += "input;"; }
	void commit(wire::ObjectId) override { calls += "commit;"; }
	void set_buffer_transform(wire::ObjectId, protocol::wl_output::Transform transform) override
	{
		calls += transform == protocol::wl_output::Transform::FLIPPED_90 ? "transform flipped 90;" : "transform other;";
	}
	void set_buffer_scale(wire::ObjectId, std::int32_t) override { calls += "scale;"; }
	void damage_buffer(wire::ObjectId, std::int32_t, std::int32_t, std::int32_t, std::int32_t) override { calls += "damage_buffer;"; }
	void offset(wire::ObjectId, std::int32_t, std::int32_t) override { calls += "offset;"; }
};

// A client's side: messages written by the generated requests, taken apart
// and handed to a handler as the server will
void test_round_trip()
{
	wire::Output out;
	check("round trip: attach", protocol::wl_surface::requests::attach(out, wire::ObjectId{3}, wire::ObjectId{12}, -5, 7));
	check("round trip: frame", protocol::wl_surface::requests::frame(out, wire::ObjectId{3}, wire::ObjectId{13}));
	check("round trip: transform", protocol::wl_surface::requests::set_buffer_transform(out, wire::ObjectId{3},
		protocol::wl_output::Transform::FLIPPED_90));
	check("round trip: commit", protocol::wl_surface::requests::commit(out, wire::ObjectId{3}));

	Surface surface;
	std::array<wire::Argument, protocol::MOST_ARGUMENTS> arguments{};
	std::span<const std::byte> left{out.bytes};
	int count = 0;
	while (true) {
		const auto message = wire::first_message(left);
		if (!message || !*message) {
			check("round trip: ends on a whole message", message && left.empty());
			break;
		}
		const auto &[header, body] = **message;
		const auto used = wire::decode_request(protocol::wl_surface::interface, header.opcode, body, {}, arguments);
		check("round trip: decoded", used.has_value());
		surface.receive_request(header.object, header.opcode, arguments);
		left = left.subspan(header.size);
		++count;
	}
	check("round trip: four messages", count == 4);
	check("round trip: the calls", surface.calls == "attach 3 12 -5 7;frame 13;transform flipped 90;commit;");
}

// The tables: what the generator read
void test_tables()
{
	const auto &surface = protocol::wl_surface::interface;
	check("tables: wl_surface", surface.name == "wl_surface" && surface.version == 6);
	check("tables: wl_surface's requests", surface.requests.size() == 11 && surface.requests[0].name == "destroy"
		&& surface.requests[0].is_destructor && surface.requests[10].name == "offset" && surface.requests[10].since == 5);
	check("tables: frame makes a wl_callback", surface.requests[3].arguments[0].type == wire::ArgumentType::NEW_ID
		&& surface.requests[3].arguments[0].interface == &protocol::wl_callback::interface);
	check("tables: bind's new_id has no interface",
		protocol::wl_registry::interface.requests[0].arguments[1].interface == nullptr);
	check("tables: xdg_wm_base", protocol::xdg_wm_base::interface.version == 7);
	check("tables: wl_shm formats", static_cast<std::uint32_t>(protocol::wl_shm::Format::ARGB8888) == 0
		&& static_cast<std::uint32_t>(protocol::wl_shm::Format::XRGB8888) == 1
		&& static_cast<std::uint32_t>(protocol::wl_shm::Format::XBGR8888) == 0x34324258);
	check("tables: an entry starting with a digit", static_cast<std::uint32_t>(protocol::wl_output::Transform::TRANSFORM_90) == 1);
	check("tables: the most arguments", protocol::MOST_ARGUMENTS == 8);
}

} // namespace wayland_test::detail

int main()
{
	namespace detail = wayland_test::detail;
	detail::test_header();
	detail::test_fixed();
	detail::test_write_event();
	detail::test_write_failures();
	detail::test_decode();
	detail::test_round_trip();
	detail::test_tables();
	std::printf("wayland: %d checks, %d failed\n", detail::checks, detail::failures);
	return detail::failures;
}
