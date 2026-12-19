// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Mac: a plain native view that cuts off whatever lies outside it (see NativeClip.h).

#include "NativeClip.h"

#import <AppKit/AppKit.h>

namespace nativeclip
{
void* createClippingView()
{
    NSView* view = [[NSView alloc] initWithFrame:NSMakeRect (0, 0, 10, 10)];
    // Views clip their subviews by default only in apps built with older SDKs: ask for it.
    if ([view respondsToSelector:@selector (setClipsToBounds:)])
        [view setValue:@YES forKey:@"clipsToBounds"];
    view.wantsLayer = YES;
    view.layer.masksToBounds = YES;
   #if __has_feature (objc_arc)
    return (__bridge_retained void*) view;
   #else
    return (void*) view;
   #endif
}

void release (void* view)
{
    if (view != nullptr)
        CFRelease ((CFTypeRef) view);
}

bool isInWindow (void* view)
{
   #if __has_feature (objc_arc)
    NSView* v = (__bridge NSView*) view;
   #else
    NSView* v = (NSView*) view;
   #endif
    return v != nil && [v window] != nil;
}
}
