/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 * SPDX-License-Identifier: MPL-2.0
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 */

/*
 * Shields' filter parsing (PowerNet's ShieldsEngine.jsm, whose parsing
 * follows adblock-rust), turned to WebKit content blocker rules instead of
 * Shields' own matcher. Which filters are taken, and how their options read,
 * is Shields': a filter with an option or selector that can't be honoured in
 * full is left out whole and counted as unsupported. WebKit adds limits of
 * its own: its URL filters have no alternation, counted repetition, \d-style
 * classes or word boundaries, so /regex/ filters that use them are left out.
 *
 * Ported-from: brave/adblock-rust c4fb340e097c2e261dd6db61bd0b646ad8076b66
 *   src/filters/abstract_network.rs (option parsing), src/lists.rs
 *   (detect_filter_type), src/filters/cosmetic.rs (CosmeticFilter::parse),
 *   by way of PowerNet's ShieldsEngine.jsm.
 * Ported-from-license: MPL-2.0
 *
 * Differences from Shields in PowerNet:
 *  - A filter that blocks every type of request (||ads.example^) doesn't
 *    block the page itself when it is opened in a tab: WebKit would show an
 *    empty page where uBlock Origin shows a warning. Frames are blocked.
 *  - $domain= with both sites and ~sites becomes a rule for the sites plus
 *    an exception for the ~sites, which also lets other rules' matches
 *    through there.
 *  - Element hiding for sites with ~site exceptions (a.com,~b.a.com##x) is
 *    left out: WebKit can't name sites and exclude some in one rule.
 */

#include "ShieldsFilters.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace Shields {

namespace {

// The scriptlets the page script has (data/shields/scriptlets.js, from
// PowerNet's ShieldsScriptlets.jsm), with the aliases filters may use.
const struct {
	const char*	name;
	const char*	aliases[3];
} kScriptlets[] = {
	{ "set-constant", { "set" } },
	{ "json-prune", { } },
	{ "json-prune-fetch-response", { } },
	{ "json-prune-xhr-response", { } },
	{ "trusted-replace-fetch-response", { "trusted-rpfr" } },
	{ "trusted-replace-xhr-response", { } },
	{ "remove-node-text", { "rmnt" } },
	{ "adjust-setTimeout", { "nano-setTimeout-booster", "nano-stb" } },
	{ "trusted-prevent-dom-bypass", { } },
};

// WebKit's names for the request types of Adblock Plus options.
const struct {
	const char*	option;
	const char*	type;
} kTypes[] = {
	{ "image", "image" },
	{ "media", "media" },
	{ "object", "other" },
	{ "other", "other" },
	{ "ping", "ping" },
	{ "script", "script" },
	{ "stylesheet", "style-sheet" },
	{ "css", "style-sheet" },
	{ "subdocument", "child-document" },
	{ "frame", "child-document" },
	{ "xmlhttprequest", "fetch" },
	{ "xhr", "fetch" },
	{ "websocket", "websocket" },
	{ "font", "font" },
};

// Every request type but the page itself.
const char* const kNetworkTypes[] = { "image", "media", "other", "ping",
	"script", "style-sheet", "child-document", "fetch", "websocket", "font",
	"svg-document" };

// Selectors only uBlock Origin's own engine understands (procedural and
// action operators), and so does Shields'.
const char* const kUnsupportedPseudo[] = { ":has-text(", ":-abp-", ":xpath(",
	":style(", ":remove(", ":remove-attr(", ":remove-class(", ":matches-css(",
	":matches-css-before(", ":matches-css-after(", ":matches-attr(",
	":matches-path(", ":matches-prop(", ":matches-media(",
	":min-text-length(", ":upward(", ":nth-ancestor(", ":watch-attr(",
	":watch-attrs(", ":others(", ":if(", ":if-not(", ":contains(",
	":shadow(", ":properties(", ":spath(" };

const size_t kSelectorsPerRule = 200;

struct Unsupported {};


std::string
Trim(const std::string& s)
{
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos)
		return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}


std::string
Lower(std::string s)
{
	for (char& c : s)
		c = std::tolower((unsigned char)c);
	return s;
}


bool
StartsWith(const std::string& s, const char* prefix)
{
	return s.compare(0, strlen(prefix), prefix) == 0;
}


bool
EndsWith(const std::string& s, const char* suffix)
{
	size_t n = strlen(suffix);
	return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}


