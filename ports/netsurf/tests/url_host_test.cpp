// The URL parser (dukky_url_parser.cpp) on the build machine, for
// url_test.py: reads cases from stdin, a line each, fields hex-encoded and
// separated by tabs:
//   P input base|-              -> the components, or FAILURE
//   S href setter value         -> the components after the setter
// and prints the components (href origin protocol username password host
// hostname port pathname search hash), hex-encoded, separated by tabs
#include "../dukky_url_parser.h"

#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

static std::string unhex(const std::string &text)
{
	std::string result;
	for (size_t i = 0; i + 1 < text.size(); i += 2) {
		result.push_back(static_cast<char>(std::stoi(text.substr(i, 2), nullptr, 16)));
	}
	return result;
}

static std::string hex(const std::string &text)
{
	static const char digits[] = "0123456789abcdef";
	std::string result;
	for (unsigned char c : text) {
		result.push_back(digits[c >> 4]);
		result.push_back(digits[c & 15]);
	}
	return result;
}

static std::vector<std::string> fields(const std::string &line)
{
	std::vector<std::string> result(1);
	for (char c : line) {
		if (c == '\t') {
			result.emplace_back();
		} else {
			result.back().push_back(c);
		}
	}
	return result;
}

static void print(const url::Record &record)
{
	using url::Component;
	const Component components[] = {Component::HREF, Component::ORIGIN, Component::PROTOCOL, Component::USERNAME,
		Component::PASSWORD, Component::HOST, Component::HOSTNAME, Component::PORT, Component::PATHNAME,
		Component::SEARCH, Component::HASH};
	std::string out;
	for (Component component : components) {
		if (!out.empty()) {
			out += "\t";
		}
		out += hex(url::get(record, component));
	}
	std::printf("%s\n", out.c_str());
}

int main()
{
	std::string line;
	while (std::getline(std::cin, line)) {
		std::vector<std::string> f = fields(line);
		if (f[0] == "P") {
			std::optional<url::Record> base;
			if (f[2] != "-") {
				base = url::parse(unhex(f[2]));
				if (!base) {
					std::printf("FAILURE\n");
					continue;
				}
			}
			auto record = url::parse(unhex(f[1]), base ? &*base : nullptr);
			if (!record) {
				std::printf("FAILURE\n");
			} else {
				print(*record);
			}
		} else if (f[0] == "S") {
			auto record = url::parse(unhex(f[1]));
			if (!record) {
				std::printf("FAILURE\n");
				continue;
			}
			static const std::pair<const char *, url::Component> setters[] = {
				{"protocol", url::Component::PROTOCOL}, {"username", url::Component::USERNAME},
				{"password", url::Component::PASSWORD}, {"host", url::Component::HOST},
				{"hostname", url::Component::HOSTNAME}, {"port", url::Component::PORT},
				{"pathname", url::Component::PATHNAME}, {"search", url::Component::SEARCH},
				{"hash", url::Component::HASH},
			};
			std::string setter = unhex(f[2]);
			if (setter == "href") {
				auto replaced = url::parse(unhex(f[3]));
				if (replaced) {
					record = replaced;
				}
			}
			for (const auto &[name, component] : setters) {
				if (setter == name) {
					url::set(*record, component, unhex(f[3]));
				}
			}
			print(*record);
		}
		std::fflush(stdout);
	}
}
