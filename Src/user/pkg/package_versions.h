#pragma once

// Package versions and product names on BinDist (Docs/Packages.md).
//
// A BinDist version is the package's own version, strict semver
// MAJOR.MINOR.PATCH: release and arch are not in it (an account, or a
// product name, per release and arch; the manifest names both and pkg
// checks them). A QOS rebuild of the same upstream version stays semver
// and orders right for BinDist and for libsolv: the patch number carries
// the revision, PATCH * 100 + REVISION (upstream 1.3.1, the first build
// 1.3.100, a rebuild 1.3.101; upstream 1.3.2 is 1.3.200).
//
// A product (BinDist's application id) is the package's name, or the name
// with a prefix and/or suffix when one account holds several archs
// ("x86_64-curl", "curl-e350"): settings product-prefix, product-suffix.

#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace pkg {

// a against b, as libsolv compares them (rpm's EVR order: what the
// resolver uses): runs of digits as numbers, runs of letters as text, a
// run of digits after one of letters, '~' before anything ("1.10.0" >
// "1.9.0", "1.3.101" > "1.3.100")
std::strong_ordering compare_versions(std::string_view a, std::string_view b);

// Whether version is MAJOR.MINOR.PATCH, numbers without leading zeros
bool is_package_version(std::string_view version);

// How a package is named on BinDist
struct ProductNaming {
	std::string prefix;
	std::string suffix;

	std::string product_of(std::string_view package) const;
	// The package a product is, if it has the prefix and suffix
	std::optional<std::string> package_of(std::string_view product) const;
};

} // namespace pkg
