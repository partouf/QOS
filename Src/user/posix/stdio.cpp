// <stdio.h> for programs (Src/user/include/stdio.h), on top of the module
// fs (files) and the runtime's standard streams (stdin, stdout, stderr).
//
// A file FILE keeps its path, its position and one buffer of BUFSIZ bytes
// of the file: bytes read ahead, or bytes written and not yet handed to
// fs::write (fs is stateless: every call names the path). The standard
// streams go through qos::runtime::stream::in()/out()/err(), which do their
// own buffering (stdout by line, stderr not at all), so printing through
// FILE and through qos::runtime::print mixes in order.
//
// At most FOPEN_MAX files open at once (a table here, no heap). The exit
// of the program flushes them (the runtime calls qos_posix_flush_files).
#include <errno.h>
#include <stdio.h>

#include "qos/modules/fs.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <span>
#include <string_view>

// The FILE the header leaves opaque (glibc's tag name)
struct _IO_FILE {
	enum class Kind : std::uint8_t {
		FREE,		// a slot for fopen
		STANDARD,	// stdin, stdout, stderr: channel
		PATH,		// a file: path
	};
	enum class Buffer : std::uint8_t {
		EMPTY,
		READING,	// [buffer_start, buffer_start + buffer_used) as read from the file
		WRITING,	// [buffer_start, buffer_start + buffer_used) to be written there
	};

	Kind kind = Kind::FREE;
	std::uint8_t channel = 0;
	bool can_read = false;
	bool can_write = false;
	bool append = false;	// every write at the end
	bool at_end = false;	// feof
	bool has_error = false;	// ferror
	bool has_pushed_back = false;	// ungetc
	unsigned char pushed_back = 0;
	std::uint32_t position = 0;	// of the next byte read or written (PATH)
	char path[FILENAME_MAX] = {};
	std::uint32_t path_length = 0;
	Buffer buffer_state = Buffer::EMPTY;
	std::uint32_t buffer_start = 0;
	std::uint32_t buffer_used = 0;
	char *buffer = nullptr;	// BUFSIZ bytes (PATH): one of qos::posix::detail::buffers
};

