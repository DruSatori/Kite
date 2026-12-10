/*
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 */

#include "ShieldsSettingsView.h"

#include <Box.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <LayoutBuilder.h>
#include <SeparatorView.h>
#include <StringView.h>

#include "ShieldsManager.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Shields"

namespace {

enum {
	MSG_ENABLED_CHANGED		= 'sfen',
	MSG_LIST_CHANGED		= 'sfls',
	MSG_UPDATE_LISTS		= 'sfup'
};

}


ShieldsSettingsView::ShieldsSettingsView(float spacing)
	:
	BView(B_TRANSLATE("Shields"), 0)
		// BTabView labels a page with its view's name
{

	fEnabled = new BCheckBox("enabled",
		B_TRANSLATE("Block ads and trackers, and hide ad boxes"),
		new BMessage(MSG_ENABLED_CHANGED));

	BStringView* listsLabel = new BStringView("lists label",
		B_TRANSLATE("Filter lists:"));
	BGroupLayout* lists = BLayoutBuilder::Group<>(B_VERTICAL, 0);
	ShieldsManager* shields = ShieldsManager::Default();
	BMessage info;
	if (shields != NULL)
		shields->GetLists(&info);
	const char* id;
	for (int32 i = 0; info.FindString("id", i, &id) == B_OK; i++) {
		BMessage* message = new BMessage(MSG_LIST_CHANGED);
		message->AddString("id", id);
		BCheckBox* box = new BCheckBox(id, info.GetString("title", i, id),
			message);
		fLists.push_back(box);
		lists->AddView(box);
	}

	fUpdateButton = new BButton("update", B_TRANSLATE("Update lists now"),
		new BMessage(MSG_UPDATE_LISTS));
	fStatus = new BStringView("status", "");
	fStatus->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));

	BStringView* note = new BStringView("note",
		B_TRANSLATE("Turn Shields off for a site with the shield in the "
			"navigation bar."));

	BLayoutBuilder::Group<>(this, B_VERTICAL, spacing)
		.Add(fEnabled)
		.Add(new BSeparatorView(B_HORIZONTAL))
		.Add(listsLabel)
		.AddGroup(B_HORIZONTAL)
			.AddStrut(spacing)
			.Add(lists)
		.End()
		.AddGroup(B_HORIZONTAL)
			.Add(fUpdateButton)
			.AddGlue()
		.End()
		.Add(fStatus)
		.AddGlue()
		.Add(note)
		.SetInsets(spacing);
}


void
ShieldsSettingsView::AttachedToWindow()
{
	BView::AttachedToWindow();
	fEnabled->SetTarget(this);
	fUpdateButton->SetTarget(this);
	for (BCheckBox* box : fLists)
		box->SetTarget(this);
	if (ShieldsManager* shields = ShieldsManager::Default())
		shields->AddListener(BMessenger(this));
	_Update();
}


void
ShieldsSettingsView::DetachedFromWindow()
{
	if (ShieldsManager* shields = ShieldsManager::Default())
		shields->RemoveListener(BMessenger(this));
	BView::DetachedFromWindow();
}


void
ShieldsSettingsView::MessageReceived(BMessage* message)
{
	ShieldsManager* shields = ShieldsManager::Default();
	switch (message->what) {
		case MSG_ENABLED_CHANGED:
			if (shields != NULL)
				shields->SetEnabled(fEnabled->Value() == B_CONTROL_ON);
			break;
		case MSG_LIST_CHANGED:
		{
			BCheckBox* box = NULL;
			if (shields != NULL && message->FindPointer("source",
					(void**)&box) == B_OK) {
				shields->SetListEnabled(message->GetString("id", ""),
					box->Value() == B_CONTROL_ON);
			}
			break;
		}
		case MSG_UPDATE_LISTS:
			if (shields != NULL)
				shields->UpdateNow();
			break;
		case SHIELDS_CHANGED:
			_Update();
			break;
		default:
			BView::MessageReceived(message);
	}
}


void
ShieldsSettingsView::_Update()
{
	ShieldsManager* shields = ShieldsManager::Default();
	if (shields == NULL)
		return;
	bool enabled = shields->Enabled();
	fEnabled->SetValue(enabled ? B_CONTROL_ON : B_CONTROL_OFF);
	BMessage info;
	shields->GetLists(&info);
	for (size_t i = 0; i < fLists.size(); i++) {
		fLists[i]->SetValue(info.GetBool("enabled", i, false)
			? B_CONTROL_ON : B_CONTROL_OFF);
		fLists[i]->SetEnabled(enabled);
	}
	fUpdateButton->SetEnabled(enabled);
	fStatus->SetText(shields->Status());
}