bool
IsASCII(const std::string& s)
{
	for (unsigned char c : s) {
		if (c >= 0x80)
			return false;
	}
	return true;
}


std::vector<std::string>
Split(const std::string& s, char separator)
{
	std::vector<std::string> parts;
	size_t start = 0;
	for (;;) {
		size_t end = s.find(separator, start);
		parts.push_back(s.substr(start, end - start));
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return parts;
}


std::string
JSONList(const std::vector<std::string>& items, bool quote = true)
{
	std::string out = "[";
	for (size_t i = 0; i < items.size(); i++) {
		if (i > 0)
			out += ",";
		out += quote ? JSONString(items[i]) : items[i];
	}
	return out + "]";
}


// A site as WebKit's if-domain wants it: the domain and its subdomains.
// Throws for what it can't express (entity names such as google.*).
std::string
DomainCondition(const std::string& domain)
{
	if (domain.empty() || domain[0] == '/' || domain.find('/') != std::string::npos
		|| domain.find('*') != std::string::npos || !IsASCII(domain))
		throw Unsupported();
	return "*" + domain;
}


// "!#if" directives (uBlock Origin's): Shields answers as a Gecko browser
// without uBO's HTML filtering, as in PowerNet: env_firefox is true and
// every other token false.
class Condition {
public:
	explicit Condition(const std::string& expression)
	{
		size_t i = 0;
		while (i < expression.size()) {
			char c = expression[i];
			if (std::isspace((unsigned char)c)) {
				i++;
			} else if (c == '!' || c == '(' || c == ')') {
				fTokens.push_back(std::string(1, c));
				i++;
			} else if ((c == '&' || c == '|') && i + 1 < expression.size()
				&& expression[i + 1] == c) {
				fTokens.push_back(expression.substr(i, 2));
				i += 2;
			} else if (std::isalnum((unsigned char)c) || c == '_') {
				size_t j = i;
				while (j < expression.size()
					&& (std::isalnum((unsigned char)expression[j])
						|| expression[j] == '_'))
					j++;
				fTokens.push_back(expression.substr(i, j - i));
				i = j;
			} else {
				i++;
			}
		}
	}

	bool Value() { return _Or(); }

private:
	std::string _Next()
	{
		return fPos < fTokens.size() ? fTokens[fPos++] : "";
	}

	std::string _Peek() const
	{
		return fPos < fTokens.size() ? fTokens[fPos] : "";
	}

	bool _Primary()
	{
		std::string token = _Next();
		if (token == "!")
			return !_Primary();
		if (token == "(") {
			bool value = _Or();
			_Next();
			return value;
		}
		return token == "env_firefox";
	}

	bool _And()
	{
		bool value = _Primary();
		while (_Peek() == "&&") {
			_Next();
			value = _Primary() && value;
		}
		return value;
	}

	bool _Or()
	{
		bool value = _And();
		while (_Peek() == "||") {
			_Next();
			value = _And() || value;
		}
		return value;
	}

	std::vector<std::string> fTokens;
	size_t fPos = 0;
};


// Ported from adblock-rust src/lists.rs detect_filter_type.
enum FilterType { kComment, kCosmetic, kNetworkFilter, kUnsupportedFilter };

FilterType
DetectFilterType(const std::string& line)
{
	if (line.size() == 1 || line[0] == '!'
		|| (line[0] == '#' && std::isspace((unsigned char)line[1]))
		|| StartsWith(line, "[Adblock"))
		return kComment;
	if (line[0] == '|' || StartsWith(line, "@@|"))
		return kNetworkFilter;
	size_t sharp = line.find('#');
	if (sharp != std::string::npos) {
		size_t next = line.find('#', sharp + 1);
		if (next != std::string::npos && next <= sharp + 4)
			return kCosmetic;
	}
	if (line.find("$$") != std::string::npos)
		return kUnsupportedFilter;
	return kNetworkFilter;
}


// Whether WebKit's URL filter parser takes a /regex/ filter's source:
// no alternation, counted repetition, built-in classes, word boundaries,
// groups with (?...), back references, and ^ and $ only at the ends.
bool
IsWebKitRegex(const std::string& source)
{
	if (source.empty() || !IsASCII(source))
		return false;
	for (size_t i = 0; i < source.size(); i++) {
		char c = source[i];
		if (c == '\\') {
			if (i + 1 >= source.size())
				return false;
			char e = source[++i];
			if (std::isalnum((unsigned char)e))
				return false;
			continue;
		}
		if (c == '|' || c == '{' || c == '}')
			return false;
		if (c == '(' && i + 1 < source.size() && source[i + 1] == '?')
			return false;
		if (c == '^' && i != 0 && source[i - 1] != '[')
			return false;
		if (c == '$' && i != source.size() - 1)
			return false;
	}
	return true;
}

}	// namespace


