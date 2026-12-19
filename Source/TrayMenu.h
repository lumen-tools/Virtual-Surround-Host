// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The tray / menu bar icon's right-click menu as a native menu: Windows look and size (light or
// dark like the system's own menus) on Windows, a normal macOS menu on the Mac.

#pragma once

#include <string>
#include <vector>

namespace traymenu
{
// Shows the menu at the mouse position and waits for a choice. Returns the chosen item
// (1 = first item), or 0 if the menu was closed without a choice. The first item is shown in
// bold as the default action (what a click on the icon does), like Windows' own tray menus.
// On the Mac, nativeWindow is not used.
int show (void* nativeWindow, const std::vector<std::wstring>& items);

// Counts mouse clicks and wheel turns in every window of this app - also in plugin windows, whose
// native views JUCE does not see (on the Mac it does not even see their mouse buttons). Starts
// counting at the first call (call it from the message thread).
unsigned int mouseActionCount();

#if defined (__APPLE__)
// Sends the app an (empty) event, so a requested quit happens at once.
void wakeEventLoop();

// True while a mouse button is held down.
bool mouseButtonDown();

// Shows or hides the app's Dock icon (hidden: the app lives only in the menu bar).
void setDockIconVisible (bool visible);
#endif

#if defined (_WIN32)
// Shows the window and brings it in front of all other programs (also when Windows would only let
// its taskbar button flash).
void bringToFront (void* nativeWindow);
#endif
}
