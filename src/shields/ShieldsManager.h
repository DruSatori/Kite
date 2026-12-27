/*
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 */
#ifndef SHIELDS_MANAGER_H
#define SHIELDS_MANAGER_H

#include <Locker.h>
#include <Looper.h>
#include <Messenger.h>
#include <Path.h>
#include <String.h>
#include <StringList.h>

#include <map>
#include <vector>

class BMessageRunner;

namespace Shields {
struct ScriptletScript;
}

enum {
	// To listeners (AddListener()) when the settings or the status change.
	SHIELDS_CHANGED = 'shch',
	// To Start()'s ready target, once, when the rule lists compiled last
	// time are applied (or there are none), so the first pages are blocked.
	SHIELDS_READY = 'shrd'
};


/*!	Shields: blocks ads and trackers with the EasyList, EasyPrivacy and
	uBlock filters lists, hides leftover ad boxes, and runs the lists'
	scriptlets (which remove YouTube's ads), as PowerNet's Shields does.

	It downloads the lists, keeps them under the settings folder and fetches
	them again when they are four days old. The filters become WebKit content
	rule lists, which WebKit compiles and applies itself
	(BWebPage::SetContentRuleList()), and page scripts
	(BWebPage::AddUserScript()). A site can have Shields off.

	The methods may be called from any thread.
*/
class ShieldsManager : public BLooper {
public:
	// Starts Shields once, after BWebSettings::SetPersistentStoragePath().
	static	void				Start(const BPath& settingsDirectory,
									const BMessenger& ready);
	static	ShieldsManager*		Default();
	// Before the application is deleted: Shields drops what it is doing,
	// and ~BApplication() then waits for its thread, after the windows'.
	static	void				PrepareToQuit();
	// Whether a download is still running after that. It can wait for the
	// network for long, so the program must exit without cleaning up.
	static	bool				IsDownloading();

	virtual	void				MessageReceived(BMessage* message);

			bool				Enabled();
			void				SetEnabled(bool enabled);

	// The key a site is kept under: its host without "www.".
	static	BString				SiteKey(const BString& url);
			bool				IsOff(const BString& site);
			void				SetOff(const BString& site, bool off);

	// "id", "title" (string) and "enabled" (bool), one each per list.
			void				GetLists(BMessage* lists);
			void				SetListEnabled(const BString& id, bool enabled);
			void				UpdateNow();

	// What Shields is doing, or what it last did, for the settings window.
			BString				Status();

			void				AddListener(const BMessenger& listener);
			void				RemoveListener(const BMessenger& listener);

private:
	struct List {
		BString			id;
		BString			title;
		BString			url;
		bool			enabled;
		bool			trusted;
		bigtime_t		updated;
	};

	struct Pending {
		BString			hash;
		BString			json;	// to compile it if a lookup fails
	};

								ShieldsManager(const BPath& directory);
	virtual						~ShieldsManager();

			void				_LoadSettings();
			void				_SaveSettings();
			BPath				_ListPath(const List& list) const;
			bool				_ReadList(const List& list, BString& text) const;
			void				_LoadScripts();
			void				_SaveScripts();

			void				_ApplyStored();
			void				_Apply();
			void				_ApplyScripts();
			void				_RuleListResult(BMessage* message);
			void				_RemoveAll();
			void				_CheckForUpdates(bool force);
	static	status_t			_DownloadThread(void* data);
			void				_Downloaded(BMessage* message);
			void				_TellReady();
			void				_SetStatus(const BString& status);
			void				_Notify();

			BPath				fDirectory;
			BLocker				fLock;
				// guards the settings below, read from other threads
			bool				fEnabled;
			BStringList			fOffSites;
			std::vector<List>	fLists;
			BString				fStatus;
			std::map<BString, BString> fCompiled;
				// rule list -> fingerprint of the JSON its stored compiled
				// list was made from, "" while it is being compiled;
				// written by the looper only
			int32				fFilterCount;

			std::vector<Shields::ScriptletScript>* fScripts;
			BString				fRuntime;
			std::map<BString, BString> fApplied;
				// rule lists WebKit applies now -> their fingerprints
			std::map<BString, Pending> fPending;
				// rule lists being looked up or compiled
			bool				fApplyAgain;
				// _Apply() waits until fPending is done
			bool				fCompileFailed;
			BMessenger			fReady;
			bool				fDownloading;
			BMessageRunner*		fUpdateRunner;
			std::vector<BMessenger> fListeners;
};

#endif // SHIELDS_MANAGER_H