std::string
JSONString(const std::string& text)
{
	std::string out = "\"";
	for (unsigned char c : text) {
		switch (c) {
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if (c < 0x20) {
					char escaped[8];
					snprintf(escaped, sizeof(escaped), "\\u%04x", c);
					out += escaped;
				} else
					out += (char)c;
		}
	}
	return out + "\"";
}


std::string
PatternToURLFilter(const std::string& pattern, bool matchCase)
{
	size_t start = 0;
	size_t end = pattern.size();
	std::string out;
	bool anchored = false;
	if (StartsWith(pattern, "||")) {
		// Any scheme, then the host or one of its subdomains.
		start = 2;
		out = "^[^:]+://+([^:/]+\\.)?";
		anchored = true;
	} else if (StartsWith(pattern, "|")) {
		start = 1;
		out = "^";
		anchored = true;
	}
	bool endAnchor = end > start && pattern[end - 1] == '|';
	if (endAnchor)
		end--;
	while (end > start && pattern[end - 1] == '*') {
		end--;
		endAnchor = false;
	}
	if (!anchored) {
		while (start < end && pattern[start] == '*')
			start++;
	}
	if (start == end)
		return StartsWith(pattern, "||") ? "" : ".*";

	// Whether anything but ".*" and the optional end separator is left:
	// WebKit refuses filters that match every URL in other ways.
	bool hasCharacters = anchored && out != "^";
	for (size_t i = start; i < end; i++) {
		unsigned char c = pattern[i];
		if (c >= 0x80)
			return "";
		if (c == '*') {
			out += ".*";
		} else if (c == '^') {
			// A separator: anything but a letter, digit, or _ - . %; at the
			// end it also matches the end of the address.
			if (i == end - 1 && !endAnchor) {
				out += "([^a-zA-Z0-9_.%-].*)?$";
				return hasCharacters ? out : ".*";
			}
			out += "[^a-zA-Z0-9_.%-]";
			hasCharacters = true;
		} else if (strchr(".+?()[]{}\\$|", c) != NULL) {
			out += '\\';
			out += (char)c;
			hasCharacters = true;
		} else {
			out += matchCase ? (char)c : (char)std::tolower(c);
			hasCharacters = true;
		}
	}
	if (endAnchor)
		out += "$";
	return hasCharacters ? out : ".*";
}


// Splits the inside of "+js(...)" into its arguments, the way uBlock
// Origin's wiki describes the syntax (PowerNet's splitScriptletArgs).
std::vector<std::string>
SplitScriptletArgs(const std::string& inner)
{
	std::vector<std::string> args;
	size_t i = 0;
	size_t n = inner.size();
	for (;;) {
		while (i < n && (inner[i] == ' ' || inner[i] == '\t'))
			i++;
		bool taken = false;
		std::string arg;
		if (i < n && (inner[i] == '\'' || inner[i] == '"' || inner[i] == '`')) {
			// Quoted: up to the matching unescaped quote, if only spaces
			// and then a comma or the end follow it.
			char quote = inner[i];
			size_t j = i + 1;
			std::string out;
			for (; j < n; j++) {
				if (inner[j] == '\\' && j + 1 < n && inner[j + 1] == quote) {
					out += quote;
					j++;
				} else if (inner[j] == quote)
					break;
				else
					out += inner[j];
			}
			size_t k = j + 1;
			while (k < n && (inner[k] == ' ' || inner[k] == '\t'))
				k++;
			if (j < n && (k >= n || inner[k] == ',')) {
				arg = out;
				i = k;
				taken = true;
			}
		}
		if (!taken) {
			std::string out;
			for (; i < n; i++) {
				if (inner[i] == '\\' && i + 1 < n && inner[i + 1] == ',') {
					out += ',';
					i++;
				} else if (inner[i] == ',')
					break;
				else
					out += inner[i];
			}
			arg = Trim(out);
		}
		args.push_back(arg);
		if (i >= n)
			break;
		i++;	// the comma
	}
	return args;
}