namespace qos::posix::detail {

constinit _IO_FILE standard_in{_IO_FILE::Kind::STANDARD, 0, true, false};
constinit _IO_FILE standard_out{_IO_FILE::Kind::STANDARD, 1, false, true};
constinit _IO_FILE standard_err{_IO_FILE::Kind::STANDARD, 2, false, true};
// All zero: in .bss, not in the program's file
constinit _IO_FILE files[FOPEN_MAX];
constinit char buffers[FOPEN_MAX][BUFSIZ];

qos::runtime::stream::Stream &stream_of(const _IO_FILE &file)
{
	switch (file.channel) {
	case 0:
		return qos::runtime::stream::in();
	case 1:
		return qos::runtime::stream::out();
	default:
		return qos::runtime::stream::err();
	}
}

std::string_view path_of(const _IO_FILE &file)
{
	return std::string_view{file.path, file.path_length};
}

// A path as fs takes it: "/etc/x" -> "etc/x"
std::string_view qos_path(const char *path)
{
	std::string_view text{path};
	while (!text.empty() && text.front() == '/') {
		text.remove_prefix(1);
	}
	return text;
}

int fail(_IO_FILE *file, const int error)
{
	errno = error;
	if (file != nullptr) {
		file->has_error = true;
	}
	return EOF;
}

// Hand the bytes written and buffered to fs
bool flush_buffer(_IO_FILE &file)
{
	if (file.buffer_state == _IO_FILE::Buffer::WRITING && file.buffer_used > 0) {
		const auto written = fs::write(path_of(file), file.buffer_start,
			std::span<const char>{file.buffer, file.buffer_used});
		if (written != file.buffer_used) {
			file.buffer_state = _IO_FILE::Buffer::EMPTY;
			file.buffer_used = 0;
			qos::posix::detail::fail(&file, written == fs::NO_SIZE ? EIO : ENOSPC);
			return false;
		}
	}
	file.buffer_state = _IO_FILE::Buffer::EMPTY;
	file.buffer_used = 0;
	return true;
}

// Up to count bytes into data; how many (fewer at the end or on an error)
std::size_t read_bytes(_IO_FILE &file, char *data, const std::size_t count)
{
	if (!file.can_read) {
		qos::posix::detail::fail(&file, EBADF);
		return 0;
	}
	std::size_t done = 0;
	if (count > 0 && file.has_pushed_back) {
		data[done++] = static_cast<char>(file.pushed_back);
		file.has_pushed_back = false;
		++file.position;
	}
	if (file.kind == _IO_FILE::Kind::STANDARD) {
		while (done < count) {
			const auto got = stream_of(file).read(std::span<char>{data + done, count - done});
			if (got == 0) {
				file.at_end = true;
				break;
			}
			done += got;
		}
		return done;
	}
	if (file.buffer_state == _IO_FILE::Buffer::WRITING && !flush_buffer(file)) {
		return done;
	}
	while (done < count) {
		const bool is_buffered = file.buffer_state == _IO_FILE::Buffer::READING && file.position >= file.buffer_start
			&& file.position < file.buffer_start + file.buffer_used;
		if (is_buffered) {
			std::uint32_t piece = file.buffer_start + file.buffer_used - file.position;
			piece = piece < count - done ? piece : static_cast<std::uint32_t>(count - done);
			const char *from = file.buffer + (file.position - file.buffer_start);
			for (std::uint32_t i = 0; i < piece; ++i) {
				data[done + i] = from[i];
			}
			done += piece;
			file.position += piece;
			continue;
		}
		// a big rest straight into data, a small one through the buffer
		const bool is_direct = count - done >= BUFSIZ;
		const std::span<char> into = is_direct ? std::span<char>{data + done, count - done}
			: std::span<char>{file.buffer, BUFSIZ};
		const auto got = fs::read(path_of(file), file.position, into);
		if (got == fs::NO_SIZE) {
			qos::posix::detail::fail(&file, EIO);
			return done;
		}
		if (got == 0) {
			file.at_end = true;
			return done;
		}
		if (is_direct) {
			done += got;
			file.position += got;
			file.buffer_state = _IO_FILE::Buffer::EMPTY;
		} else {
			file.buffer_state = _IO_FILE::Buffer::READING;
			file.buffer_start = file.position;
			file.buffer_used = got;
		}
	}
	return done;
}

// count bytes from data; how many were taken (fewer only on an error)
std::size_t write_bytes(_IO_FILE &file, const char *data, const std::size_t count)
{
	if (!file.can_write) {
		qos::posix::detail::fail(&file, EBADF);
		return 0;
	}
	if (file.has_pushed_back) {
		file.has_pushed_back = false;
		++file.position;	// the byte ungetc gave back is skipped
	}
	if (file.kind == _IO_FILE::Kind::STANDARD) {
		const auto written = stream_of(file).write(std::span<const char>{data, count});
		if (written != count) {
			qos::posix::detail::fail(&file, EIO);
		}
		return written;
	}
	if (file.buffer_state == _IO_FILE::Buffer::READING) {
		file.buffer_state = _IO_FILE::Buffer::EMPTY;
		file.buffer_used = 0;
	}
	if (file.append && file.buffer_state != _IO_FILE::Buffer::WRITING) {
		const auto size = fs::size(path_of(file));
		if (size == fs::NO_SIZE) {
			qos::posix::detail::fail(&file, EIO);
			return 0;
		}
		file.position = size;
	}
	std::size_t done = 0;
	while (done < count) {
		if (file.buffer_state == _IO_FILE::Buffer::WRITING
			&& (file.buffer_start + file.buffer_used != file.position || file.buffer_used == BUFSIZ)
			&& !flush_buffer(file)) {
			return done;
		}
		if (file.buffer_state != _IO_FILE::Buffer::WRITING) {
			if (count - done >= BUFSIZ) {
				// a big rest straight to fs
				const auto written = fs::write(path_of(file), file.position,
					std::span<const char>{data + done, count - done});
				if (written == fs::NO_SIZE) {
					qos::posix::detail::fail(&file, EIO);
					return done;
				}
				done += written;
				file.position += written;
				if (done < count) {
					qos::posix::detail::fail(&file, ENOSPC);
				}
				return done;
			}
			file.buffer_state = _IO_FILE::Buffer::WRITING;
			file.buffer_start = file.position;
			file.buffer_used = 0;
		}
		std::uint32_t piece = BUFSIZ - file.buffer_used;
		piece = piece < count - done ? piece : static_cast<std::uint32_t>(count - done);
		for (std::uint32_t i = 0; i < piece; ++i) {
			file.buffer[file.buffer_used + i] = data[done + i];
		}
		file.buffer_used += piece;
		done += piece;
		file.position += piece;
	}
	return done;
}

bool flush_file(_IO_FILE &file)
{
	if (file.kind == _IO_FILE::Kind::STANDARD) {
		return !file.can_write || stream_of(file).flush();
	}
	return file.kind != _IO_FILE::Kind::PATH || flush_buffer(file);
}

struct Mode {
	bool can_read = false;
	bool can_write = false;
	bool append = false;
	bool truncate = false;		// "w": the file starts empty
	bool must_exist = false;	// "r"
	bool must_not_exist = false;	// "x"
};

bool parse_mode(const char *text, Mode &mode)
{
	switch (*text) {
	case 'r':
		mode.can_read = true;
		mode.must_exist = true;
		break;
	case 'w':
		mode.can_write = true;
		mode.truncate = true;
		break;
	case 'a':
		mode.can_write = true;
		mode.append = true;
		break;
	default:
		return false;
	}
	for (++text; *text != '\0'; ++text) {
		if (*text == '+') {
			mode.can_read = true;
			mode.can_write = true;
		} else if (*text == 'x' && mode.truncate) {
			mode.must_not_exist = true;
		} else if (*text != 'b') {
			return false;
		}
	}
	return true;
}

} // namespace qos::posix::detail

