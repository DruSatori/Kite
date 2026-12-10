/*
 * Copyright 2026, Ian Dumych, idumych@gmail.com.
 * Distributed under the terms of the MIT License.
 */

#include "ShieldsButton.h"

#include <Application.h>
#include <Catalog.h>
#include <ControlLook.h>
#include <MenuItem.h>
#include <Mime.h>
#include <PopUpMenu.h>
#include <Shape.h>
#include <Window.h>

#include "BrowserWindow.h"
#include "ShieldsManager.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Shields"


ShieldsButton::ShieldsButton()
	:
	BView("shields", B_WILL_DRAW | B_FULL_UPDATE_ON_RESIZE),
	fBlocked(0)
{
	SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	SetToolTip(B_TRANSLATE("Shields"));
}


BSize
ShieldsButton::MinSize()
{
	float size = ceilf(be_control_look->ComposeIconSize(B_MINI_ICON).Height()
		* 1.5f);
	return BSize(size, size);
}


BSize
ShieldsButton::MaxSize()
{
	return BSize(MinSize().width, B_SIZE_UNLIMITED);
}


BSize
ShieldsButton::PreferredSize()
{
	return MinSize();
}


void
ShieldsButton::SetPage(const BString& url, int32 blocked)
{
	if (url == fURL && blocked == fBlocked)
		return;
	fURL = url;
	fBlocked = blocked;
	Invalidate();
}


void
ShieldsButton::Draw(BRect updateRect)
{
	ShieldsManager* shields = ShieldsManager::Default();
	BString site = ShieldsManager::SiteKey(fURL);
	bool active = shields != NULL && shields->Enabled()
		&& (site.IsEmpty() || !shields->IsOff(site));

	BRect bounds = Bounds();
	float size = std::min(bounds.Width(), bounds.Height()) - 2;
	BRect shield(0, 0, size * 0.8f, size);
	shield.OffsetTo(bounds.left + (bounds.Width() - shield.Width()) / 2,
		bounds.top + (bounds.Height() - shield.Height()) / 2);

	// A shield: flat top, straight sides, a point at the bottom.
	BShape shape;
	float midX = (shield.left + shield.right) / 2;
	shape.MoveTo(BPoint(shield.left, shield.top + size * 0.12f));
	shape.LineTo(BPoint(midX, shield.top));
	shape.LineTo(BPoint(shield.right, shield.top + size * 0.12f));
	shape.LineTo(BPoint(shield.right, shield.top + size * 0.5f));
	BPoint curve[3] = { BPoint(shield.right, shield.top + size * 0.8f),
		BPoint(midX + size * 0.1f, shield.bottom - size * 0.05f),
		BPoint(midX, shield.bottom) };
	shape.BezierTo(curve);
	BPoint back[3] = { BPoint(midX - size * 0.1f, shield.bottom - size * 0.05f),
		BPoint(shield.left, shield.top + size * 0.8f),
		BPoint(shield.left, shield.top + size * 0.5f) };
	shape.BezierTo(back);
	shape.Close();

	SetDrawingMode(B_OP_ALPHA);
	rgb_color fill = active ? make_color(232, 92, 40)
		: tint_color(ViewColor(), B_DARKEN_2_TINT);
	SetHighColor(fill);
	FillShape(&shape);
	SetHighColor(tint_color(fill, B_DARKEN_2_TINT));
	SetPenSize(1);
	StrokeShape(&shape);

	if (active && fBlocked > 0) {
		BString count;
		if (fBlocked > 99)
			count = "99+";
		else
			count << fBlocked;
		BFont font(be_bold_font);
		font.SetSize(std::max(7.0f, size * 0.42f));
		SetFont(&font);
		font_height height;
		font.GetHeight(&height);
		float width = font.StringWidth(count.String());
		SetHighColor(255, 255, 255);
		DrawString(count.String(), BPoint(midX - width / 2,
			shield.top + size * 0.45f + (height.ascent - height.descent) / 2));
	}
}


void
ShieldsButton::MouseDown(BPoint)
{
	ShieldsManager* shields = ShieldsManager::Default();
	if (shields == NULL)
		return;
	BString site = ShieldsManager::SiteKey(fURL);

	BPopUpMenu* menu = new BPopUpMenu("shields", false, false);
	if (!shields->Enabled()) {
		BMenuItem* item = new BMenuItem(B_TRANSLATE("Shields are off"), NULL);
		item->SetEnabled(false);
		menu->AddItem(item);
	} else if (!site.IsEmpty()) {
		BString label(B_TRANSLATE("Shields on for %site%"));
		label.ReplaceFirst("%site%", site);
		BMessage* message = new BMessage(SHIELDS_SET_SITE_OFF);
		message->AddString("site", site);
		bool off = shields->IsOff(site);
		message->AddBool("off", !off);
		BMenuItem* item = new BMenuItem(label, message);
		item->SetMarked(!off);
		item->SetTarget(Window());
		menu->AddItem(item);

		BString blocked;
		if (fBlocked == 1)
			blocked = B_TRANSLATE("1 request blocked on this page");
		else {
			blocked = B_TRANSLATE("%count% requests blocked on this page");
			BString count;
			count << fBlocked;
			blocked.ReplaceFirst("%count%", count);
		}
		BMenuItem* info = new BMenuItem(blocked, NULL);
		info->SetEnabled(false);
		menu->AddItem(info);
	}
	menu->AddSeparatorItem();
	BMessage* settings = new BMessage(SHOW_SETTINGS_WINDOW);
	settings->AddString("page", "shields");
	BMenuItem* item = new BMenuItem(
		B_TRANSLATE("Shields settings" B_UTF8_ELLIPSIS), settings);
	item->SetTarget(Window());
	menu->AddItem(item);

	menu->SetAsyncAutoDestruct(true);
	menu->Go(ConvertToScreen(Bounds().LeftBottom()), true, true,
		ConvertToScreen(Bounds()), true);
}