std::string
FilterConverter::CanonicalScriptletName(const std::string& name)
{
	std::string plain = EndsWith(name, ".js") ? name.substr(0, name.size() - 3)
		: name;
	for (const auto& scriptlet : kScriptlets) {
		if (plain == scriptlet.name)
			return scriptlet.name;
		for (const char* alias : scriptlet.aliases) {
			if (alias != NULL && plain == alias)
				return scriptlet.name;
		}
	}
	return "";
}


namespace {

// Calls handle(line) for each line of a list that "!#if" directives leave
// in; directives themselves are passed too, "!#if" ones excepted.
template<typename Handler>
void
ForEachActiveLine(const std::string& text, Handler handle)
{
	// "!#if" nesting: per open block, whether its parent was taken and its
	// condition.
	std::vector<std::pair<bool, bool>> conditions;
	bool active = true;
	size_t pos = 0;
	while (pos < text.size()) {
		size_t eol = text.find_first_of("\r\n", pos);
		if (eol == std::string::npos)
			eol = text.size();
		std::string line = Trim(text.substr(pos, eol - pos));
		pos = eol + 1;
		if (line.empty())
			continue;
		if (StartsWith(line, "!#if ")) {
			conditions.push_back({ active, Condition(line.substr(5)).Value() });
		} else if (StartsWith(line, "!#else")) {
			if (!conditions.empty())
				conditions.back().second = !conditions.back().second;
		} else if (StartsWith(line, "!#endif")) {
			if (!conditions.empty())
				conditions.pop_back();
		} else {
			if (active)
				handle(line);
			continue;
		}
		active = conditions.empty()
			|| (conditions.back().first && conditions.back().second);
	}
}

}	// namespace


std::vector<std::string>
IncludedLists(const std::string& text)
{
	std::vector<std::string> names;
	ForEachActiveLine(text, [&names](const std::string& line) {
		if (StartsWith(line, "!#include "))
			names.push_back(Trim(line.substr(10)));
	});
	return names;
}


void
FilterConverter::AddList(const std::string& text, bool trusted)
{
	ForEachActiveLine(text, [this, trusted](const std::string& line) {
		if (_Cancelled())
			return;
		switch (DetectFilterType(line)) {
			case kComment:
				break;
			case kUnsupportedFilter:
				fStats.unsupported++;
				break;
			case kCosmetic:
				try {
					_AddCosmetic(line, trusted);
				} catch (const Unsupported&) {
					fStats.unsupported++;
				}
				break;
			case kNetworkFilter:
				try {
					_AddNetwork(line);
				} catch (const Unsupported&) {
					fStats.unsupported++;
				}
				break;
		}
	});
}


