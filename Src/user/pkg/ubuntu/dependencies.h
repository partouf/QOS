#pragma once

// Debian's relationship fields (Depends, Provides, Conflicts, ...):
// "libc6 (>= 2.38), perl:any, default-mta | mail-transport-agent". Pure.

#include <string_view>
#include <vector>

namespace pkg::ubuntu {

struct Relation {
	std::string_view name;	// without ":any" and the like
	std::string_view relation;	// "<<", "<=", "=", ">=", ">>"; empty: any version
	std::string_view version;
};

// The relations of which one is enough ("a | b")
using Alternatives = std::vector<Relation>;

std::vector<Alternatives> relations_in(std::string_view field);

bool is_met_by(const Relation &relation, std::string_view version);

// What a package needs to run: Pre-Depends and Depends
std::vector<Alternatives> needs_of(std::string_view stanza);

} // namespace pkg::ubuntu
