#!/usr/bin/env python3
"""Writes dukky_intl_unicode.cpp: the Unicode properties that grapheme
cluster boundaries need (UAX #29): Grapheme_Cluster_Break,
Extended_Pictographic and Indic_Conjunct_Break, as one table of ranges;
and those Intl.Collator compares by (dukky_intl_unicode.h): each code
point's group, letters' bases, accents and case, digits' values.

    make_unicode_tables.py [UNICODE_DIR] > dukky_intl_unicode.cpp

UNICODE_DIR (default /usr/share/unicode, Debian's unicode-data) holds
auxiliary/GraphemeBreakProperty.txt, emoji/emoji-data.txt,
DerivedCoreProperties.txt and UnicodeData.txt."""

import re
import sys

UNICODE = sys.argv[1] if len(sys.argv) > 1 else '/usr/share/unicode'

# The values as dukky_intl_graphemes.h numbers them
BREAKS = ['Other', 'CR', 'LF', 'Control', 'Extend', 'ZWJ', 'Regional_Indicator', 'Prepend',
          'SpacingMark', 'L', 'V', 'T', 'LV', 'LVT']
INCB = {'None': 0, 'Linker': 1, 'Consonant': 2, 'Extend': 3}
EXTENDED_PICTOGRAPHIC = 0x10	# bit 4
INCB_SHIFT = 5			# bits 5 and 6

LINE = re.compile(r'^([0-9A-F]+)(?:\.\.([0-9A-F]+))?\s*;\s*([^#;]+?)\s*(?:;\s*([^#]+?)\s*)?(?:#|$)')


def ranges(path, want):
    """(first, last, value) of the lines of path that want (a function of the
    fields) gives a value for"""
    with open(path, encoding='utf-8') as data:
        for line in data:
            match = LINE.match(line)
            if not match:
                continue
            first = int(match.group(1), 16)
            last = int(match.group(2) or match.group(1), 16)
            value = want(match.group(3), match.group(4))
            if value is not None:
                yield first, last, value


# dukky_intl_unicode.h's Group
GROUPS = ['IGNORABLE', 'ACCENT', 'SPACE', 'PUNCTUATION', 'SYMBOL', 'DIGIT', 'LETTER']


def group_of_category(category):
    if category in ('Cc', 'Cf'):
        return 'IGNORABLE'
    if category in ('Mn', 'Me'):
        return 'ACCENT'
    if category[0] == 'Z':
        return 'SPACE'
    if category[0] == 'P':
        return 'PUNCTUATION'
    if category[0] == 'S':
        return 'SYMBOL'
    if category == 'Nd':
        return 'DIGIT'
    return 'LETTER'


def unicode_data(path):
    """code point -> (category, canonical decomposition, lower case, digit)"""
    data = {}
    first = None
    with open(path, encoding='utf-8') as lines:
        for line in lines:
            fields = line.rstrip('\n').split(';')
            code = int(fields[0], 16)
            if fields[1].endswith(', First>'):
                first = code
                continue
            decomposition = []
            if fields[5] and not fields[5].startswith('<'):
                decomposition = [int(part, 16) for part in fields[5].split()]
            lower = int(fields[13], 16) if fields[13] else None
            digit = int(fields[6]) if fields[6] else None
            entry = (fields[2], decomposition, lower, digit)
            if fields[1].endswith(', Last>'):
                for each in range(first, code + 1):
                    data[each] = (fields[2], [], None, None)
            else:
                data[code] = entry
    return data


def full_decomposition(data, code):
    entry = data.get(code)
    if not entry or not entry[1]:
        return [code]
    result = []
    for part in entry[1]:
        result += full_decomposition(data, part)
    return result


def collation_tables(path):
    data = unicode_data(path)
    groups = []
    for code in range(0x110000):
        group = GROUPS.index(group_of_category(data[code][0])) if code in data else GROUPS.index('LETTER')
        if groups and groups[-1][1] == code - 1 and groups[-1][2] == group:
            groups[-1][1] = code
        else:
            groups.append([code, code, group])
    letters = []
    for code in sorted(data):
        category, _, _, _ = data[code]
        decomposition = full_decomposition(data, code)
        first = decomposition[0]
        base = data[first][2] if first in data and data[first][2] is not None else first
        accent = decomposition[1] if len(decomposition) > 1 else 0
        is_upper = category in ('Lu', 'Lt')
        if base != code or accent or is_upper:
            letters.append((code, base, accent, is_upper))
    zeros = sorted(code for code, entry in data.items() if entry[0] == 'Nd' and entry[3] == 0)
    return groups, letters, zeros


def version(path):
    with open(path, encoding='utf-8') as data:
        return data.readline().strip('# \n')