// Ported from adblock-rust AbstractNetworkFilter::parse and
// NetworkFilter::parse, by way of PowerNet's parseNetworkFilter.
void
FilterConverter::_AddNetwork(const std::string& line)
{
	size_t start = 0;
	bool exception = false;
	if (StartsWith(line, "@@")) {
		start = 2;
		exception = true;
	}

	std::string pattern = line.substr(start);
	std::string rawOptions;
	bool hasOptions = false;
	size_t dollar = line.rfind('$');
	if (dollar != std::string::npos && dollar >= start) {
		std::string after = line.substr(dollar + 1);
		// Not when the $ is part of a /regex/: after it, options start
		// like ~?name followed by =, a comma or the end.
		size_t k = !after.empty() && after[0] == '~' ? 1 : 0;
		size_t nameStart = k;
		while (k < after.size() && (std::isalnum((unsigned char)after[k])
				|| after[k] == '-'))
			k++;
		bool looksLikeOptions = k > nameStart
			&& (k == after.size() || after[k] == '=' || after[k] == ',');
		bool regexBody = line[start] == '/' && line.back() == '/'
			&& !looksLikeOptions;
		if (!regexBody) {
			rawOptions = after;
			pattern = line.substr(start, dollar - start);
			hasOptions = true;
		}
	}

	std::set<std::string> types;
	std::set<std::string> notTypes;
	bool document = false;
	bool notDocument = false;
	bool important = false;
	bool matchCase = false;
	bool badFilter = false;
	bool elementHiding = false;
	bool genericHiding = false;
	bool thirdParty = true;
	bool firstParty = true;
	std::vector<std::string> domains;
	std::vector<std::string> notDomains;
	std::vector<std::string> idOptions;

	if (hasOptions) {
		if (rawOptions.empty())
			throw Unsupported();
		for (const std::string& raw : Split(rawOptions, ',')) {
			bool negation = !raw.empty() && raw[0] == '~';
			std::string option = negation ? raw.substr(1) : raw;
			std::string value;
			size_t eq = option.find('=');
			if (eq != std::string::npos) {
				value = option.substr(eq + 1);
				option = option.substr(0, eq);
			}
			option = Lower(option);
			if (option == "badfilter") {
				if (negation || eq != std::string::npos)
					throw Unsupported();
				badFilter = true;
				continue;
			}
			idOptions.push_back(Lower(raw));

			const char* type = NULL;
			for (const auto& entry : kTypes) {
				if (option == entry.option)
					type = entry.type;
			}
			if (type != NULL && eq == std::string::npos) {
				(negation ? notTypes : types).insert(type);
				continue;
			}
			if (option == "domain" || option == "from") {
				if (negation || value.empty())
					throw Unsupported();
				for (const std::string& part : Split(value, '|')) {
					bool negated = !part.empty() && part[0] == '~';
					std::string domain = Lower(negated ? part.substr(1) : part);
					(negated ? notDomains : domains).push_back(
						DomainCondition(domain));
				}
			} else if (eq != std::string::npos) {
				throw Unsupported();
			} else if (option == "important" && !negation) {
				important = true;
			} else if (option == "match-case" && !negation) {
				matchCase = true;
			} else if (option == "third-party" || option == "3p") {
				(negation ? thirdParty : firstParty) = false;
			} else if (option == "first-party" || option == "1p") {
				(negation ? firstParty : thirdParty) = false;
			} else if ((option == "generichide" || option == "ghide") && !negation) {
				genericHiding = true;
			} else if ((option == "elemhide" || option == "ehide") && !negation) {
				elementHiding = true;
			} else if (option == "document" || option == "doc") {
				(negation ? notDocument : document) = true;
			} else if (option == "all" && !negation) {
				document = true;
				for (const char* t : kNetworkTypes)
					types.insert(t);
			} else {
				// popup, csp, redirect, removeparam, method, header, ...
				throw Unsupported();
			}
		}
	}
	if ((genericHiding || elementHiding) && !exception)
		throw Unsupported();
	if (!thirdParty && !firstParty)
		throw Unsupported();

	std::sort(idOptions.begin(), idOptions.end());
	std::string id = (exception ? "@@" : "") + pattern;
	for (const std::string& option : idOptions)
		id += "$" + option;
	if (badFilter) {
		fBadFilters.insert(id);
		return;
	}

	// The URL filter
	std::string urlFilter;
	if (pattern.size() > 1 && pattern[0] == '/' && pattern.back() == '/') {
		std::string source = pattern.substr(1, pattern.size() - 2);
		if (!IsWebKitRegex(source))
			throw Unsupported();
		urlFilter = source;
	} else {
		if (!IsASCII(pattern))
			throw Unsupported();
		urlFilter = PatternToURLFilter(pattern, matchCase);
		if (urlFilter.empty())
			throw Unsupported();
	}

	NetworkFilter filter;
	filter.id = id;
	filter.exception = exception;
	filter.important = important && !exception;

	// Page-wide exceptions name the page in if-top-url.
	if (exception && (document || elementHiding || genericHiding)) {
		if (!domains.empty() || !notDomains.empty())
			throw Unsupported();
		filter.scope = document ? kPage : elementHiding ? kElementHiding
			: kGenericHiding;
		std::string trigger = "{\"url-filter\":\".*\",\"if-top-url\":["
			+ JSONString(urlFilter) + "]";
		if (matchCase)
			trigger += ",\"top-url-filter-is-case-sensitive\":true";
		filter.triggers.push_back(trigger + "}");
		fNetwork.push_back(filter);
		fStats.network++;
		return;
	}

	// The request types. No type named: every type but the page itself.
	std::set<std::string> resolved = types;
	if (resolved.empty() || !notTypes.empty()) {
		if (resolved.empty()) {
			for (const char* t : kNetworkTypes)
				resolved.insert(t);
		}
		for (const std::string& t : notTypes)
			resolved.erase(t);
	}
	if (document && !notDocument)
		resolved.insert("top-document");
	if (resolved.empty())
		throw Unsupported();

	std::string trigger = "{\"url-filter\":" + JSONString(urlFilter);
	if (matchCase)
		trigger += ",\"url-filter-is-case-sensitive\":true";
	trigger += ",\"resource-type\":"
		+ JSONList(std::vector<std::string>(resolved.begin(), resolved.end()));
	if (!thirdParty)
		trigger += ",\"load-type\":[\"first-party\"]";
	else if (!firstParty)
		trigger += ",\"load-type\":[\"third-party\"]";

	if (!domains.empty())
		filter.triggers.push_back(trigger + ",\"if-domain\":" + JSONList(domains) + "}");
	else if (!notDomains.empty())
		filter.triggers.push_back(trigger + ",\"unless-domain\":" + JSONList(notDomains) + "}");
	else
		filter.triggers.push_back(trigger + "}");
	fNetwork.push_back(filter);

	// $domain=a.com|~b.a.com: the rule for a.com, and an exception for
	// b.a.com.
	if (!domains.empty() && !notDomains.empty() && !exception) {
		NetworkFilter notHere;
		notHere.id = id;
		notHere.exception = true;
		notHere.triggers.push_back(trigger + ",\"if-domain\":" + JSONList(notDomains) + "}");
		fNetwork.push_back(notHere);
	}
	fStats.network++;
}


