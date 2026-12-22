## What's new in 3.5.3

- **Mac: side and rear were mixed up in VLC** once VSH had set BlackHole up for 7.1. VSH now writes the speaker setup the way Audio MIDI Setup does, and puts an existing one right when it starts. Start the video again afterwards.
- **Channels:** the numbers follow the speakers, so *Standard* reads 1 to 8 on Windows as well, and *Side/Rear swapped* shows side on 7/8 and rear on 5/6. Before, it was the other way round, because Windows itself sends the rear pair first. The sound is the same.

## New in 3.5.2

- **Live Meter shows the output as well:** VSH tells it where the sound goes; Live Meter 1.2.0 shows it below the measured device.

## Also new since 3.5.0 (from 3.5.1)

- **Fixed: the * for unsaved changes** now always appears when you choose another room in Headphone Surround, and goes away when you choose the saved one again.

## Also new since 3.2.0 (from 3.5.0)

- **A new window.** The side now follows the sound: **Sound in** → **Plugin** → **Headphones**, joined by a line. You see at a glance what is connected and where the sound stops.
- **Simpler:** head tracking shows its settings only while it is on, and what you rarely need is under **More settings** (volume keys, auto-reconnect, plugin zoom, tray, start with the system ...). 
- **Headphone Surround shows the room:** your place from above with all speakers; their waves light up with the sound of each channel. Rooms are chosen from a list next to it.
- **One format: Stereo, 5.1 or 7.1.** The list shows what your cable (Hi-Fi Cable, BlackHole) is set up for, and choosing another one sets the cable up in Windows or macOS as well. No more second setting in the sound settings, and nothing that has to match by hand. For headphones, take 7.1.
- **A plugin that only takes 5.1 or stereo** gets the other channels mixed in by itself. The switch *Mix 7.1 rear into 5.1* is gone.
- **ASIO interfaces that are not running are marked "(STOPPED)"** in the output list: not connected, or used by another program. VSH looks for them in the background, so the window never freezes, and opens the interface by itself as soon as it is back.
- **Renamed devices are found again.** VSH also remembers the fixed ID of every device, so renaming Hi-Fi Cable or your headphones in the sound settings changes nothing, also for older save states.
- **7.1.4 is gone:** games and films on Windows and Mac deliver 7.1 at most to a virtual cable.
- **Safer when another program switches the cable:** VSH lets Windows deliver the sound in one fixed format, and opens the cable again from scratch when Sidebar or the sound settings switch it.
- **Fixed:** tooltips no longer disappear behind the plugin.
- **Fixed:** with Hi-Fi Cable set to 5.1, the standard channel routing left the surround channels silent.
- **Input levels** show only the channels that are used, with a peak line; a channel that clips turns red.
- The same look on Windows and Mac, with its own typeface.

## Also new since 3.2.0 (from 3.3.0)

- **ASIO interfaces as output (Windows).** With **VSH Direct**, the output list in *Audio settings* now also shows your ASIO drivers, as *"name" [ASIO]*. So you can keep *Hi-Fi Cable Input* as the input and listen on the headphone output of your audio interface – no FlexASIO needed.
- **Choose the output pair:** VSH starts with outputs 1 + 2; if your headphones are on another pair, tick that one instead under *Active output channels*.
- **Clock drift is corrected here too,** as with normal headphones, so there are no clicks after a few minutes.
- **Volume keys:** ASIO has no Windows volume, so VSH turns the sound down itself.
- The setup is described in the README (*Headphones on an audio interface*).

## Also new since 3.1.0 (from 3.2.0)

- **AutoEq profiles come with VSH.** About 6000 headphones (AutoEq's recommended measurement for each) are built in, so the headphone correction search works right after installing, even without internet.
- **Online, VSH still uses the newest data:** the search shows the built-in list at once and looks for the current one in the background; new headphones are added. Choosing a headphone uses the current profile when online and the built-in one when offline.
- **Downloads are kept:** lists and profiles that VSH downloaded are saved next to the save states (folder *AutoEq*), so they are there offline too – before, the list was only kept until VSH was closed. "Show all measurements" still comes from the internet, and is kept as well once downloaded.

## Also new since 3.0.8 (from 3.1.0)


- **Built-in plugin: Headphone Surround.** VSH now brings its own binaural surround – no VST3 plugin needed to start. It has ten rooms (studios, listening rooms and two dry HRIRs, the same as Sidebar's headphone surround), and you can import your own HeSuVi presets with **Import HeSuVi preset...**; on Windows, the presets of an installed HeSuVi are listed too.
- **VSH starts with it** when no other plugin is set as default, so the very first start already plays surround. A default save state with another plugin (or with none) works as before.
- **Works like any other plugin:** it is always first in the plugin list and cannot be removed; channels, headphone correction, volume keys, save states and everything else work as usual. Head tracking stays visible but has no effect on it – its rooms are fixed recordings. For head tracking, choose a plugin that can turn the sound.
- On Windows and Mac.
