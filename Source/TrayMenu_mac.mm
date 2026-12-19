// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Mac: the menu bar icon's right-click menu as a normal macOS menu (see TrayMenu.h).

#include "TrayMenu.h"

#import <AppKit/AppKit.h>

#if __has_feature (objc_arc)
 #define VSH_RELEASE(x)
#else
 #define VSH_RELEASE(x) [x release]
#endif

@interface VSHTrayMenuTarget : NSObject
@property (nonatomic) NSInteger chosen;
- (void) choose:(NSMenuItem*)item;
@end

@implementation VSHTrayMenuTarget
- (void) choose:(NSMenuItem*)item { self.chosen = item.tag; }
@end

namespace traymenu
{
int show (void*, const std::vector<std::wstring>& items)
{
    @autoreleasepool
    {
        VSHTrayMenuTarget* target = [[VSHTrayMenuTarget alloc] init];
        NSMenu* menu = [[NSMenu alloc] initWithTitle:@""];
        menu.autoenablesItems = NO;
        for (size_t i = 0; i < items.size(); ++i)
        {
            NSString* title = [[NSString alloc] initWithBytes:items[i].data()
                                                       length:items[i].size() * sizeof (wchar_t)
                                                     encoding:NSUTF32LittleEndianStringEncoding];
            NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:@selector (choose:) keyEquivalent:@""];
            item.target = target;
            item.tag = (NSInteger) i + 1;
            item.enabled = YES;
            [menu addItem:item];
            VSH_RELEASE (item);
            VSH_RELEASE (title);
        }
        // At the mouse position, like the menus of other menu bar icons; returns when it is closed.
        [menu popUpMenuPositioningItem:nil atLocation:[NSEvent mouseLocation] inView:nil];
        const int chosen = (int) target.chosen;
        VSH_RELEASE (menu);
        VSH_RELEASE (target);
        return chosen;
    }
}

void setDockIconVisible (bool visible)
{
    const auto policy = visible ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyAccessory;
    if (NSApp.activationPolicy != policy)
        [NSApp setActivationPolicy:policy];
}

bool mouseButtonDown()
{
    return [NSEvent pressedMouseButtons] != 0;
}

unsigned int mouseActionCount()
{
    static unsigned int count = 0; // main thread only
    static id monitor = nil;
    if (monitor == nil)
    {
        // A local monitor sees every mouse event of this app before it is dispatched, also those
        // of the plugin's own views and windows.
        const NSEventMask mask = NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown
                               | NSEventMaskOtherMouseDown | NSEventMaskScrollWheel;
        monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                        handler:^NSEvent* (NSEvent* event)
                                                        {
                                                            ++count;
                                                            return event;
                                                        }];
       #if ! __has_feature (objc_arc)
        [monitor retain];
       #endif
    }
    return count;
}

void wakeEventLoop()
{
    NSEvent* event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                       timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0];
    [NSApp postEvent:event atStart:YES];
}
}