// Ported from adblock-rust CosmeticFilter::parse, by way of PowerNet's
// parseCosmeticFilter.
void
FilterConverter::_AddCosmetic(const std::string& line, bool trusted)
{
	size_t sharp = line.find('#');
	size_t second = line.find('#', sharp + 1);
	if (second == std::string::npos)
		throw Unsupported();
	std::string between = line.substr(sharp + 1, second - sharp - 1);
	bool unhide = false;
	if (!between.empty() && between[0] == '@') {
		if (sharp == 0)
			throw Unsupported();	// generic unhiding
		unhide = true;
		between = between.substr(1);
	}
	if (!between.empty())
		throw Unsupported();		// #?#, #$#, #%#, ...
	std::string selector = Trim(line.substr(second + 1));
	if (selector.empty())
		throw Unsupported();

	std::vector<std::string> hosts;
	std::vector<std::string> notHosts;
	if (sharp > 0) {
		if (line[0] == '[')
			throw Unsupported();	// [$...] location modifiers
		for (const std::string& part : Split(line.substr(0, sharp), ',')) {
			if (part.empty())
				continue;
			bool negated = part[0] == '~';
			std::string host = Lower(negated ? part.substr(1) : part);
			if (host.empty() || host[0] == '/' || host.find('/') != std::string::npos
				|| host.find('*') != std::string::npos || !IsASCII(host))
				throw Unsupported();
			(negated ? notHosts : hosts).push_back(host);
		}
		if (hosts.empty() && notHosts.empty())
			throw Unsupported();
		if (unhide && !notHosts.empty())
			throw Unsupported();
	}

	if (StartsWith(selector, "+js(")) {
		if (!EndsWith(selector, ")"))
			throw Unsupported();
		std::string inner = selector.substr(4, selector.size() - 5);
		std::string rule;
		if (!Trim(inner).empty()) {
			std::vector<std::string> args = SplitScriptletArgs(inner);
			std::string name = CanonicalScriptletName(args[0]);
			if (name.empty())
				throw Unsupported();	// one the page script doesn't have
			if (StartsWith(name, "trusted-") && !trusted)
				throw Unsupported();
			args[0] = name;
			while (args.size() > 1 && args.back().empty())
				args.pop_back();
			rule = JSONList(args);
		} else if (!unhide)
			throw Unsupported();	// "+js()" is only for exceptions
		if (unhide) {
			for (const std::string& host : hosts)
				fScriptletExceptions[host].insert(rule);
		} else {
			// A scriptlet for every site would be code in every page; the
			// lists have next to none.
			if (hosts.empty())
				throw Unsupported();
			for (const std::string& host : hosts)
				fScriptlets[host].push_back(rule);
			for (const std::string& host : notHosts)
				fScriptletExceptions[host].insert(rule);
		}
		fStats.scriptlets++;
		return;
	}

	if (selector[0] == '^' || selector.find('{') != std::string::npos
		|| selector.find('}') != std::string::npos || !IsASCII(selector))
		throw Unsupported();
	for (const char* pseudo : kUnsupportedPseudo) {
		if (selector.find(pseudo) != std::string::npos)
			throw Unsupported();
	}

	if (unhide) {
		for (const std::string& host : hosts)
			fUnhide[selector].insert(host);
	} else if (hosts.empty()) {
		// ##x, or ~site##x: hidden everywhere but there.
		Hiding& hiding = fHiding[selector];
		if (notHosts.empty())
			hiding.everywhere = true;
		else
			hiding.notHosts.insert(notHosts.begin(), notHosts.end());
	} else {
		if (!notHosts.empty())
			throw Unsupported();
		fSiteHiding[selector].insert(hosts.begin(), hosts.end());
	}
	fStats.cosmetic++;
}


