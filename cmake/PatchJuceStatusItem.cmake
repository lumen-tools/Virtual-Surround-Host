# Fix for the menu bar icon (macOS) in JUCE 8.0.12: when the icon is deleted, JUCE only lets go of
# the status item. The click forwarder keeps a pointer to the deleted icon and the button keeps
# pointing at the forwarder, and the item is not taken off the menu bar - newer macOS versions keep
# status items alive for a while (scene updates), so a late event could reach freed memory.
# The patch cuts these links and removes the item from the menu bar right away.
set(file "${JUCE_SOURCE}/modules/juce_gui_extra/native/juce_SystemTrayIcon_mac.cpp")
file(READ "${file}" text)

if(text MATCHES "VSH_STATUS_ITEM_FIX")
    return()
endif()

set(old [[
    ~ButtonBasedStatusItem() override
    {
        [statusItem.get() button].image = nullptr;
    }
]])
set(new [[
    ~ButtonBasedStatusItem() override
    {
        // VSH_STATUS_ITEM_FIX: no event may reach this object once it is gone.
        stopTimer();
        ButtonEventForwarderClass::setOwner (eventForwarder.get(), nullptr);

        if (auto button = [statusItem.get() button])
        {
            button.target = nil;
            button.action = nil;
            button.image = nullptr;
        }

        if (statusItem != nullptr)
            [[NSStatusBar systemStatusBar] removeStatusItem: statusItem.get()];
    }
]])
string(FIND "${text}" "${old}" pos)
if(pos EQUAL -1)
    message(FATAL_ERROR "JUCE status item patch: text not found")
endif()
string(REPLACE "${old}" "${new}" text "${text}")
file(WRITE "${file}" "${text}")
