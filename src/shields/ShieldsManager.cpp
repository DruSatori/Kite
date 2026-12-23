/*
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 */

#include "ShieldsManager.h"

#include <Application.h>
#include <Autolock.h>
#include <Catalog.h>
#include <Directory.h>
#include <ErrorsExt.h>
#include <File.h>
#include <FindDirectory.h>
#include <Message.h>
#include <MessageRunner.h>
#include <Resources.h>
#include <Url.h>
#include <WebPage.h>

// netservices2's ExclusiveBorrow.h uses an unqualified nullptr_t, which only
// GCC's <stddef.h> puts in the global namespace; clang needs it declared.
#include <cstddef>
using std::nullptr_t;

#include <HttpRequest.h>
#include <HttpResult.h>
#include <HttpSession.h>

#include <stdio.h>

#include "ShieldsFilters.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Shields"

using namespace BPrivate::Network;

namespace {

enum {
	MSG_START				= 'shst',
	MSG_APPLY				= 'shap',
	MSG_CHECK_UPDATES		= 'shcu',
	MSG_UPDATE_NOW			= 'shun',
	MSG_DOWNLOADED			= 'shdl',
	MSG_APPLY_SCRIPTS		= 'shas',
	MSG_REMOVE_ALL			= 'shra'
};

// PowerNet's lists. uBlock Origin's own two (GPL-3.0, uBlockOrigin/uAssets)
// hold the scriptlet rules that remove YouTube's ads, and only they may use
// trusted-* scriptlets, as uBlock Origin allows only its own.
const struct {
	const char*	id;
	const char*	title;
	const char*	url;
	bool		enabled;
	bool		trusted;
} kDefaultLists[] = {
	{ "easylist", "EasyList", "https://easylist.to/easylist/easylist.txt",
		true, false },
	{ "easyprivacy", "EasyPrivacy",
		"https://easylist.to/easylist/easyprivacy.txt", true, false },
	{ "peterlowe", "Peter Lowe's ad and tracking server list",
		"https://pgl.yoyo.org/adservers/serverlist.php?hostformat=adblockplus"
			"&showintro=1&mimetype=plaintext", false, false },
	{ "fanboy-annoyance", "Fanboy's Annoyance List",
		"https://secure.fanboy.co.nz/fanboy-annoyance.txt", false, false },
	{ "ublock-filters", "uBlock filters",
		"https://ublockorigin.github.io/uAssets/filters/filters.txt", true, true },
	{ "ublock-quick-fixes", "uBlock filters - Quick fixes",
		"https://ublockorigin.github.io/uAssets/filters/quick-fixes.txt",
		true, true },
};

// Lists are fetched again after four days (EasyList's own "Expires").
const bigtime_t kListMaxAge = 4LL * 24 * 3600 * 1000000;
const bigtime_t kUpdateCheckInterval = 6LL * 3600 * 1000000;

// Bump when the conversion changes, so compiled lists are made again.
const char* const kFormatVersion = "1";

const char* const kGenericHidingList = "shields-generic-hiding";
const char* const kSiteHidingList = "shields-site-hiding";

ShieldsManager* sDefault = NULL;


BString
NetworkListName(int32 index)
{
	BString name("shields-network-");
	name << index;
	return name;
}


BString
SitePattern(const std::string& host)
{
	BString pattern("*://*.");
	pattern << host.c_str() << "/*";
	return pattern;
}


bigtime_t
Now()
{
	return (bigtime_t)real_time_clock() * 1000000;
}


// Downloads url; "" on failure, with the reason in error.
BString
Download(BHttpSession& session, const BString& url, BString& error)
{
	try {
		BHttpRequest request(BUrl(url.String(), true));
		BHttpResult result = session.Execute(std::move(request));
		int16 code = result.Status().code;
		if (code != 200) {
			error.SetToFormat("HTTP %d", code);
			return BString();
		}
		const std::optional<BString>& text = result.Body().text;
		if (!text.has_value() || text->IsEmpty()) {
			error = B_TRANSLATE("empty answer");
			return BString();
		}
		return *text;
	} catch (const BError& e) {
		error = e.Message();
	} catch (...) {
		error = B_TRANSLATE("download failed");
	}
	return BString();
}

}	// namespace


void
ShieldsManager::Start(const BPath& settingsDirectory)
{
	if (sDefault != NULL)
		return;
	BPath directory(settingsDirectory.Path(), "Shields");
	sDefault = new ShieldsManager(directory);
	sDefault->Run();
	sDefault->PostMessage(MSG_START);
}