FILE *stdin = &qos::posix::detail::standard_in;
FILE *stdout = &qos::posix::detail::standard_out;
FILE *stderr = &qos::posix::detail::standard_err;

extern "C" {

FILE *fopen(const char *path, const char *mode_text)
{
	qos::posix::detail::Mode mode;
	if (path == nullptr || mode_text == nullptr || !qos::posix::detail::parse_mode(mode_text, mode)) {
		qos::posix::detail::fail(nullptr, EINVAL);
		return nullptr;
	}
	const auto name = qos::posix::detail::qos_path(path);
	if (name.empty() || name.size() > FILENAME_MAX) {
		qos::posix::detail::fail(nullptr, name.empty() ? ENOENT : ENAMETOOLONG);
		return nullptr;
	}
	_IO_FILE *file = nullptr;
	std::uint32_t slot_index = 0;
	for (std::uint32_t i = 0; i < FOPEN_MAX && file == nullptr; ++i) {
		if (qos::posix::detail::files[i].kind == _IO_FILE::Kind::FREE) {
			file = &qos::posix::detail::files[i];
			slot_index = i;
		}
	}
	if (file == nullptr) {
		qos::posix::detail::fail(nullptr, EMFILE);
		return nullptr;
	}
	const auto type = fs::type(name);
	if (type == fs::Type::DIRECTORY) {
		qos::posix::detail::fail(nullptr, EISDIR);
		return nullptr;
	}
	const bool exists = type == fs::Type::REGULAR;
	if ((mode.must_exist && !exists) || (mode.must_not_exist && exists)) {
		qos::posix::detail::fail(nullptr, exists ? EEXIST : ENOENT);
		return nullptr;
	}
	// "w": the file starts empty; fs can't truncate, so it is made anew
	if ((exists && mode.truncate && !fs::remove(name)) || ((!exists || mode.truncate) && !mode.must_exist
		&& !fs::create(name))) {
		qos::posix::detail::fail(nullptr, EACCES);
		return nullptr;
	}
	*file = _IO_FILE{};
	file->kind = _IO_FILE::Kind::PATH;
	file->can_read = mode.can_read;
	file->can_write = mode.can_write;
	file->append = mode.append;
	for (std::uint32_t i = 0; i < name.size(); ++i) {
		file->path[i] = name[i];
	}
	file->path_length = name.size();
	file->buffer = qos::posix::detail::buffers[slot_index];
	return file;
}

int fclose(FILE *file)
{
	if (file == nullptr || file->kind == _IO_FILE::Kind::FREE) {
		return qos::posix::detail::fail(nullptr, EBADF);
	}
	const bool flushed = qos::posix::detail::flush_file(*file);
	if (file->kind == _IO_FILE::Kind::PATH) {
		file->kind = _IO_FILE::Kind::FREE;
	}
	return flushed ? 0 : EOF;
}

int fflush(FILE *file)
{
	if (file == nullptr) {
		bool flushed = true;
		for (auto &slot : qos::posix::detail::files) {
			flushed = qos::posix::detail::flush_file(slot) && flushed;
		}
		flushed = qos::posix::detail::flush_file(*stdout) && flushed;
		flushed = qos::posix::detail::flush_file(*stderr) && flushed;
		return flushed ? 0 : EOF;
	}
	return qos::posix::detail::flush_file(*file) ? 0 : EOF;
}

// Buffering is fixed (BUFSIZ for files; the standard streams as the
// runtime has them): accepted and ignored
int setvbuf(FILE *file, char *buffer, int mode, size_t size)
{
	return file != nullptr && (mode == _IOFBF || mode == _IOLBF || mode == _IONBF) ? 0 : EOF;
}

void setbuf(FILE *file, char *buffer)
{
}

int remove(const char *path)
{
	if (path == nullptr || !fs::remove(qos::posix::detail::qos_path(path))) {
		qos::posix::detail::fail(nullptr, ENOENT);
		return -1;
	}
	return 0;
}

size_t fread(void *data, size_t size, size_t count, FILE *file)
{
	if (file == nullptr || size == 0 || count == 0) {
		return 0;
	}
	const auto bytes = qos::posix::detail::read_bytes(*file, static_cast<char *>(data), size * count);
	return bytes / size;
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *file)
{
	if (file == nullptr || size == 0 || count == 0) {
		return 0;
	}
	const auto bytes = qos::posix::detail::write_bytes(*file, static_cast<const char *>(data), size * count);
	return bytes / size;
}

int fgetc(FILE *file)
{
	char c;
	return file != nullptr && qos::posix::detail::read_bytes(*file, &c, 1) == 1 ? static_cast<unsigned char>(c) : EOF;
}

int getc(FILE *file)
{
	return fgetc(file);
}

int getchar()
{
	return fgetc(stdin);
}

int ungetc(int c, FILE *file)
{
	if (file == nullptr || c == EOF || file->has_pushed_back || !file->can_read) {
		return EOF;
	}
	file->pushed_back = static_cast<unsigned char>(c);
	file->has_pushed_back = true;
	if (file->position > 0) {
		--file->position;
	}
	file->at_end = false;
	return file->pushed_back;
}

char *fgets(char *line, int size, FILE *file)
{
	if (line == nullptr || size <= 0 || file == nullptr) {
		return nullptr;
	}
	int length = 0;
	while (length < size - 1) {
		const int c = fgetc(file);
		if (c == EOF) {
			break;
		}
		line[length++] = static_cast<char>(c);
		if (c == '\n') {
			break;
		}
	}
	line[length] = '\0';
	return length > 0 ? line : nullptr;
}

int fputc(int c, FILE *file)
{
	const char byte = static_cast<char>(c);
	return file != nullptr && qos::posix::detail::write_bytes(*file, &byte, 1) == 1 ? static_cast<unsigned char>(byte)
		: EOF;
}

int putc(int c, FILE *file)
{
	return fputc(c, file);
}

int putchar(int c)
{
	return fputc(c, stdout);
}

int fputs(const char *text, FILE *file)
{
	if (text == nullptr || file == nullptr) {
		return EOF;
	}
	const std::string_view view{text};
	return qos::posix::detail::write_bytes(*file, view.data(), view.size()) == view.size() ? 0 : EOF;
}

int puts(const char *text)
{
	return fputs(text, stdout) == EOF || fputc('\n', stdout) == EOF ? EOF : 0;
}

int fseek(FILE *file, long offset, int whence)
{
	if (file == nullptr) {
		return qos::posix::detail::fail(nullptr, EBADF);
	}
	if (file->kind != _IO_FILE::Kind::PATH) {
		return qos::posix::detail::fail(file, ESPIPE);
	}
	if (!qos::posix::detail::flush_buffer(*file)) {
		return EOF;
	}
	long base = 0;
	if (whence == SEEK_CUR) {
		base = static_cast<long>(file->position);
	} else if (whence == SEEK_END) {
		const auto size = fs::size(qos::posix::detail::path_of(*file));
		if (size == fs::NO_SIZE) {
			return qos::posix::detail::fail(file, EIO);
		}
		base = static_cast<long>(size);
	} else if (whence != SEEK_SET) {
		errno = EINVAL;
		return -1;
	}
	if (base + offset < 0) {
		errno = EINVAL;
		return -1;
	}
	file->position = static_cast<std::uint32_t>(base + offset);
	file->has_pushed_back = false;
	file->at_end = false;
	return 0;
}

long ftell(FILE *file)
{
	if (file == nullptr || file->kind != _IO_FILE::Kind::PATH) {
		errno = file == nullptr ? EBADF : ESPIPE;
		return -1;
	}
	return static_cast<long>(file->position);
}

void rewind(FILE *file)
{
	if (fseek(file, 0, SEEK_SET) == 0) {
		file->has_error = false;
	}
}

int fgetpos(FILE *file, fpos_t *position)
{
	const long at = ftell(file);
	if (at < 0 || position == nullptr) {
		return -1;
	}
	position->__position = at;
	return 0;
}

int fsetpos(FILE *file, const fpos_t *position)
{
	return position != nullptr ? fseek(file, static_cast<long>(position->__position), SEEK_SET) : -1;
}

int feof(FILE *file)
{
	return file != nullptr && file->at_end ? 1 : 0;
}

int ferror(FILE *file)
{
	return file != nullptr && file->has_error ? 1 : 0;
}

void clearerr(FILE *file)
{
	if (file != nullptr) {
		file->at_end = false;
		file->has_error = false;
	}
}

void perror(const char *text)
{
	const int error = errno;
	const char *message = "unknown error";
	switch (error) {
	case ENOENT: message = "no such file or directory"; break;
	case EEXIST: message = "file exists"; break;
	case EBADF: message = "bad file (not open, or not for this)"; break;
	case EINVAL: message = "invalid argument"; break;
	case EIO: message = "input/output error"; break;
	case EISDIR: message = "is a directory"; break;
	case EMFILE: message = "too many open files"; break;
	case ENAMETOOLONG: message = "file name too long"; break;
	case ENOSPC: message = "no space left on device"; break;
	case ESPIPE: message = "illegal seek"; break;
	case EACCES: message = "permission denied"; break;
	default: break;
	}
	if (text != nullptr && *text != '\0') {
		fputs(text, stderr);
		fputs(": ", stderr);
	}
	fputs(message, stderr);
	fputc('\n', stderr);
	errno = error;
}

// Called by the runtime when the program exits (Src/user/runtime/stream.cpp)
void qos_posix_flush_files()
{
	fflush(nullptr);
}

} // extern "C"
