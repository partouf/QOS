// A FAT volume as the module fs uses it (see fat_volume.h)
#include "fat/fat_volume.h"

namespace fs::fat {

std::string_view Volume::label() const
{
	std::uint32_t length = sizeof(label_);
	while (length > 0 && label_[length - 1] == ' ') {
		--length;
	}
	return std::string_view{label_, length};
}

} // namespace fs::fat