ShieldsManager*
ShieldsManager::Default()
{
	return sDefault;
}


ShieldsManager::ShieldsManager(const BPath& directory)
	:
	BLooper("Shields", B_LOW_PRIORITY),
	fDirectory(directory),
	fLock("Shields settings"),
	fEnabled(true),
	fNetworkListCount(0),
	fFilterCount(0),
	fScripts(new std::vector<Shields::ScriptletScript>),
	fPendingLists(0),
	fCompileFailed(false),
	fDownloading(false),
	fUpdateRunner(NULL)
{
	create_directory(BPath(fDirectory.Path(), "lists").Path(), 0755);
	for (const auto& entry : kDefaultLists) {
		fLists.push_back({ entry.id, entry.title, entry.url, entry.enabled,
			entry.trusted, 0 });
	}

	// The scriptlets' page script is in the program's resources.
	size_t size;
	const void* data = be_app->AppResources()->LoadResource('TEXT',
		"shields:scriptlets", &size);
	if (data != NULL)
		fRuntime.SetTo((const char*)data, size);
	else
		fprintf(stderr, "Shields: the scriptlets resource is missing\n");
}


ShieldsManager::~ShieldsManager()
{
	delete fUpdateRunner;
	delete fScripts;
}


void
ShieldsManager::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case MSG_START:
		{
			_LoadSettings();
			BMessage check(MSG_CHECK_UPDATES);
			fUpdateRunner = new BMessageRunner(BMessenger(this), &check,
				kUpdateCheckInterval);
			if (Enabled()) {
				BWebPage::SetContentBlockingExceptions(fOffSites);
				_Apply(true);
				_CheckForUpdates(false);
			} else
				_SetStatus(B_TRANSLATE("Shields are off."));
			break;
		}
		case MSG_APPLY:
			if (Enabled()) {
				_Apply(false);
				_CheckForUpdates(false);
			}
			break;
		case MSG_APPLY_SCRIPTS:
			if (Enabled())
				_ApplyScripts();
			break;
		case MSG_REMOVE_ALL:
			_RemoveAll();
			break;
		case MSG_CHECK_UPDATES:
			if (Enabled())
				_CheckForUpdates(false);
			break;
		case MSG_UPDATE_NOW:
			if (Enabled())
				_CheckForUpdates(true);
			break;
		case MSG_DOWNLOADED:
			_Downloaded(message);
			break;
		case B_CONTENT_RULE_LIST_RESULT:
			_RuleListResult(message);
			break;
		default:
			BLooper::MessageReceived(message);
	}
}


bool
ShieldsManager::Enabled()
{
	BAutolock _(fLock);
	return fEnabled;
}


void
ShieldsManager::SetEnabled(bool enabled)
{
	{
		BAutolock _(fLock);
		if (fEnabled == enabled)
			return;
		fEnabled = enabled;
	}
	_SaveSettings();
	PostMessage(enabled ? MSG_APPLY : MSG_REMOVE_ALL);
	_Notify();
}


BString
ShieldsManager::SiteKey(const BString& url)
{
	BUrl address(url.String(), true);
	if (!address.IsValid() || !address.HasHost())
		return BString();
	BString host = address.Host();
	host.ToLower();
	if (host.StartsWith("www."))
		host.Remove(0, 4);
	return host;
}


bool
ShieldsManager::IsOff(const BString& site)
{
	BAutolock _(fLock);
	return fOffSites.HasString(site);
}


void
ShieldsManager::SetOff(const BString& site, bool off)
{
	if (site.IsEmpty())
		return;
	BStringList sites;
	{
		BAutolock _(fLock);
		if (fOffSites.HasString(site) == off)
			return;
		if (off)
			fOffSites.Add(site);
		else
			fOffSites.Remove(site);
		sites = fOffSites;
	}
	_SaveSettings();
	// From the site's next page on; the page scripts leave it out too.
	BWebPage::SetContentBlockingExceptions(sites);
	PostMessage(MSG_APPLY_SCRIPTS);
	_Notify();
}


void
ShieldsManager::GetLists(BMessage* lists)
{
	BAutolock _(fLock);
	for (const List& list : fLists) {
		lists->AddString("id", list.id);
		lists->AddString("title", list.title);
		lists->AddBool("enabled", list.enabled);
	}
}


void
ShieldsManager::SetListEnabled(const BString& id, bool enabled)
{
	{
		BAutolock _(fLock);
		for (List& list : fLists) {
			if (list.id == id)
				list.enabled = enabled;
		}
	}
	_SaveSettings();
	PostMessage(MSG_APPLY);
	_Notify();
}


