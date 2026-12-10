/*
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 */
#ifndef SHIELDS_SETTINGS_VIEW_H
#define SHIELDS_SETTINGS_VIEW_H

#include <View.h>

#include <vector>

class BButton;
class BCheckBox;
class BStringView;


/*!	The Shields page of the settings window. Its changes take effect at once
	(Shields keeps its own settings), so Apply and Revert don't concern it.
*/
class ShieldsSettingsView : public BView {
public:
								ShieldsSettingsView(float spacing);

	virtual	void				AttachedToWindow();
	virtual	void				DetachedFromWindow();
	virtual	void				MessageReceived(BMessage* message);

private:
			void				_Update();

			BCheckBox*			fEnabled;
			std::vector<BCheckBox*> fLists;
			BButton*			fUpdateButton;
			BStringView*		fStatus;
};

#endif // SHIELDS_SETTINGS_VIEW_H
