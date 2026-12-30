// Compressed streams (see decompressor.h)
#include "decompressor.h"

#include <lzma.h>
#include <zlib.h>
#include <zstd.h>

#include <string_view>
#include <utility>
#include <vector>

namespace pkg::ubuntu {

class Decompressor::Format {
public:
	virtual ~Format() = default;
	// input unpacked into sink; false if the stream is damaged or sink stopped it
	virtual bool add(std::span<const std::byte> input, const ByteSink &sink, std::string &error) = 0;
	virtual bool is_complete() const = 0;
};

} // namespace pkg::ubuntu

namespace pkg::ubuntu::detail {

using namespace std::literals;

constexpr std::string_view XZ_START = "\xFD\x37zXZ\0"sv;
constexpr std::string_view ZSTD_START = "\x28\xB5\x2F\xFD"sv;
constexpr std::string_view GZIP_START = "\x1F\x8B"sv;

constexpr std::size_t OUTPUT = 256 * 1024;
constexpr std::uint64_t MOST_MEMORY = 128 * 1024 * 1024;	// xz -9 takes 65MB, zstd's --ultra window 128MB

class Xz : public Decompressor::Format {
public:
	Xz() { is_good_ = lzma_stream_decoder(&stream_, MOST_MEMORY, LZMA_CONCATENATED) == LZMA_OK; }
	~Xz() override { lzma_end(&stream_); }
	Xz(const Xz &) = delete;
	Xz &operator=(const Xz &) = delete;

	bool add(const std::span<const std::byte> input, const ByteSink &sink, std::string &error) override
	{
		stream_.next_in = reinterpret_cast<const std::uint8_t *>(input.data());
		stream_.avail_in = input.size();
		do {
			stream_.next_out = reinterpret_cast<std::uint8_t *>(output_.data());
			stream_.avail_out = output_.size();
			const auto status = is_good_ ? lzma_code(&stream_, LZMA_RUN) : LZMA_PROG_ERROR;
			if (status != LZMA_OK && status != LZMA_BUF_ERROR) {
				error = "damaged xz data";
				return false;
			}
			if (!sink(std::span{output_}.first(output_.size() - stream_.avail_out))) {
				return false;
			}
		} while (stream_.avail_in != 0 || stream_.avail_out == 0);
		return true;
	}

	bool is_complete() const override
	{
		// with LZMA_CONCATENATED it says so only when told that nothing follows
		return is_good_ && lzma_code(&stream_, LZMA_FINISH) == LZMA_STREAM_END;
	}

private:
	mutable lzma_stream stream_ = LZMA_STREAM_INIT;
	std::vector<std::byte> output_ = std::vector<std::byte>(OUTPUT);
	bool is_good_ = false;
};

class Zstd : public Decompressor::Format {
public:
	Zstd() { ZSTD_DCtx_setParameter(context_, ZSTD_d_windowLogMax, 27); }
	~Zstd() override { ZSTD_freeDCtx(context_); }
	Zstd(const Zstd &) = delete;
	Zstd &operator=(const Zstd &) = delete;

	bool add(const std::span<const std::byte> input, const ByteSink &sink, std::string &error) override
	{
		ZSTD_inBuffer in{input.data(), input.size(), 0};
		bool is_full = false;
		while (in.pos < in.size || is_full) {
			ZSTD_outBuffer out{output_.data(), output_.size(), 0};
			const auto left = ZSTD_decompressStream(context_, &out, &in);
			if (ZSTD_isError(left) != 0) {
				error = "damaged zstd data ("s + ZSTD_getErrorName(left) + ")";
				return false;
			}
			is_complete_ = left == 0;
			is_full = out.pos == out.size;
			if (!sink(std::span{output_}.first(out.pos))) {
				return false;
			}
		}
		return true;
	}

	bool is_complete() const override { return is_complete_; }

private:
	ZSTD_DCtx *context_ = ZSTD_createDCtx();
	std::vector<std::byte> output_ = std::vector<std::byte>(OUTPUT);
	bool is_complete_ = false;
};

class Gzip : public Decompressor::Format {
public:
	Gzip() { is_good_ = inflateInit2(&stream_, 15 + 16) == Z_OK; }	// 16: with gzip's header
	~Gzip() override { inflateEnd(&stream_); }
	Gzip(const Gzip &) = delete;
	Gzip &operator=(const Gzip &) = delete;

	bool add(const std::span<const std::byte> input, const ByteSink &sink, std::string &error) override
	{
		stream_.next_in = reinterpret_cast<Bytef *>(const_cast<std::byte *>(input.data()));
		stream_.avail_in = static_cast<uInt>(input.size());
		do {
			stream_.next_out = reinterpret_cast<Bytef *>(output_.data());
			stream_.avail_out = static_cast<uInt>(output_.size());
			const auto status = is_good_ && !is_complete_ ? inflate(&stream_, Z_NO_FLUSH) : Z_DATA_ERROR;
			if (status != Z_OK && status != Z_STREAM_END && status != Z_BUF_ERROR) {
				error = "damaged gzip data";
				return false;
			}
			is_complete_ = status == Z_STREAM_END;
			if (!sink(std::span{output_}.first(output_.size() - stream_.avail_out))) {
				return false;
			}
		} while (stream_.avail_in != 0 || (stream_.avail_out == 0 && !is_complete_));
		return true;
	}

	bool is_complete() const override { return is_complete_; }

private:
	z_stream stream_{};
	std::vector<std::byte> output_ = std::vector<std::byte>(OUTPUT);
	bool is_good_ = false;
	bool is_complete_ = false;
};

} // namespace pkg::ubuntu::detail

namespace pkg::ubuntu {

Decompressor::Decompressor(ByteSink sink)
	: sink_{std::move(sink)}
{
}

Decompressor::~Decompressor() = default;

bool Decompressor::add(const std::span<const std::byte> bytes)
{
	if (!error_.empty()) {
		return false;
	}
	if (format_ != nullptr) {
		return format_->add(bytes, sink_, error_);
	}
	start_.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
	if (start_.size() < detail::XZ_START.size()) {
		return true;
	}
	if (start_.starts_with(detail::XZ_START)) {
		format_ = std::make_unique<detail::Xz>();
	} else if (start_.starts_with(detail::ZSTD_START)) {
		format_ = std::make_unique<detail::Zstd>();
	} else if (start_.starts_with(detail::GZIP_START)) {
		format_ = std::make_unique<detail::Gzip>();
	} else {
		error_ = "neither xz, zstd nor gzip";
		return false;
	}
	const auto start = std::exchange(start_, {});
	return format_->add(std::as_bytes(std::span{start}), sink_, error_);
}

bool Decompressor::is_complete() const
{
	return format_ != nullptr && error_.empty() && format_->is_complete();
}

} // namespace pkg::ubuntu
