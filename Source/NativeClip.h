// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Mac: a plain native view that cuts off whatever lies outside it (see ClippedHost in Main.cpp).

#pragma once

#if defined (__APPLE__)
namespace nativeclip
{
// A new NSView that clips its subviews (retained: give it back with release()).
void* createClippingView();
void release (void* view);
// True once the view is inside a window.
bool isInWindow (void* view);
}
#endif
