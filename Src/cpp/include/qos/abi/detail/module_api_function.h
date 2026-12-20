#pragma once

// How an export's parameters become argument words and back, and its
// mangled parameters, signature and invoke() (Function<F>). Part of
// qos/abi/module_api.h, which includes it after the types it uses (Arg,
// Word, Signature, MAX_WORDS, MAX_PARAMETERS): not to be included on its own.

#include "qos/abi/detail/module_api_names.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace qos::module_api::detail {

// How one parameter type maps to argument words
template <typename T>
struct Parameter {
	static_assert(!builtin_code<T>().empty(),
		"export parameters: bool, char or an integer type of at most 32 bits, an enum of at most 32 bits "
		"in the module's namespace or a shared one (qos/modules/sockets.h), void *, std::string_view, std::span<char>, std::span<const char>, "
		"std::span<std::byte> or std::span<const std::byte>");
	static constexpr std::uint32_t WORDS = 1;
	static constexpr Arg KINDS[] = {Arg::VALUE};
	static T read(const Word *words) { return static_cast<T>(words[0]); }
};

// An enum (a handle such as netsockets::Socket, a closed set): one word
template <typename T>
	requires std::is_enum_v<T>
struct Parameter<T> {
	static_assert(sizeof(T) <= 4, "export parameters: an enum of at most 32 bits");
	static constexpr std::uint32_t WORDS = 1;
	static constexpr Arg KINDS[] = {Arg::VALUE};
	static T read(const Word *words) { return static_cast<T>(words[0]); }
};

// A pointer the export only hands on (a thread's argument), never follows:
// one word, as a number is; the kernel checks nothing about it
template <>
struct Parameter<void *> {
	static constexpr std::uint32_t WORDS = 1;
	static constexpr Arg KINDS[] = {Arg::VALUE};
	static void *read(const Word *words) { return reinterpret_cast<void *>(words[0]); }
};

// In the System V convention a std::string_view by value is two stack
// words: its size, then its pointer (libstdc++'s member order)
template <>
struct Parameter<std::string_view> {
	static constexpr std::uint32_t WORDS = 2;
	static constexpr Arg KINDS[] = {Arg::TEXT_SIZE, Arg::TEXT};
	static std::string_view read(const Word *words)
	{
		return {reinterpret_cast<const char *>(words[1]), words[0]};
	}
};

// A buffer the export writes into: two stack words, pointer then size
// (libstdc++'s member order). The kernel checks that the caller may write
// all of it.
template <typename Element>
	requires std::is_same_v<Element, char> || std::is_same_v<Element, std::byte>
struct Parameter<std::span<Element>> {
	static constexpr std::uint32_t WORDS = 2;
	static constexpr Arg KINDS[] = {Arg::OUT_BUFFER, Arg::OUT_SIZE};
	static std::span<Element> read(const Word *words)
	{
		return {reinterpret_cast<Element *>(words[0]), words[1]};
	}
};

// A buffer the export only reads (e.g. data to write to disk): two stack
// words, pointer then size; the kernel checks that the caller may read
// all of it.
template <typename Element>
	requires std::is_same_v<Element, char> || std::is_same_v<Element, std::byte>
struct Parameter<std::span<const Element>> {
	static constexpr std::uint32_t WORDS = 2;
	static constexpr Arg KINDS[] = {Arg::IN_BUFFER, Arg::IN_SIZE};
	static std::span<const Element> read(const Word *words)
	{
		return {reinterpret_cast<const Element *>(words[0]), words[1]};
	}
};

template <typename Result>
consteval bool valid_result()
{
	if constexpr (std::is_void_v<Result>) {
		return true;
	} else {
		return (std::is_integral_v<Result> || std::is_enum_v<Result>) && sizeof(Result) <= sizeof(Word);
	}
}

template <auto F, typename Pointer = decltype(F)>
struct Function;

template <auto F, typename Result, typename... Parameters>
struct Function<F, Result (*)(Parameters...)> {
	static_assert(valid_result<Result>(), "export results: void, or an integer or enum of at most a Word");

	static_assert((!std::is_reference_v<Parameters> && ...), "export parameters are passed by value");

	static constexpr std::uint32_t WORDS = (0 + ... + Parameter<std::remove_cvref_t<Parameters>>::WORDS);
	static_assert(WORDS <= MAX_WORDS, "export takes too many argument words");

