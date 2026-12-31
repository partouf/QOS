// The ring 0 module nvme (interface: qos/modules/nvme.h): the disks are
// disks.cpp's; this file holds the exports and init.
#include "disks.h"

#include "qos/abi/module_api.h"
#include "qos/modules/nvme.h"

#include <cstdint>

namespace nvme::detail {

std::uint32_t init(const qos::module_api::Environment &)
{
	disks::find();
	return 0;	// no disk is fine too
}

} // namespace nvme::detail

std::uint32_t nvme::count()
{
	return disks::count();
}

namespace nvme::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<nvme::count>("count"),
};

} // namespace nvme::detail

QOS_MODULE("nvme", nvme::detail::EXPORTS, nvme::detail::init);
