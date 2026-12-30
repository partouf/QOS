#pragma once

// Ranges over numbered records that the system fills one at a time (a
// function bool fetch(number, Record &), like modules::module), for user
// programs:
//
//   for (const modules::Module &module : qos::runtime::modules()) {
//       for (const modules::Symbol &symbol : qos::runtime::exports(module)) { ... }
//   }
//
// Records<Record, fetch>{first, end} walks the numbers first, first + 1,
// ... up to end (not included) and stops early at the first number fetch
// refuses. An input range: the iterator holds a copy of the current record
// (fetched when it gets there), so a record stays what it was when it was
// read.

#include "qos/modules/modules.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <ranges>
#include <string_view>

namespace qos::runtime {

template <typename Record, bool (*fetch)(std::uint32_t, Record &)>
class Records : public std::ranges::view_interface<Records<Record, fetch>> {
public:
	class iterator {
	public:
		using iterator_concept = std::input_iterator_tag;
		using value_type = Record;
		using difference_type = std::ptrdiff_t;

		iterator() = default;
		iterator(const std::uint32_t number, const std::uint32_t end) : number_{number}, end_{end} { fetch_current(); }

		const Record &operator*() const { return record_; }
		const Record *operator->() const { return &record_; }
		iterator &operator++()
		{
			++number_;
			fetch_current();
			return *this;
		}
		void operator++(int) { ++*this; }
		friend bool operator==(const iterator &at, std::default_sentinel_t) { return !at.valid_; }

	private:
		void fetch_current() { valid_ = number_ < end_ && fetch(number_, record_); }

		std::uint32_t number_ = 0;
		std::uint32_t end_ = 0;
		Record record_{};
		bool valid_ = false;
	};

	constexpr Records() = default;
	constexpr Records(const std::uint32_t first, const std::uint32_t end) : first_{first}, end_{end} {}

	iterator begin() const { return iterator{first_, end_}; }
	std::default_sentinel_t end() const { return std::default_sentinel; }

private:
	std::uint32_t first_ = 0;
	std::uint32_t end_ = 0;
};

// Every registered module (QKernel's module modules)
using ModuleRecords = Records<::modules::Module, &::modules::module>;
ModuleRecords modules();
// Whether a module of that name is loaded: before calling one imported
// weakly, whose device a machine may lack (Docs/HardwareSupport.md)
bool has_module(std::string_view name);

// The exports of one module, by Id
using SymbolRecords = Records<::modules::Symbol, &::modules::symbol>;
SymbolRecords exports(const ::modules::Module &module);

static_assert(std::ranges::input_range<ModuleRecords> && std::ranges::view<ModuleRecords>);
static_assert(std::ranges::input_range<SymbolRecords> && std::ranges::view<SymbolRecords>);

} // namespace qos::runtime
