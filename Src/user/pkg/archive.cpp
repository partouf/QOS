// A package's archive unpacked (see archive.h)
#include "archive.h"
#include "files.h"
#include "tar_reader.h"

#include "bindist/sha256.h"

#include "qos/modules/fs.h"

#include <zlib.h>

#include <map>
#include <memory>
#include <span>
#include <vector>

namespace pkg::archive::detail {

constexpr std::size_t PIECE = 64 * 1024;		// read from /tmp, and inflated, at a time
constexpr std::size_t WRITE_PIECE = 256 * 1024;	// gathered before a write to the disk
constexpr std::string_view NEW_SUFFIX = ".pkgnew";

// Each file of the archive written beside its place and checked against the manifest
class Unpacker : public TarSink {
public:
	Unpacker(const Manifest &manifest, const Places &places)
		: places_{places}
	{
		for (const auto &file : manifest.files) {
			expected_.emplace(file.path, &file);
		}
	}

	~Unpacker() override
	{
		if (!is_committed_) {
			for (const auto &path : written_) {
				static_cast<void>(fs::remove(path));
			}
		}
	}

	bool begin_file(const std::string_view path, const std::uint64_t size) override
	{
		const auto found = expected_.find(std::string{path});
		if (found == expected_.end()) {
			return refuse(std::string{path} + ": not in the manifest");
		}
		if (found->second == nullptr) {
			return refuse(std::string{path} + ": twice in the archive");
		}
		if (found->second->size != size) {
			return refuse(std::string{path} + ": another size than the manifest's");
		}
		if (size >= fs::NO_SIZE) {
			return refuse(std::string{path} + ": bigger than a file can be (4GB)");
		}
		const auto place_of = places_.find(found->first);
		if (place_of == places_.end()) {
			return refuse(std::string{path} + ": no place for it");
		}
		current_ = found->second;
		found->second = nullptr;
		const auto &place = place_of->second;
		new_path_ = place + std::string{NEW_SUFFIX};
		if (!files::make_directories(files::directory_of(place))) {
			return refuse(place + ": its directory can't be made");
		}
		if ((fs::exists(new_path_) && !fs::remove(new_path_)) || !fs::create(new_path_)) {
			return refuse(new_path_ + ": can't be made");
		}
		written_.push_back(new_path_);
		digest_ = std::make_unique<bindist::Sha256>();
		offset_ = 0;
		pending_.clear();
		return true;
	}

	bool file_data(const std::span<const std::byte> bytes) override
	{
		digest_->add(bytes);
		pending_.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		return pending_.size() < WRITE_PIECE || write_pending();
	}

	bool end_file() override
	{
		if (!write_pending()) {
			return false;
		}
		if (digest_->finish() != current_->sha256) {
			return refuse(current_->path + ": its SHA-256 isn't the manifest's");
		}
		return true;
	}

	bool directory(std::string_view) override
	{
		return true;	// made with the files in it
	}

	// Every file arrived: renamed into place
	std::expected<void, std::string> commit()
	{
		for (const auto &[path, file] : expected_) {
			if (file != nullptr) {
				return std::unexpected(path + ": in the manifest, not in the archive");
			}
		}
		is_committed_ = true;
		for (const auto &new_path : written_) {
			const auto place = new_path.substr(0, new_path.size() - NEW_SUFFIX.size());
			if (!fs::rename(new_path, place)) {
				return std::unexpected(place + ": can't be put in place");
			}
		}
		return {};
	}

	const std::string &problem() const { return problem_; }

private:
	bool refuse(std::string why)
	{
		problem_ = std::move(why);
		return false;
	}

	bool write_pending()
	{
		std::size_t done = 0;
		while (done < pending_.size()) {
			const auto written = fs::write(new_path_, offset_, std::span<const char>{pending_}.subspan(done));
			if (written == 0 || written == fs::NO_SIZE) {
				return refuse(new_path_ + ": can't be written (no room?)");
			}
			offset_ += written;
			done += written;
		}
		pending_.clear();
		return true;
	}

	const Places &places_;
	std::map<std::string, const PackageFile *> expected_;	// nullptr once it arrived
	std::vector<std::string> written_;
	const PackageFile *current_ = nullptr;
	std::string new_path_;
	std::unique_ptr<bindist::Sha256> digest_;
	std::uint32_t offset_ = 0;
	std::string pending_;
	std::string problem_;
	bool is_committed_ = false;
};

struct InflateEnd {
	void operator()(z_stream *stream) const
	{
		inflateEnd(stream);
		delete stream;
	}
};

} // namespace pkg::archive::detail

namespace pkg::archive {

std::expected<void, std::string> unpack(const std::string_view archive_path, const Manifest &manifest, const Places &places)
{
	const auto size = fs::size(archive_path);
	if (size == fs::NO_SIZE) {
		return std::unexpected(std::string{archive_path} + ": no such file");
	}
	auto stream = std::unique_ptr<z_stream, detail::InflateEnd>{new z_stream{}};
	if (inflateInit2(stream.get(), 15 + 32) != Z_OK) {	// 15 + 32: a gzip (or zlib) header, found by inflate
		return std::unexpected("zlib can't be started");
	}
	detail::Unpacker unpacker{manifest, places};
	TarReader reader{unpacker};
	std::vector<char> input(detail::PIECE);
	std::vector<std::byte> output(detail::PIECE);
	std::uint32_t offset = 0;
	int status = Z_OK;
	while (status != Z_STREAM_END) {
		if (stream->avail_in == 0) {
			if (offset == size) {
				return std::unexpected("the archive ends inside its gzip stream");
			}
			const auto got = fs::read(archive_path, offset, input);
			if (got == 0 || got == fs::NO_SIZE) {
				return std::unexpected(std::string{archive_path} + ": can't be read");
			}
			offset += got;
			stream->next_in = reinterpret_cast<Bytef *>(input.data());
			stream->avail_in = got;
		}
		stream->next_out = reinterpret_cast<Bytef *>(output.data());
		stream->avail_out = static_cast<uInt>(output.size());
		status = inflate(stream.get(), Z_NO_FLUSH);
		if (status != Z_OK && status != Z_STREAM_END) {
			return std::unexpected(std::string{"not a gzip stream zlib can read ("} + (stream->msg ? stream->msg : "?") + ")");
		}
		const auto produced = output.size() - stream->avail_out;
		if (produced != 0 && !reader.add(std::span{output}.first(produced))) {
			return std::unexpected(unpacker.problem().empty() ? "tar: " + reader.error() : unpacker.problem());
		}
	}
	if (!reader.is_complete()) {
		return std::unexpected("the tar archive is cut short");
	}
	return unpacker.commit();
}

} // namespace pkg::archive
