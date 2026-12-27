/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 * SPDX-License-Identifier: MPL-2.0
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 */
#ifndef SHIELDS_FILTERS_H
#define SHIELDS_FILTERS_H

// Shields' filter lists (EasyList, EasyPrivacy, uBlock filters: Adblock Plus
// and uBlock Origin syntax) turned into what WebKit applies itself: content
// blocker rule lists (the JSON of Safari's content blockers) for blocking
// and hiding, and a table of scriptlets for a page script to run.
//
// Portable C++17, no Haiku headers, so it is tested on any host
// (tests/ShieldsFiltersTest.cpp).

#include <atomic>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Shields {

// Scriptlets for a set of sites: rules is a JSON array of [name, args...]
// arrays; the page script runs them on hosts and their subdomains, but not
// on excludedHosts (sites with exceptions) and theirs.
struct ScriptletScript {
	std::string			rules;
	std::vector<std::string> hosts;
	std::vector<std::string> excludedHosts;
};

struct ConvertStats {
	int					network = 0;		// network filters turned into rules
	int					cosmetic = 0;		// element hiding filters
	int					scriptlets = 0;		// +js(...) filters
	int					unsupported = 0;	// filters WebKit can't express
};

class FilterConverter {
public:
	// Once *cancel is true (set from any thread) the methods return early:
	// what they gave is incomplete, and must not be used.
	explicit			FilterConverter(const std::atomic<bool>* cancel = nullptr)
							: fCancel(cancel) {}

	// Adds a list. trusted: it may use trusted-* scriptlets (uBlock
	// Origin's own lists only). Lists added later see the exceptions of
	// earlier ones and the other way round: everything is combined.
	void				AddList(const std::string& text, bool trusted);

	// Content blocker rule lists, each a JSON array for
	// BWebPage::SetContentRuleList(). Blocking rules are split into lists
	// of at most maxRules; every list repeats the exceptions, which only
	// apply within their own list.
	std::vector<std::string> NetworkRuleLists(size_t maxRules = 50000) const;
	// Element hiding: generic hiding, which $generichide turns off, and
	// hiding for named sites.
	std::string			GenericHidingRuleList() const;
	std::string			SiteHidingRuleList() const;

	// The scriptlets, with their exceptions applied, by sets of sites that
	// run the same ones.
	std::vector<ScriptletScript> ScriptletScripts() const;

	const ConvertStats&	Stats() const { return fStats; }

	// The canonical name of a scriptlet the page script has
	// ("set" -> "set-constant"), or "".
	static std::string	CanonicalScriptletName(const std::string& name);

private:
	// A network filter, as WebKit triggers: block (or, for an exception,
	// ignore-previous-rules) rules, one per trigger.
	enum FilterScope {
		kNetwork,		// requests
		kPage,			// @@...$document: everything on the page
		kElementHiding,	// @@...$elemhide: element hiding on the page
		kGenericHiding	// @@...$generichide: generic element hiding
	};
	struct NetworkFilter {
		std::string		id;				// the line without $badfilter
		std::vector<std::string> triggers;
		bool			exception = false;
		bool			important = false;
		FilterScope		scope = kNetwork;
	};
	struct Hiding {
		bool			everywhere = false;	// ##x
		std::set<std::string> notHosts;		// ~site##x
	};

	bool				_Cancelled() const { return fCancel != nullptr && *fCancel; }
	void				_AddNetwork(const std::string& line);
	void				_AddCosmetic(const std::string& line, bool trusted);
	std::vector<std::string> _Exceptions(FilterScope scope) const;
	std::string			_HidingRules(bool generic) const;

	const std::atomic<bool>* fCancel;
	std::vector<NetworkFilter> fNetwork;
	std::set<std::string> fBadFilters;

	// selector -> where it is hidden: generic hiding, hiding for sites,
	// and sites that unhide it (site#@#selector)
	std::map<std::string, Hiding> fHiding;
	std::map<std::string, std::set<std::string>> fSiteHiding;
	std::map<std::string, std::set<std::string>> fUnhide;

	// host -> scriptlet rules (the JSON text of [name, args...]); in
	// exceptions, "" turns all off
	std::map<std::string, std::vector<std::string>> fScriptlets;
	std::map<std::string, std::set<std::string>> fScriptletExceptions;

	ConvertStats		fStats;
};

// The lists a list includes ("!#include name", relative to its address),
// those that "!#if" directives don't leave out, in order.
std::vector<std::string> IncludedLists(const std::string& text);

// A short fingerprint of a rule list (64-bit FNV-1a, in hex), to tell
// whether WebKit must compile it again.
std::string			Fingerprint(const std::string& text);

// What to do with a rule list, given the fingerprints of its new JSON, of
// the list WebKit applies now and of the one in its store ("": none, or
// unknown because compiling it was interrupted).
enum RuleListAction { kKeepRuleList, kLookUpRuleList, kCompileRuleList };
RuleListAction		ChooseAction(const std::string& wanted,
						const std::string& applied, const std::string& stored);

// Pieces exposed for the tests.
std::vector<std::string> SplitScriptletArgs(const std::string& inner);
// The WebKit url-filter for an Adblock Plus pattern (no options, no "@@"),
// or "" if WebKit can't express it.
std::string			PatternToURLFilter(const std::string& pattern, bool matchCase);
std::string			JSONString(const std::string& text);

}	// namespace Shields

#endif	// SHIELDS_FILTERS_H
