#pragma once

// Ranges over numbered records that the system fills one at a time (a
// function bool fetch(number, Record &), like modules::module), for user
// programs:
//
//   for (const modules::Module &module : qos::user::modules()) {
//       for (const modules::Symbol &symbol : qos::user::exports(module)) { ... }
//   }
//
// Records<Record, fetch>{first, last} walks the numbers first, first + 1,
// ... up to last (not included) and stops early at the first number fetch
// refuses. An input range: the iterator holds a copy of the current record
// (fetched when it gets there), so a record stays what it was when it was
// read.

#include "qos/modules/modules.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>

namespace qos::user {

template <typename Record, bool (*fetch)(std::uint32_t, Record &)>
class Records : public std::ranges::view_interface<Records<Record, fetch>> {
public:
	class iterator {
	public:
		using iterator_concept = std::input_iterator_tag;
		using value_type = Record;
		using difference_type = std::ptrdiff_t;

		iterator() = default;
		iterator(const std::uint32_t number, const std::uint32_t last) : number_{number}, last_{last} { load(); }

		const Record &operator*() const { return record_; }
		const Record *operator->() const { return &record_; }
		iterator &operator++()
		{
			++number_;
			load();
			return *this;
		}
		void operator++(int) { ++*this; }
		friend bool operator==(const iterator &at, std::default_sentinel_t) { return !at.valid_; }

	private:
		void load() { valid_ = number_ < last_ && fetch(number_, record_); }

		std::uint32_t number_ = 0;
		std::uint32_t last_ = 0;
		Record record_{};
		bool valid_ = false;
	};

	constexpr Records() = default;
	constexpr Records(const std::uint32_t first, const std::uint32_t last) : first_{first}, last_{last} {}

	iterator begin() const { return iterator{first_, last_}; }
	std::default_sentinel_t end() const { return std::default_sentinel; }

private:
	std::uint32_t first_ = 0;
	std::uint32_t last_ = 0;
};

// Every registered module (QKernel's module modules)
using ModuleRecords = Records<::modules::Module, &::modules::module>;
inline ModuleRecords modules()
{
	return ModuleRecords{0, 0xFFFFFFFF};
}

// The exports of one module, by Id
using SymbolRecords = Records<::modules::Symbol, &::modules::symbol>;
inline SymbolRecords exports(const ::modules::Module &module)
{
	return SymbolRecords{module.first_export, module.first_export + module.export_count};
}

static_assert(std::ranges::input_range<ModuleRecords> && std::ranges::view<ModuleRecords>);
static_assert(std::ranges::input_range<SymbolRecords> && std::ranges::view<SymbolRecords>);

} // namespace qos::user