void
ShieldsManager::UpdateNow()
{
	PostMessage(MSG_UPDATE_NOW);
}


BString
ShieldsManager::Status()
{
	BAutolock _(fLock);
	return fStatus;
}


void
ShieldsManager::AddListener(const BMessenger& listener)
{
	BAutolock _(fLock);
	fListeners.push_back(listener);
}


void
ShieldsManager::RemoveListener(const BMessenger& listener)
{
	BAutolock _(fLock);
	for (auto it = fListeners.begin(); it != fListeners.end(); it++) {
		if (*it == listener) {
			fListeners.erase(it);
			break;
		}
	}
}


// #pragma mark - private


void
ShieldsManager::_LoadSettings()
{
	BMessage settings;
	BFile file(BPath(fDirectory.Path(), "settings").Path(), B_READ_ONLY);
	if (file.InitCheck() != B_OK || settings.Unflatten(&file) != B_OK)
		return;

	BAutolock _(fLock);
	settings.FindBool("enabled", &fEnabled);
	fOffSites.MakeEmpty();
	BString site;
	for (int32 i = 0; settings.FindString("off site", i, &site) == B_OK; i++)
		fOffSites.Add(site);
	BStringList enabled;
	settings.FindStrings("list", &enabled);
	bool haveLists = settings.HasString("list") || settings.HasBool("no lists");
	for (List& list : fLists) {
		if (haveLists)
			list.enabled = enabled.HasString(list.id);
		BString key("updated:");
		key << list.id;
		list.updated = settings.GetInt64(key.String(), 0);
	}
	fCompiledVersion = settings.GetString("compiled", "");
	fNetworkListCount = settings.GetInt32("network lists", 0);
}


void
ShieldsManager::_SaveSettings()
{
	BMessage settings;
	{
		BAutolock _(fLock);
		settings.AddBool("enabled", fEnabled);
		for (int32 i = 0; i < fOffSites.CountStrings(); i++)
			settings.AddString("off site", fOffSites.StringAt(i));
		bool any = false;
		for (const List& list : fLists) {
			if (list.enabled) {
				settings.AddString("list", list.id);
				any = true;
			}
			BString key("updated:");
			key << list.id;
			settings.AddInt64(key.String(), list.updated);
		}
		if (!any)
			settings.AddBool("no lists", true);
		settings.AddString("compiled", fCompiledVersion);
		settings.AddInt32("network lists", fNetworkListCount);
	}
	create_directory(fDirectory.Path(), 0755);
	BFile file(BPath(fDirectory.Path(), "settings").Path(),
		B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	if (file.InitCheck() == B_OK)
		settings.Flatten(&file);
}


BPath
ShieldsManager::_ListPath(const List& list) const
{
	BString leaf(list.id);
	leaf << ".txt";
	BPath path(fDirectory.Path(), "lists");
	path.Append(leaf.String());
	return path;
}


// The list and the lists it includes, as one text.
bool
ShieldsManager::_ReadList(const List& list, BString& text) const
{
	BFile file(_ListPath(list).Path(), B_READ_ONLY);
	off_t size;
	if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK || size == 0)
		return false;
	char* buffer = text.LockBuffer(size);
	ssize_t read = file.Read(buffer, size);
	text.UnlockBuffer(read > 0 ? read : 0);
	return read == size;
}


// What the compiled rule lists were made from.
BString
ShieldsManager::_Version() const
{
	BString version(kFormatVersion);
	for (const List& list : fLists) {
		if (list.enabled)
			version << " " << list.id << ":" << list.updated;
	}
	return version;
}


