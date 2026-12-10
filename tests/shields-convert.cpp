// SPDX-License-Identifier: MIT
// Converts filter lists to WebKit content blocker JSON, as Kite does, for
// checking the output with another WebKit (tests/check-rules.py):
//
//   shields-convert OUT_DIR LIST.txt[:trusted]...
//
// "!#include" lines are read from files next to the list.
#include "../src/shields/ShieldsFilters.h"

#include <cstdio>
#include <fstream>
#include <sstream>

static std::string
ReadFile(const std::string& path)
{
	std::ifstream file(path, std::ios::binary);
	std::stringstream text;
	text << file.rdbuf();
	return text.str();
}

static void
WriteFile(const std::string& path, const std::string& text)
{
	std::ofstream(path, std::ios::binary) << text;
}

int
main(int argc, char** argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: shields-convert OUT_DIR LIST.txt[:trusted]...\n");
		return 2;
	}
	Shields::FilterConverter converter;
	for (int i = 2; i < argc; i++) {
		std::string path = argv[i];
		bool trusted = false;
		if (path.size() > 8 && path.compare(path.size() - 8, 8, ":trusted") == 0) {
			trusted = true;
			path.resize(path.size() - 8);
		}
		std::string text = ReadFile(path);
		std::string dir = path.substr(0, path.rfind('/') + 1);
		for (const std::string& name : Shields::IncludedLists(text))
			text += "\n" + ReadFile(dir + name);
		converter.AddList(text, trusted);
	}
	std::string out = argv[1];
	std::vector<std::string> network = converter.NetworkRuleLists();
	for (size_t i = 0; i < network.size(); i++)
		WriteFile(out + "/network-" + std::to_string(i) + ".json", network[i]);
	WriteFile(out + "/generic-hiding.json", converter.GenericHidingRuleList());
	WriteFile(out + "/site-hiding.json", converter.SiteHidingRuleList());
	std::vector<Shields::ScriptletScript> scripts = converter.ScriptletScripts();
	std::string table = "[";
	size_t hosts = 0;
	for (const Shields::ScriptletScript& script : scripts) {
		table += (table.size() > 1 ? ",\n" : "") + std::string("{\"rules\":")
			+ script.rules + ",\"hosts\":[";
		for (size_t i = 0; i < script.hosts.size(); i++)
			table += (i ? "," : "") + Shields::JSONString(script.hosts[i]);
		table += "],\"excluded\":[";
		for (size_t i = 0; i < script.excludedHosts.size(); i++)
			table += (i ? "," : "") + Shields::JSONString(script.excludedHosts[i]);
		table += "]}";
		hosts += script.hosts.size();
	}
	WriteFile(out + "/scriptlets.json", table + "]");
	const Shields::ConvertStats& stats = converter.Stats();
	printf("network %d, hiding %d, scriptlets %d, unsupported %d; %zu network lists,"
		" %zu scriptlet scripts for %zu hosts\n", stats.network, stats.cosmetic,
		stats.scriptlets, stats.unsupported, network.size(), scripts.size(), hosts);
	return 0;
}
