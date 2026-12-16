#pragma once
// An HD Audio controller: its reset, commands to the sound chips (codecs)
// behind it, and one stream of samples it fetches from memory in a circle.
// The numbers are the specification's (High Definition Audio 1.0a).

#include <cstdint>
#include <optional>

namespace hdaudio {

// DMA memory, seen by the processor and by the device. Some of these
// controllers don't look into the processor's caches.
struct Shared {
	std::uintptr_t address;
	std::uint32_t physical;
	std::uint32_t size;
};
std::optional<Shared> allocate_shared(std::uint32_t size);
// What the processor wrote there into memory, or what it has of it in its
// caches dropped, so it reads what the device wrote
void sync(std::uintptr_t address, std::uint32_t size);

// No member initialisers: in tables that are zero, in .bss
class Controller {
public:
	// The registers at mapped: reset it and find its codecs; false if it
	// doesn't come up
	bool start(std::uintptr_t mapped);

	// Bit n: there is a codec n
	std::uint32_t codecs() const { return codecs_; }

	// A command word to a codec, and its answer; nothing if none comes
	std::optional<std::uint32_t> ask(std::uint32_t command);

	// Samples from buffer over and over, as stream STREAM, in format (as a
	// codec's converter takes it); false if it has no output stream
	static constexpr std::uint32_t STREAM = 1;
	bool play(const Shared &buffer, std::uint16_t format);
	void stop();

	// Where in the buffer it is
	std::uint32_t position() const;

private:
	std::uint8_t read8(std::uint32_t offset) const;
	std::uint16_t read16(std::uint32_t offset) const;
	std::uint32_t read32(std::uint32_t offset) const;
	void write8(std::uint32_t offset, std::uint8_t value) const;
	void write16(std::uint32_t offset, std::uint16_t value) const;
	void write32(std::uint32_t offset, std::uint32_t value) const;
	template <typename IsDone>
	bool wait_until(IsDone is_done) const;
	bool start_commands();

	std::uintptr_t registers_;
	std::uint32_t codecs_;
	Shared commands_;	// the ring of commands, then (at half a page) that of answers
	std::uint32_t command_entries_;
	std::uint32_t answer_entries_;
	std::uint32_t answers_read_;
	Shared pieces_;		// the list of the buffer's pieces
	std::uint32_t stream_;	// its registers' offset
};

} // namespace hdaudio
