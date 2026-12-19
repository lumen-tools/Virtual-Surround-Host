## What's new in 3.0.7

- **Mac: no more crashes after using the menu bar icon.** The right-click menu of the menu bar icon damaged VSH's memory each time it was used; VSH then crashed later at a random moment (opening the window, Audio settings, the next menu ...). Opening the window from the menu bar icon is also safe now.
- **Safe start: choosing the save state again loads it.** After a crash, VSH starts without the saved audio device and plugin. Choosing the same save state (e.g. *Default*) in the list now loads it normally – before, that only worked after choosing another save state first. On Windows and Mac.
- **Plugin stays in its area when scrolled:** in a small window, a plugin scrolled to the side lay over the settings and covered the scrollbars. Now it is cut off at the edge of its area, and the scrollbars (also up/down) are always visible. On Windows and Mac.
- **Mac: menu bar icon like other menu bar tools:** with *Minimize to menu bar* on, the icon is in the menu bar all the time, not only while the window is closed. While the window is closed, VSH has no Dock icon and lives only in the menu bar.
