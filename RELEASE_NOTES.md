## What's new in 3.5.0

- **A new window.** The side now follows the sound: **Sound in** → **Plugin** → **Headphones**, joined by a line. You see at a glance what is connected and where the sound stops.
- **Simpler:** head tracking shows its settings only while it is on, and what you rarely need is under **More settings** (volume keys, auto-reconnect, plugin zoom, tray, start with the system ...). 
- **Headphone Surround shows the room:** your place from above with all speakers; their waves light up with the sound of each channel. Rooms are chosen from a list next to it.
- **One simple format list: Auto, Stereo, 5.1, 7.1, 7.1.4.** *Auto* plays what you set up for Hi-Fi Cable (Windows, *Configure*) or BlackHole (Audio MIDI Setup, *Configure Speakers*) and shows it. Choose less, and VSH mixes the other channels in, so nothing gets lost; a small line tells when it does. Your cable can stay on 7.1 all the time.
- **7.1 in a plugin that only takes 5.1 or stereo** is mixed down by itself in the same way. The switch *Mix 7.1 rear into 5.1* is gone.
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