	// The parameter part of the function's Itanium-mangled name, exactly
	// as g++ writes it: "jj", "v" for none, "NS_6SocketESt4spanIKSt4byteLj4294967295EE"
	struct Mangled {
		char text[MAX_PARAMETERS];
		std::uint32_t length;
	};
	static consteval Mangled mangle()
	{
		Mangled result{};
		CandidateKey candidates[24] = {CandidateKey{}};
		std::uint32_t candidate_count = 1;
		const auto append = [&](const std::string_view code) {
			for (const char c : code) {
				result.text[result.length++] = c;
			}
		};
		// Where a candidate is; candidate_count if it isn't one (yet)
		const auto find = [&](const CandidateKey candidate) {
			std::uint32_t i = 0;
			while (i < candidate_count && candidates[i] != candidate) {
				++i;
			}
			return i;
		};
		const auto add = [&](const CandidateKey candidate) { candidates[candidate_count++] = candidate; };
		// S_ for candidate 0, then S0_, S1_, ... (base 36)
		const auto substitution = [&](const std::uint32_t at) {
			append("S");
			if (at > 0) {
				constexpr std::string_view DIGITS = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
				std::uint32_t value = at - 1, power = 1;
				while (value / power >= 36) {
					power *= 36;
				}
				for (; power > 0; power /= 36) {
					append(DIGITS.substr(value / power % 36, 1));
				}
			}
			append("_");
		};
		// A substitution if candidate exists; otherwise write it out and
		// make it a candidate
		const auto name = [&](const CandidateKey candidate, const auto write) {
			if (const auto at = find(candidate); at < candidate_count) {
				substitution(at);
			} else {
				write();
				add(candidate);
			}
		};
		// A source name: its length, then it ("6Socket")
		const auto source_name = [&](const std::string_view text) {
			char digits[4] = {};
			std::uint32_t count = 0;
			for (auto value = text.size(); value > 0; value /= 10) {
				digits[count++] = static_cast<char>('0' + value % 10);
			}
			while (count > 0) {
				result.text[result.length++] = digits[--count];
			}
			append(text);
		};
		const auto string_view = [&] {
			name({Candidate::STRING_VIEW}, [&] {
				name({Candidate::BASIC_STRING_VIEW}, [&] { append("St17basic_string_view"); });
				append("Ic");
				name({Candidate::CHAR_TRAITS_CHAR}, [&] {
					name({Candidate::CHAR_TRAITS}, [&] { append("St11char_traits"); });
					append("IcE");
				});
				append("E");
			});
		};
		// std::span<[const] char> or std::span<[const] std::byte>
		const auto span = [&](const bool is_byte, const bool constant) {
			const auto kind = is_byte ? (constant ? Candidate::SPAN_CONST_BYTE : Candidate::SPAN_BYTE)
				: (constant ? Candidate::SPAN_CONST_CHAR : Candidate::SPAN_CHAR);
			name({kind}, [&] {
				name({Candidate::SPAN}, [&] { append("St4span"); });
				append("I");
				const auto byte = [&] { name({Candidate::BYTE}, [&] { append("St4byte"); }); };
				if (is_byte && constant) {
					name({Candidate::CONST_BYTE}, [&] {
						append("K");
						byte();
					});
				} else if (is_byte) {
					byte();
				} else if (constant) {
					name({Candidate::CONST_CHAR}, [&] { append("Kc"); });
				} else {
					append("c");
				}
				append(DYNAMIC_EXTENT);
				append("E");
			});
		};
		// An enum of the module: N S_ <its name> E (S_: the module's
		// namespace); one of a namespace several modules share (sockets:
		// qos/modules/sockets.h): N <namespace, or its substitution> <its
		// name> E. Only one level: "sockets::Stream", not "a::b::Stream".
		const auto enumeration = [&](const std::string_view qualified) {
			const auto space = namespace_of(qualified);
			if (space.empty() || space.find("::") != std::string_view::npos) {
				export_enum_must_be_declared_in_the_module_namespace();
			}
			const auto unqualified = qualified.substr(space.size() + 2);
			name({Candidate::ENUMERATION, qualified}, [&] {
				append("N");
				if (space == namespace_of(function_name<F>())) {
					append("S_");
				} else {
					name({Candidate::NAMESPACE, space}, [&] { source_name(space); });
				}
				source_name(unqualified);
				append("E");
			});
		};
		if constexpr (sizeof...(Parameters) == 0) {
			append("v");
		} else {
			(([&] {
				using T = std::remove_cvref_t<Parameters>;
				if constexpr (std::is_same_v<T, std::string_view>) {
					string_view();
				} else if constexpr (std::is_same_v<T, std::span<char>>) {
					span(false, false);
				} else if constexpr (std::is_same_v<T, std::span<const char>>) {
					span(false, true);
				} else if constexpr (std::is_same_v<T, std::span<std::byte>>) {
					span(true, false);
				} else if constexpr (std::is_same_v<T, std::span<const std::byte>>) {
					span(true, true);
				} else if constexpr (std::is_same_v<T, void *>) {
					name({Candidate::VOID_POINTER}, [&] { append("Pv"); });
				} else if constexpr (std::is_enum_v<T>) {
					enumeration(type_name<T>());
				} else {
					append(builtin_code<T>());
				}
			})(), ...);
		}
		return result;
	}
	static constexpr Mangled MANGLED = mangle();

	static consteval Signature signature()
	{
		Signature result{};
		std::uint32_t at = 0;
		((([&] {
			for (const Arg kind : Parameter<std::remove_cvref_t<Parameters>>::KINDS) {
				result.kinds[at++] = kind;
			}
		})()), ...);
		result.count = static_cast<std::uint8_t>(at);
		return result;
	}

	// Word offset of each parameter
	static consteval auto offsets()
	{
		struct {
			std::uint32_t at[sizeof...(Parameters) + 1];
		} result{};
		[[maybe_unused]] std::uint32_t at = 0, i = 0;	// unused without parameters
		((result.at[i++] = at, at += Parameter<std::remove_cvref_t<Parameters>>::WORDS), ...);
		return result;
	}

	template <std::size_t... I>
	static Word call(const Word *words, std::index_sequence<I...>)
	{
		constexpr auto at = offsets();
		if constexpr (std::is_void_v<Result>) {
			F(Parameter<std::remove_cvref_t<Parameters>>::read(words + at.at[I])...);
			return 0;
		} else {
			return static_cast<Word>(F(Parameter<std::remove_cvref_t<Parameters>>::read(words + at.at[I])...));
		}
	}

	static const void *address() { return reinterpret_cast<const void *>(F); }

	static Word invoke(const Word *words)
	{
		return call(words, std::index_sequence_for<Parameters...>{});
	}
};

} // namespace qos::module_api::detail