/*!	Turns the lists into WebKit rule lists and page scripts. With
	useCompiled, the rule lists compiled last time are applied if they were
	made from the same lists, which saves WebKit compiling them again.
*/
void
ShieldsManager::_Apply(bool useCompiled)
{
	Shields::FilterConverter converter;
	bool any = false;
	std::vector<List> lists;
	{
		BAutolock _(fLock);
		lists = fLists;
	}
	for (const List& list : lists) {
		BString text;
		if (!list.enabled || !_ReadList(list, text))
			continue;
		converter.AddList(std::string(text.String(), text.Length()), list.trusted);
		any = true;
	}
	if (!any) {
		_RemoveAll();
		_SetStatus(B_TRANSLATE("No filter lists yet."));
		return;
	}

	*fScripts = converter.ScriptletScripts();
	_ApplyScripts();

	std::vector<std::string> network = converter.NetworkRuleLists();
	std::map<BString, BString> ruleLists;
	for (size_t i = 0; i < network.size(); i++)
		ruleLists[NetworkListName(i)] = network[i].c_str();
	ruleLists[kGenericHidingList] = converter.GenericHidingRuleList().c_str();
	ruleLists[kSiteHidingList] = converter.SiteHidingRuleList().c_str();

	// Lists from before that are no longer made
	for (int32 i = network.size(); i < fNetworkListCount; i++)
		BWebPage::RemoveContentRuleList(NetworkListName(i));

	bool lookUp;
	{
		BAutolock _(fLock);
		lookUp = useCompiled && _Version() == fCompiledVersion
			&& fNetworkListCount == (int32)network.size();
		fCompiledVersion = "";
		fNetworkListCount = network.size();
	}
	const Shields::ConvertStats& stats = converter.Stats();
	fFilterCount = stats.network + stats.cosmetic + stats.scriptlets;
	fPendingJSON.clear();
	fPendingLists = ruleLists.size();
	fCompileFailed = false;
	for (const auto& [name, json] : ruleLists) {
		if (lookUp) {
			// Compiled from the JSON only if the stored one is gone
			fPendingJSON[name] = json;
			BWebPage::SetContentRuleList(name, BString(), BMessenger(this));
		} else
			BWebPage::SetContentRuleList(name, json, BMessenger(this));
	}

	BString status;
	if (lookUp)
		status.SetToFormat(B_TRANSLATE("Using %d filters."), (int)fFilterCount);
	else {
		status.SetToFormat(B_TRANSLATE("Preparing %d filters" B_UTF8_ELLIPSIS),
			(int)fFilterCount);
	}
	_SetStatus(status);
	if (!lookUp)
		_SaveSettings();
}


// The page scripts: one per set of sites that queues its scriptlets, then
// the scriptlets' runtime, which runs the queue.
void
ShieldsManager::_ApplyScripts()
{
	BWebPage::RemoveAllUserScripts();
	if (fScripts->empty() || fRuntime.IsEmpty())
		return;

	BStringList off;
	{
		BAutolock _(fLock);
		for (int32 i = 0; i < fOffSites.CountStrings(); i++)
			off.Add(SitePattern(fOffSites.StringAt(i).String()));
	}
	BStringList allSites;
	for (const Shields::ScriptletScript& script : *fScripts) {
		BStringList sites;
		for (const std::string& host : script.hosts) {
			sites.Add(SitePattern(host));
			allSites.Add(SitePattern(host));
		}
		BStringList excluded(off);
		for (const std::string& host : script.excludedHosts)
			excluded.Add(SitePattern(host));
		BString source("(window.__kiteShieldsQueue = window.__kiteShieldsQueue"
			" || []).push.apply(window.__kiteShieldsQueue, ");
		source << script.rules.c_str() << ");";
		BWebPage::AddUserScript(source, true, true, sites, excluded);
	}
	BWebPage::AddUserScript(fRuntime, true, true, allSites, off);
}


void
ShieldsManager::_RuleListResult(BMessage* message)
{
	BString name = message->GetString("identifier", "");
	status_t status = message->GetInt32("status", B_ERROR);
	auto pending = fPendingJSON.find(name);
	if (pending != fPendingJSON.end()) {
		// A lookup: compile it if the stored one couldn't be used.
		BString json = pending->second;
		fPendingJSON.erase(pending);
		if (status != B_OK) {
			BWebPage::SetContentRuleList(name, json, BMessenger(this));
			return;
		}
	} else if (status != B_OK) {
		fprintf(stderr, "Shields: WebKit could not compile %s: %s\n",
			name.String(), message->GetString("error", ""));
		fCompileFailed = true;
	}
	if (--fPendingLists > 0)
		return;

	if (fCompileFailed) {
		_SetStatus(B_TRANSLATE("Some filters could not be used."));
		return;
	}
	{
		BAutolock _(fLock);
		fCompiledVersion = _Version();
	}
	_SaveSettings();
	BString text;
	text.SetToFormat(B_TRANSLATE("Using %d filters."), (int)fFilterCount);
	_SetStatus(text);
}


