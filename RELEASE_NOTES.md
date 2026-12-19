## What's new in 3.0.7

- **Mac: no more crash when opening from the menu bar.** Opening the window from the menu bar icon could crash VSH, right away or a few seconds later. The icon is now removed only once the click is over, and it is taken off the menu bar cleanly so no late event can reach it.
- **Safe start: choosing the save state again loads it.** After a crash, VSH starts without the saved audio device and plugin. Choosing the same save state (e.g. *Default*) in the list now loads it normally – before, that only worked after choosing another save state first. On Windows and Mac.
- **Plugin stays in its area when scrolled:** in a small window, a plugin scrolled to the side lay over the settings and covered the scrollbars. Now it is cut off at the edge of its area, and the scrollbars (also up/down) are always visible. On Windows and Mac.
