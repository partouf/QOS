// Host test of dukky_intl_graphemes.cpp against Unicode's
// GraphemeBreakTest.txt (each line: code points, ÷ where a cluster starts,
// × where not):
//   g++ -std=c++26 -I.. intl_graphemes_test.cpp ../dukky_intl_graphemes.cpp
//       ../dukky_intl_unicode.cpp && ./a.out [GraphemeBreakTest.txt]
#include "dukky_intl_graphemes.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/usr/share/unicode/auxiliary/GraphemeBreakTest.txt";
	std::ifstream file(path);
	if (!file) {
		std::printf("can't open %s\n", path);
		return 1;
	}
	std::string line;
	int cases = 0;
	int failures = 0;
	while (std::getline(file, line)) {
		const auto comment = line.find('#');
		std::istringstream fields(line.substr(0, comment));
		std::vector<char32_t> code_points;
		std::vector<std::size_t> expected;
		std::string field;
		while (fields >> field) {
			if (field == "÷") {
				expected.push_back(code_points.size());
			} else if (field != "×") {
				code_points.push_back(static_cast<char32_t>(std::stoul(field, nullptr, 16)));
			}
		}
		if (code_points.empty()) {
			continue;
		}
		expected.pop_back();	// the end of the text
		cases++;
		if (intl::graphemes::cluster_starts(code_points) != expected) {
			failures++;
			if (failures <= 10) {
				std::printf("FAIL: %s\n", line.substr(0, comment).c_str());
			}
		}
	}
	std::printf("%d cases, %d failed\n", cases, failures);
	return failures == 0 && cases > 0 ? 0 : 1;
}