def main():
    value = {}
    for first, last, name in ranges(f'{UNICODE}/auxiliary/GraphemeBreakProperty.txt',
                                    lambda name, _: name):
        for code in range(first, last + 1):
            value[code] = BREAKS.index(name)
    for first, last, _ in ranges(f'{UNICODE}/emoji/emoji-data.txt',
                                 lambda name, _: True if name == 'Extended_Pictographic' else None):
        for code in range(first, last + 1):
            value[code] = value.get(code, 0) | EXTENDED_PICTOGRAPHIC
    for first, last, incb in ranges(f'{UNICODE}/DerivedCoreProperties.txt',
                                    lambda name, field: INCB[field] if name == 'InCB' else None):
        for code in range(first, last + 1):
            value[code] = value.get(code, 0) | incb << INCB_SHIFT

    table = []
    for code in sorted(value):
        if table and table[-1][1] == code - 1 and table[-1][2] == value[code]:
            table[-1][1] = code
        else:
            table.append([code, code, value[code]])

    groups, letters, zeros = collation_tables(f'{UNICODE}/UnicodeData.txt')

    print(f'''/* NetSurf on QOS: the Unicode properties of grapheme cluster boundaries
 * (dukky_intl_graphemes.h) and comparisons (dukky_intl_unicode.h): written
 * by make_unicode_tables.py from
 * {version(f"{UNICODE}/auxiliary/GraphemeBreakProperty.txt")}, {version(f"{UNICODE}/emoji/emoji-data.txt")},
 * {version(f"{UNICODE}/DerivedCoreProperties.txt")} and UnicodeData.txt ({UNICODE}). Not to be edited. */
#include <algorithm>
#include <cstdint>
#include <iterator>

#include "dukky_intl_graphemes.h"
#include "dukky_intl_unicode.h"

namespace intl::graphemes::detail {{

struct Range {{
	char32_t first;
	char32_t last;
	std::uint8_t properties;
}};

/* Code points not in a range: Other, none of the others */
constexpr Range RANGES[] = {{''')
    for first, last, properties in table:
        print(f'\t{{0x{first:X}, 0x{last:X}, 0x{properties:02X}}},')
    print('''};

} // namespace intl::graphemes::detail

std::uint8_t intl::graphemes::properties_of(const char32_t code_point)
{
	const auto *const end = std::end(detail::RANGES);
	const auto *const found = std::upper_bound(std::begin(detail::RANGES), end, code_point,
		[](const char32_t code, const detail::Range &range) { return code < range.first; });
	if (found == std::begin(detail::RANGES)) {
		return 0;
	}
	const auto &range = *(found - 1);
	return code_point <= range.last ? range.properties : 0;
}

namespace intl::unicode::detail {

struct GroupRange {
	char32_t first;
	char32_t last;
	Group group;
};

constexpr GroupRange GROUPS[] = {''')
    for first, last, group in groups:
        print(f'\t{{0x{first:X}, 0x{last:X}, Group::{GROUPS[group]}}},')
    print('''};

struct LetterEntry {
	char32_t code_point;
	char32_t base;
	char32_t accent;
	bool is_upper;
};

/* Code points not here: their own base, no accent, not upper case */
constexpr LetterEntry LETTERS[] = {''')
    for code, base, accent, is_upper in letters:
        print(f'\t{{0x{code:X}, 0x{base:X}, 0x{accent:X}, {"true" if is_upper else "false"}}},')
    print('''};

/* The decimal digits with the value 0: each starts a run of ten */
constexpr char32_t ZEROS[] = {''')
    print('\t' + ', '.join(f'0x{code:X}' for code in zeros) + ',')
    print('''};

} // namespace intl::unicode::detail

intl::unicode::Group intl::unicode::group_of(const char32_t code_point)
{
	const auto *const found = std::upper_bound(std::begin(detail::GROUPS), std::end(detail::GROUPS), code_point,
		[](const char32_t code, const detail::GroupRange &range) { return code < range.first; });
	return found == std::begin(detail::GROUPS) ? Group::LETTER : (found - 1)->group;
}

intl::unicode::Letter intl::unicode::letter_of(const char32_t code_point)
{
	const auto *const found = std::lower_bound(std::begin(detail::LETTERS), std::end(detail::LETTERS), code_point,
		[](const detail::LetterEntry &entry, const char32_t code) { return entry.code_point < code; });
	if (found == std::end(detail::LETTERS) || found->code_point != code_point) {
		return {.base = code_point, .accent = 0, .is_upper = false};
	}
	return {.base = found->base, .accent = found->accent, .is_upper = found->is_upper};
}

int intl::unicode::digit_value(const char32_t code_point)
{
	if (group_of(code_point) != Group::DIGIT) {
		return -1;
	}
	const auto *const found = std::upper_bound(std::begin(detail::ZEROS), std::end(detail::ZEROS), code_point);
	if (found == std::begin(detail::ZEROS)) {
		return -1;
	}
	const char32_t zero = *(found - 1);
	return code_point - zero < 10 ? static_cast<int>(code_point - zero) : -1;
}''')


main()