std::vector<std::string>
FilterConverter::_Exceptions(FilterScope scope) const
{
	std::vector<std::string> rules;
	for (const NetworkFilter& filter : fNetwork) {
		if (!filter.exception || fBadFilters.count(filter.id) > 0)
			continue;
		bool applies = filter.scope == scope || filter.scope == kPage
			|| (scope == kGenericHiding && filter.scope == kElementHiding);
		if (!applies)
			continue;
		for (const std::string& trigger : filter.triggers) {
			rules.push_back("{\"trigger\":" + trigger
				+ ",\"action\":{\"type\":\"ignore-previous-rules\"}}");
		}
	}
	return rules;
}


std::vector<std::string>
FilterConverter::NetworkRuleLists(size_t maxRules) const
{
	std::vector<std::string> blocks;
	std::vector<std::string> important;
	for (const NetworkFilter& filter : fNetwork) {
		if (_Cancelled())
			return { };
		if (filter.exception || fBadFilters.count(filter.id) > 0)
			continue;
		for (const std::string& trigger : filter.triggers) {
			std::string rule = "{\"trigger\":" + trigger
				+ ",\"action\":{\"type\":\"block\"}}";
			(filter.important ? important : blocks).push_back(rule);
		}
	}
	std::vector<std::string> exceptions = _Exceptions(kNetwork);

	// Each list: its share of the blocking rules, all exceptions, then the
	// $important rules, which exceptions don't undo.
	std::vector<std::string> lists;
	size_t perList = maxRules > exceptions.size() + important.size() + 1000
		? maxRules - exceptions.size() - important.size() : 1000;
	for (size_t first = 0; first < blocks.size() || lists.empty(); first += perList) {
		if (_Cancelled())
			return { };
		std::vector<std::string> rules(blocks.begin() + std::min(first, blocks.size()),
			blocks.begin() + std::min(first + perList, blocks.size()));
		rules.insert(rules.end(), exceptions.begin(), exceptions.end());
		rules.insert(rules.end(), important.begin(), important.end());
		if (rules.empty())
			break;
		lists.push_back(JSONList(rules, false));
	}
	return lists;
}


std::string
FilterConverter::_HidingRules(bool generic) const
{
	// Selectors with the same sites go in one rule (a few hundred at a
	// time): WebKit hides them with one style sheet per set of sites.
	std::map<std::vector<std::string>, std::vector<std::string>> groups;
	if (generic) {
		for (const auto& [selector, hiding] : fHiding) {
			std::set<std::string> except;
			if (!hiding.everywhere)
				except = hiding.notHosts;
			auto unhide = fUnhide.find(selector);
			if (unhide != fUnhide.end())
				except.insert(unhide->second.begin(), unhide->second.end());
			std::vector<std::string> sites;
			for (const std::string& host : except)
				sites.push_back("*" + host);
			groups[sites].push_back(selector);
		}
	} else {
		for (const auto& [selector, hosts] : fSiteHiding) {
			std::set<std::string> sites = hosts;
			auto unhide = fUnhide.find(selector);
			if (unhide != fUnhide.end()) {
				for (const std::string& host : unhide->second)
					sites.erase(host);
			}
			if (sites.empty())
				continue;
			std::vector<std::string> conditions;
			for (const std::string& host : sites)
				conditions.push_back("*" + host);
			groups[conditions].push_back(selector);
		}
	}

	std::vector<std::string> rules;
	for (const auto& [sites, selectors] : groups) {
		std::string trigger = "{\"url-filter\":\".*\"";
		if (!sites.empty())
			trigger += (generic ? ",\"unless-domain\":" : ",\"if-domain\":")
				+ JSONList(sites);
		trigger += "}";
		for (size_t first = 0; first < selectors.size(); first += kSelectorsPerRule) {
			std::string joined;
			for (size_t i = first; i < std::min(first + kSelectorsPerRule,
					selectors.size()); i++) {
				if (!joined.empty())
					joined += ", ";
				joined += selectors[i];
			}
			rules.push_back("{\"trigger\":" + trigger
				+ ",\"action\":{\"type\":\"css-display-none\",\"selector\":"
				+ JSONString(joined) + "}}");
		}
	}
	std::vector<std::string> exceptions = _Exceptions(
		generic ? kGenericHiding : kElementHiding);
	rules.insert(rules.end(), exceptions.begin(), exceptions.end());
	return JSONList(rules, false);
}


