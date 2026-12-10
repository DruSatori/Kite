/*
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 */
#ifndef SHIELDS_BUTTON_H
#define SHIELDS_BUTTON_H

#include <String.h>
#include <View.h>

// To the window: turn Shields off ("off": bool) for "site" (string).
enum {
	SHIELDS_SET_SITE_OFF = 'shso'
};


/*!	The shield at the end of the navigation bar: the number of requests
	Shields blocked on the page, and a menu to turn Shields off for the site
	and open the settings. Grey when Shields are off for the page.
*/
class ShieldsButton : public BView {
public:
								ShieldsButton();

	virtual	void				Draw(BRect updateRect);
	virtual	void				MouseDown(BPoint where);
	virtual	BSize				MinSize();
	virtual	BSize				MaxSize();
	virtual	BSize				PreferredSize();

	// The page shown: its address and how many requests were blocked.
			void				SetPage(const BString& url, int32 blocked);

private:
			BString				fURL;
			int32				fBlocked;
};

#endif // SHIELDS_BUTTON_H