void
ShieldsManager::_RemoveAll()
{
	for (int32 i = 0; i < fNetworkListCount; i++)
		BWebPage::RemoveContentRuleList(NetworkListName(i));
	BWebPage::RemoveContentRuleList(kGenericHidingList);
	BWebPage::RemoveContentRuleList(kSiteHidingList);
	BWebPage::RemoveAllUserScripts();
	{
		BAutolock _(fLock);
		fCompiledVersion = "";
		fNetworkListCount = 0;
	}
	_SaveSettings();
	if (!Enabled())
		_SetStatus(B_TRANSLATE("Shields are off."));
}


void
ShieldsManager::_CheckForUpdates(bool force)
{
	if (fDownloading)
		return;
	BMessage* lists = new BMessage(MSG_DOWNLOADED);
	{
		BAutolock _(fLock);
		for (const List& list : fLists) {
			if (list.enabled && (force || Now() - list.updated > kListMaxAge
					|| !BEntry(_ListPath(list).Path()).Exists())) {
				lists->AddString("id", list.id);
				lists->AddString("url", list.url);
				lists->AddString("path", _ListPath(list).Path());
			}
		}
	}
	if (!lists->HasString("id")) {
		delete lists;
		return;
	}
	lists->AddMessenger("target", BMessenger(this));
	thread_id thread = spawn_thread(&_DownloadThread, "Shields download",
		B_LOW_PRIORITY, lists);
	if (thread < 0 || resume_thread(thread) != B_OK) {
		delete lists;
		return;
	}
	fDownloading = true;
	_SetStatus(B_TRANSLATE("Downloading filter lists" B_UTF8_ELLIPSIS));
}


// Downloads the lists named in the message (and the lists they include) to
// their files, then sends it back with "ok" (bool) and "error" per list.
status_t
ShieldsManager::_DownloadThread(void* data)
{
	BMessage* lists = (BMessage*)data;
	BHttpSession session;
	BString id;
	for (int32 i = 0; lists->FindString("id", i, &id) == B_OK; i++) {
		BString url = lists->GetString("url", i, "");
		BString error;
		BString text = Download(session, url, error);
		// uBlock filters keep most of their filters in lists they include,
		// named relative to their own address.
		std::string plain(text.String(), text.Length());
		for (const std::string& name : Shields::IncludedLists(plain)) {
			if (text.IsEmpty())
				break;
			BUrl included(BUrl(url.String(), true), BString(name.c_str()));
			BString more = Download(session, included.UrlString(), error);
			if (more.IsEmpty()) {
				text = "";
				break;
			}
			text << "\n" << more;
		}
		bool ok = !text.IsEmpty();
		if (ok) {
			// Written to a new file first, so a failed write keeps the old
			BString path = lists->GetString("path", i, "");
			BString temporary(path);
			temporary << ".new";
			BFile file(temporary.String(), B_WRITE_ONLY | B_CREATE_FILE
				| B_ERASE_FILE);
			ok = file.InitCheck() == B_OK
				&& file.Write(text.String(), text.Length()) == text.Length();
			if (ok) {
				BEntry entry(temporary.String());
				ok = entry.Rename(path.String(), true) == B_OK;
			}
			if (!ok)
				error = B_TRANSLATE("could not save it");
		}
		lists->AddBool("ok", ok);
		lists->AddString("error", error);
	}
	BMessenger target;
	lists->FindMessenger("target", &target);
	target.SendMessage(lists);
	delete lists;
	return B_OK;
}


void
ShieldsManager::_Downloaded(BMessage* message)
{
	fDownloading = false;
	int32 updated = 0;
	BString failures;
	BString id;
	for (int32 i = 0; message->FindString("id", i, &id) == B_OK; i++) {
		BAutolock _(fLock);
		for (List& list : fLists) {
			if (list.id != id)
				continue;
			if (message->GetBool("ok", i, false)) {
				list.updated = Now();
				updated++;
			} else {
				if (!failures.IsEmpty())
					failures << ", ";
				failures << list.title << " (" << message->GetString("error", i, "")
					<< ")";
			}
		}
	}
	_SaveSettings();
	if (updated > 0 && Enabled())
		_Apply(false);
	if (!failures.IsEmpty()) {
		BString status(B_TRANSLATE("Could not download %lists%."));
		status.ReplaceFirst("%lists%", failures);
		_SetStatus(status);
	}
}


void
ShieldsManager::_SetStatus(const BString& status)
{
	{
		BAutolock _(fLock);
		fStatus = status;
	}
	_Notify();
}


void
ShieldsManager::_Notify()
{
	std::vector<BMessenger> listeners;
	{
		BAutolock _(fLock);
		listeners = fListeners;
	}
	for (const BMessenger& listener : listeners)
		listener.SendMessage(SHIELDS_CHANGED);
}
