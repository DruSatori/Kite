// SPDX-License-Identifier: MIT
// Host tests of Shields' filter conversion: make -f tests/Makefile.host
#include "../src/shields/ShieldsFilters.h"

#include <cstdio>
#include <string>

static int sFailures = 0;

#define CHECK(condition) do { if (!(condition)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
	sFailures++; } } while (0)

static bool
Contains(const std::string& text, const std::string& part)
{
	return text.find(part) != std::string::npos;
}

static std::string
Network(const std::string& list)
{
	Shields::FilterConverter converter;
	converter.AddList(list, false);
	return converter.NetworkRuleLists()[0];
}

int
main()
{
	using Shields::PatternToURLFilter;

	// Patterns
	CHECK(PatternToURLFilter("||ads.example.com^", false)
		== "^[^:]+://+([^:/]+\\.)?ads\\.example\\.com([^a-zA-Z0-9_.%-].*)?$");
	CHECK(PatternToURLFilter("/banner/*/img", false) == "/banner/.*/img");
	CHECK(PatternToURLFilter("|https://x.com/a|", false) == "^https://x\\.com/a$");
	CHECK(PatternToURLFilter("-Ad-", false) == "-ad-");
	CHECK(PatternToURLFilter("-Ad-", true) == "-Ad-");
	CHECK(PatternToURLFilter("*", false) == ".*");
	CHECK(PatternToURLFilter("^", false) == ".*");		// would match everything
	CHECK(PatternToURLFilter("ad^x", false) == "ad[^a-zA-Z0-9_.%-]x");
	CHECK(PatternToURLFilter("caf\xc3\xa9", false).empty());	// not ASCII

	// Options
	std::string rules = Network("||t.example^$third-party,script\n");
	CHECK(Contains(rules, "\"resource-type\":[\"script\"]"));
	CHECK(Contains(rules, "\"load-type\":[\"third-party\"]"));
	CHECK(Contains(rules, "\"type\":\"block\""));

	// No type: everything but the page itself
	rules = Network("||ads.example^\n");
	CHECK(Contains(rules, "child-document"));
	CHECK(!Contains(rules, "top-document"));
	CHECK(Contains(Network("||ads.example^$document\n"), "top-document"));

	// $domain: sites, ~sites, both
	CHECK(Contains(Network("/ad.js$domain=a.com|b.org\n"),
		"\"if-domain\":[\"*a.com\",\"*b.org\"]"));
	CHECK(Contains(Network("/ad.js$domain=~a.com\n"), "\"unless-domain\":[\"*a.com\"]"));
	rules = Network("/ad.js$domain=a.com|~www.a.com\n");
	CHECK(Contains(rules, "\"if-domain\":[\"*a.com\"]"));
	CHECK(Contains(rules, "\"if-domain\":[\"*www.a.com\"]"));
	CHECK(Contains(rules, "ignore-previous-rules"));

	// Exceptions come after the blocks; $important after the exceptions
	rules = Network("@@||cdn.example^\n||cdn.example^$important\n/ads/*\n");
	size_t block = rules.find("/ads/");
	size_t exception = rules.find("ignore-previous-rules");
	size_t important = rules.rfind("cdn\\\\.example");
	CHECK(block < exception && exception < important);

	// Unsupported options, regexes WebKit can't take, $badfilter
	Shields::FilterConverter converter;
	converter.AddList("||x.com^$csp=script-src 'none'\n/ad[0-9]{3}/\n/a|b/\n"
		"||y.com^$popup\n||z.com^\n||z.com^$badfilter\n/ok[0-9]+\\.js/\n", false);
	CHECK(converter.Stats().unsupported == 4);
	rules = converter.NetworkRuleLists()[0];
	CHECK(!Contains(rules, "z\\\\.com"));
	CHECK(Contains(rules, "\"url-filter\":\"ok[0-9]+\\\\.js\""));

	// A $ inside a /regex/ isn't options
	converter = Shields::FilterConverter();
	converter.AddList("/ad\\.js$/\n", false);
	CHECK(Contains(converter.NetworkRuleLists()[0], "\\\\.js$\""));

	// Page exceptions
	rules = Network("||ads.example^\n@@||good.example^$document\n");
	CHECK(Contains(rules, "\"if-top-url\""));

	// Element hiding
	converter = Shields::FilterConverter();
	converter.AddList("##.ad\n~a.com##.banner\nb.com##.promo\nb.com#@#.ad\n"
		"c.com##div:has-text(Ad)\n@@||d.com^$generichide\n", false);
	std::string generic = converter.GenericHidingRuleList();
	std::string sites = converter.SiteHidingRuleList();
	CHECK(Contains(generic, "\"selector\":\".ad\""));
	CHECK(Contains(generic, "\"unless-domain\":[\"*b.com\"]"));
	CHECK(Contains(generic, "\"unless-domain\":[\"*a.com\"]"));
	CHECK(Contains(sites, "\"if-domain\":[\"*b.com\"]"));
	CHECK(Contains(generic, "\"if-top-url\""));		// $generichide
	CHECK(!Contains(sites, "\"if-top-url\""));
	CHECK(converter.Stats().unsupported == 1);

	// Scriptlets: arguments, aliases, trusted ones, exceptions
	std::vector<std::string> args = Shields::SplitScriptletArgs(
		"set, a.b, 'x, y', c\\, d ");
	CHECK(args.size() == 4 && args[2] == "x, y" && args[3] == "c, d");
	converter = Shields::FilterConverter();
	converter.AddList("example.com##+js(set, ads, false)\n"
		"example.com##+js(trusted-rpfr, a, b)\n"
		"sub.example.com#@#+js(set, ads, false)\n"
		"example.com##+js(nonexistent)\n", false);
	CHECK(converter.Stats().unsupported == 2);	// unknown, and trusted
	std::vector<Shields::ScriptletScript> scripts = converter.ScriptletScripts();
	CHECK(scripts.size() == 1);
	if (scripts.size() == 1) {
		CHECK(scripts[0].rules == "[[\"set-constant\",\"ads\",\"false\"]]");
		CHECK(scripts[0].hosts.size() == 1 && scripts[0].hosts[0] == "example.com");
		CHECK(scripts[0].excludedHosts.size() == 1
			&& scripts[0].excludedHosts[0] == "sub.example.com");
	}
	converter = Shields::FilterConverter();
	converter.AddList("example.com##+js(trusted-rpfr, a, b)\n", true);
	CHECK(converter.ScriptletScripts().size() == 1);

	// "!#if" and "!#include"
	converter = Shields::FilterConverter();
	converter.AddList("!#if env_firefox\n||a.com^\n!#else\n||b.com^\n!#endif\n"
		"!#if env_mobile\n||c.com^\n!#endif\n", false);
	rules = converter.NetworkRuleLists()[0];
	CHECK(Contains(rules, "a\\\\.com") && !Contains(rules, "b\\\\.com")
		&& !Contains(rules, "c\\\\.com"));
	std::vector<std::string> included = Shields::IncludedLists(
		"!#include a.txt\n!#if env_mobile\n!#include b.txt\n!#endif\n");
	CHECK(included.size() == 1 && included[0] == "a.txt");

	// Fingerprints: FNV-1a 64, so a rule list is compiled again only when
	// its text changes. A new network filter leaves the hiding lists alone.
	CHECK(Shields::Fingerprint("") == "cbf29ce484222325");
	CHECK(Shields::Fingerprint("a") == "af63dc4c8601ec8c");
	Shields::FilterConverter before, after;
	before.AddList("||ads.example^\nexample.com##.ad\n##.banner\n", false);
	after.AddList("||ads.example^\n||more.example^\nexample.com##.ad\n"
		"##.banner\n", false);
	CHECK(Shields::Fingerprint(before.NetworkRuleLists()[0])
		!= Shields::Fingerprint(after.NetworkRuleLists()[0]));
	CHECK(Shields::Fingerprint(before.SiteHidingRuleList())
		== Shields::Fingerprint(after.SiteHidingRuleList()));
	CHECK(Shields::Fingerprint(before.GenericHidingRuleList())
		== Shields::Fingerprint(after.GenericHidingRuleList()));

	// Keep, look up or compile. An interrupted compile leaves "" as the
	// stored fingerprint: that list is compiled again, also when the JSON
	// is back to what it was before.
	CHECK(Shields::ChooseAction("on", "on", "on") == Shields::kKeepRuleList);
	CHECK(Shields::ChooseAction("on", "", "on") == Shields::kLookUpRuleList);
	CHECK(Shields::ChooseAction("on", "off", "off") == Shields::kCompileRuleList);
	CHECK(Shields::ChooseAction("on", "", "") == Shields::kCompileRuleList);

	// Cancelled: nothing more is added, and there are no network lists
	std::atomic<bool> cancel(false);
	Shields::FilterConverter cancelled(&cancel);
	cancelled.AddList("||a.example^\n", false);
	CHECK(cancelled.Stats().network == 1 && cancelled.NetworkRuleLists().size() == 1);
	cancel = true;
	cancelled.AddList("||b.example^\nexample.com##.ad\n", false);
	CHECK(cancelled.Stats().network == 1 && cancelled.Stats().cosmetic == 0);
	CHECK(cancelled.NetworkRuleLists().empty());

	if (sFailures == 0)
		printf("all Shields filter tests passed\n");
	return sFailures == 0 ? 0 : 1;
}
