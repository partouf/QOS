// Writes the cases of intl_format_test.cpp with the results of the host's
// ICU (Node): node make_intl_cases.js > intl_cases.txt. One case a line,
// fields separated by tabs:
//   N style grouping sign minInt minFrac maxFrac minSig maxSig value expected
//   D weekday year month day hour minute second hour12 dateStyle timeStyle time expected
//   C sensitivity caseFirst numeric ignorePunctuation a b sign
// (strings as code points in hex, joined by "."; "-" for an empty one)
'use strict';
const out = [];
const hex = (s) => s.length === 0 ? '-' : [...s].map((c) => c.codePointAt(0).toString(16)).join('.');

const values = [0, -0, 1, -1, 0.5, 1.5, 2.5, -2.5, 0.125, 0.0625, 1234, 12345, 1234567.891, -1234567.891,
	0.1, 0.07, 0.000123, 123.456789, 1e21, 9.995, 99.995, 1.005, 0.3333333333333333, 1e-7, 123456789012,
	NaN, Infinity, -Infinity, 42, 1000, 999.9999];
const numberOptions = [
	{}, {maximumFractionDigits: 0}, {maximumFractionDigits: 2}, {minimumFractionDigits: 2},
	{minimumFractionDigits: 2, maximumFractionDigits: 2}, {useGrouping: false}, {useGrouping: 'min2'},
	{style: 'percent'}, {style: 'percent', maximumFractionDigits: 1}, {minimumIntegerDigits: 3},
	{maximumSignificantDigits: 3}, {minimumSignificantDigits: 5}, {maximumSignificantDigits: 1},
	{signDisplay: 'always'}, {signDisplay: 'exceptZero'}, {signDisplay: 'never'}, {signDisplay: 'negative'},
];
for (const options of numberOptions) {
	const format = new Intl.NumberFormat('en-US', options);
	const resolved = format.resolvedOptions();
	const grouping = resolved.useGrouping === false ? 'none' : resolved.useGrouping === 'min2' ? 'min2' : 'always';
	for (const value of values) {
		out.push(['N', resolved.style, grouping, resolved.signDisplay, resolved.minimumIntegerDigits,
			resolved.minimumFractionDigits ?? 0, resolved.maximumFractionDigits ?? 0,
			resolved.minimumSignificantDigits ?? 0, resolved.maximumSignificantDigits ?? 0,
			Object.is(value, -0) ? '-0' : String(value), format.format(value)].join('\t'));
	}
}

const times = [0, 1766415845123, -1, 951782400000, 1709208000000, 253402300799000, -62135596800000, 43200000,
	1766361600000 + 13 * 3600000 + 5 * 60000 + 9000];
const dateOptions = [
	{}, {dateStyle: 'full'}, {dateStyle: 'long'}, {dateStyle: 'medium'}, {dateStyle: 'short'},
	{timeStyle: 'full'}, {timeStyle: 'long'}, {timeStyle: 'medium'}, {timeStyle: 'short'},
	{dateStyle: 'medium', timeStyle: 'short'}, {dateStyle: 'long', timeStyle: 'medium'},
	{dateStyle: 'short', timeStyle: 'short', hour12: false},
	{year: 'numeric', month: 'long'}, {month: 'short', day: 'numeric'}, {weekday: 'long'},
	{weekday: 'short', year: 'numeric', month: 'numeric', day: 'numeric'}, {year: '2-digit', month: '2-digit', day: '2-digit'},
	{hour: 'numeric'}, {hour: 'numeric', minute: '2-digit'}, {hour: '2-digit', minute: '2-digit', second: '2-digit'},
	{hour: 'numeric', minute: 'numeric', hour12: false}, {year: 'numeric', month: 'short', day: 'numeric', hour: 'numeric', minute: '2-digit'},
	{weekday: 'long', year: 'numeric', month: 'long', day: 'numeric'}, {month: 'narrow'},
];
const width = (value) => value === undefined ? 'none' : value;
for (const options of dateOptions) {
	const format = new Intl.DateTimeFormat('en-US', {timeZone: 'UTC', ...options});
	for (const time of times) {
		out.push(['D', width(options.weekday), width(options.year), width(options.month), width(options.day),
			width(options.hour), width(options.minute), width(options.second), options.hour12 === false ? 'false' : 'true',
			width(options.dateStyle), width(options.timeStyle), String(time), format.format(time)].join('\t'));
	}
}

const words = ['a', 'A', 'b', 'B', 'ab', 'Ab', 'aB', 'abc', 'é', 'e', 'E', 'É', 'è', 'ea', 'ez', 'f', 'file1', 'file2',
	'file10', 'File10', 'file02', 'item 2', 'item-2', 'item_2', 'item2', 'zebra', 'Zebra', 'apple', 'Äpfel', 'apfel',
	'résumé', 'resume', 'Resume', 'naïve', 'naive', '10', '9', '1.5', '', ' ', '-', '_', 'x86-64', 'x86_64', 'clang',
	'gcc', 'GCC', 'g++', 'c++', 'C++', 'v1.10', 'v1.9'];
const collatorOptions = [{}, {sensitivity: 'base'}, {sensitivity: 'accent'}, {sensitivity: 'case'},
	{numeric: true}, {numeric: true, sensitivity: 'base'}, {numeric: true, sensitivity: 'accent'}, {caseFirst: 'upper'}];
for (const options of collatorOptions) {
	const collator = new Intl.Collator('en-US', options);
	const resolved = collator.resolvedOptions();
	for (const a of words) {
		for (const b of words) {
			out.push(['C', resolved.sensitivity, resolved.caseFirst, resolved.numeric, resolved.ignorePunctuation,
				hex(a), hex(b), Math.sign(collator.compare(a, b))].join('\t'));
		}
	}
}
console.log(out.join('\n'));
