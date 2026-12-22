// What other modules use of the disks (claims.h)
#include "claims.h"

#include "qos/spinlock.h"

namespace ata::claims::detail {

struct DiskClaim {
	Disk disk;
	Claim claim;
};

std::vector<DiskClaim> *claimed = nullptr;	// made by start(): no global constructors
qos::SpinLock lock;

} // namespace ata::claims::detail

namespace ata::claims {

void start()
{
	detail::claimed = new std::vector<detail::DiskClaim>;
}

bool add(const Disk disk, const std::uint64_t first_sector, const std::uint64_t sectors, const Use use)
{
	if (sectors == 0 || static_cast<std::uint32_t>(disk) >= ata::DISKS) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	detail::claimed->push_back(detail::DiskClaim{disk, Claim{first_sector, sectors, use}});
	return true;
}

bool remove(const Disk disk, const std::uint64_t first_sector, const std::uint64_t sectors)
{
	const qos::SpinLock::Hold hold{detail::lock};
	for (auto entry = detail::claimed->begin(); entry != detail::claimed->end(); ++entry) {
		if (entry->disk == disk && entry->claim.first_sector == first_sector && entry->claim.sectors == sectors) {
			detail::claimed->erase(entry);
			return true;
		}
	}
	return false;
}

std::vector<Claim> of(const Disk disk)
{
	std::vector<Claim> result;
	const qos::SpinLock::Hold hold{detail::lock};
	for (const auto &entry : *detail::claimed) {
		if (entry.disk == disk) {
			result.push_back(entry.claim);
		}
	}
	return result;
}

std::optional<Use> overlapping(const Disk disk, const std::uint64_t first_sector, const std::uint64_t sectors)
{
	for (const auto &claim : of(disk)) {
		if (first_sector < claim.first_sector + claim.sectors && claim.first_sector < first_sector + sectors) {
			return claim.use;
		}
	}
	return std::nullopt;
}

} // namespace ata::claims