std::string
FilterConverter::GenericHidingRuleList() const
{
	return _HidingRules(true);
}


std::string
FilterConverter::SiteHidingRuleList() const
{
	return _HidingRules(false);
}


namespace {

// Whether host is domain or one of its subdomains.
bool
IsSubdomainOrSame(const std::string& host, const std::string& domain)
{
	return host == domain || (host.size() > domain.size()
		&& EndsWith(host, ("." + domain).c_str()));
}

}	// namespace


std::vector<ScriptletScript>
FilterConverter::ScriptletScripts() const
{
	// Whether an exception on host or a parent domain turns rule off there.
	auto turnedOff = [this](const std::string& host, const std::string& rule) {
		for (const auto& [domain, rules] : fScriptletExceptions) {
			if (IsSubdomainOrSame(host, domain)
				&& (rules.count(rule) > 0 || rules.count("") > 0))
				return true;
		}
		return false;
	};
	auto add = [](std::vector<std::string>& rules, const std::string& rule) {
		if (std::find(rules.begin(), rules.end(), rule) == rules.end())
			rules.push_back(rule);
	};

	// (rules, excluded hosts) -> hosts
	std::map<std::pair<std::vector<std::string>, std::vector<std::string>>,
		std::vector<std::string>> groups;

	// Each host runs its own rules; a parent domain's reach it through the
	// parent's URL pattern, unless an exception on the host turns them off:
	// then the parent leaves it out, and the host gets what is left.
	for (const auto& [host, own] : fScriptlets) {
		std::vector<std::string> rules;
		for (const std::string& rule : own) {
			if (!turnedOff(host, rule))
				add(rules, rule);
		}
		std::vector<std::string> excluded;
		for (const auto& entry : fScriptletExceptions) {
			if (entry.first != host && IsSubdomainOrSame(entry.first, host))
				excluded.push_back(entry.first);
		}
		if (!rules.empty())
			groups[{ rules, excluded }].push_back(host);
	}
	for (const auto& entry : fScriptletExceptions) {
		const std::string& host = entry.first;
		std::vector<std::string> rules;
		for (const auto& [domain, own] : fScriptlets) {
			if (domain == host || !IsSubdomainOrSame(host, domain))
				continue;
			for (const std::string& rule : own) {
				if (!turnedOff(host, rule))
					add(rules, rule);
			}
		}
		if (!rules.empty())
			groups[{ rules, { } }].push_back(host);
	}

	std::vector<ScriptletScript> scripts;
	for (const auto& [key, hosts] : groups) {
		ScriptletScript script;
		script.rules = JSONList(key.first, false);
		script.hosts = hosts;
		script.excludedHosts = key.second;
		scripts.push_back(script);
	}
	return scripts;
}


std::string
Fingerprint(const std::string& text)
{
	uint64_t hash = 0xcbf29ce484222325ULL;
	for (unsigned char c : text) {
		hash ^= c;
		hash *= 0x100000001b3ULL;
	}
	char hex[17];
	snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)hash);
	return hex;
}


RuleListAction
ChooseAction(const std::string& wanted, const std::string& applied,
	const std::string& stored)
{
	if (applied == wanted)
		return kKeepRuleList;
	return stored == wanted ? kLookUpRuleList : kCompileRuleList;
}

}	// namespace Shields
