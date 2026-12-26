# Virtual Surround Host (VSH)

**Virtual surround for headphones: a small, portable VST3 host that runs binaural room / speaker
simulation plugins system-wide, with headphone correction and optional head tracking.**

Load a binaural room or speaker simulation plugin (e.g. APL Virtuoso, dearVR MONITOR, Waves Abbey
Road Studio 3) and send your whole system audio through it – games, music and films in 7.1 sound
like real speakers in a room. No DAW, no HeSuVi, no complicated routing inside the plugin.

**Works out of the box:** VSH brings its own plugin, **Headphone Surround (built-in)** – binaural
rooms in the HeSuVi format (real studios and listening rooms), and you can import your own HeSuVi
presets. It is used until you choose another plugin as default.

**Head tracking is optional.** Virtual surround works without any head tracker. If you have one,
the app can additionally turn the virtual room with your head movements.

```
Games / music / video (7.1)
   └─► virtual audio device ─► Virtual Surround Host ─► VST3 plugin ─► headphone correction ─► headphones
                                          ▲
       head tracker (optional) ── OSC (/SceneRotator/yaw, /pitch, /roll) ──┘
```

> **Formerly "Head Tracking Host" (HTH).** Version 3.0 renamed the app; everything works as before.
> See [Updating from Head Tracking Host](#updating-from-head-tracking-host).

<p align="center">
  <img src="docs/images/screenshot.png" width="900" alt="Virtual Surround Host main window">
  <br>
  <sub>The main window with a 7.1 test signal.</sub>
</p>

## Features

- **System-wide virtual surround:** everything your computer plays goes through the plugin.
- **Built-in Headphone Surround:** ten binaural rooms (studios, listening rooms, dry HRIRs) plus your
  own imported HeSuVi presets – no plugin needed to start. Head tracking has no effect on it (the
  rooms are fixed recordings); for head tracking choose a plugin that can turn the sound.
- **Hosts any VST3 plugin** – including plugins inside shell files such as Waves' WaveShell.
- **Optional head tracking via OSC** in the open IEM SceneRotator format (yaw/pitch/roll). The app turns the plugin's own
  yaw / pitch / roll parameters, so it works with any plugin that has such controls.
- **Headphone correction** with profiles from the [AutoEq](https://github.com/jaakkopasanen/AutoEq)
  database – zero latency, also usable on its own as a system-wide headphone EQ. About 6000
  headphones are built in (works offline); online, VSH uses the current AutoEq data.
- **VSH Direct:** connects the virtual audio device to your headphones by itself – no FlexASIO, no
  aggregate device. It keeps both devices in sync (clock drift correction), so there are no
  clicks after a few minutes of playback.
- **Volume keys work:** the system volume (keys, slider) controls your headphones.
- **Up to 7.1 input**, free channel routing and a one-click fix for swapped Windows surrounds.
- **Save states:** keep complete setups as single files – e.g. per headphone, with or without head
  tracking – and pick one as the default that every start uses.
- **Portable:** a single EXE (Windows) or app (Mac); save states are stored next to it.
- **Safe by design:** soft fade-in, feedback protection for loopback devices, safe start after a
  crash, plugin scan in a separate process.

## Requirements

| | Windows 10/11 | macOS (Apple Silicon and Intel) |
|---|---|---|
| Virtual audio device | [VB-Audio HiFi-Cable](https://vb-audio.com/Cable/#DownloadASIOBridge) | [BlackHole 16ch](https://existential.audio/blackhole/) |
| Audio driver | none – built in (**VSH Direct**) | none – built in (**VSH Direct**) |
| Plugin | none needed – **Headphone Surround (built-in)**; or any binaural / speaker simulation plugin as **VST3** | same |
| Head tracker (optional) | anything that sends the **IEM SceneRotator** OSC format | same |

**Head trackers:** any tracker or app that sends the open OSC format of the
[IEM SceneRotator](https://plugins.iem.at) works – for example the
[Supperware Head Tracker](https://supperware.co.uk) with its Bridgehead app (profile
**IEM Scene Rotator YPR**). Both yaw/pitch/roll variants are understood (quaternions are not supported):

| OSC address | Values |
|---|---|
| `/SceneRotator/yaw`, `/SceneRotator/pitch`, `/SceneRotator/roll` | one angle per message, in degrees |
| `/SceneRotator/ypr` | yaw, pitch, roll in one message, in degrees |

## Install

VSH is **portable** on both systems: there is no installer. It creates files next to itself (a `Save States` folder, `Virtual Surround Host.cache`, and `Rooms` for imported presets), so **give it a folder of its own**. Get the latest version from **[Releases](../../releases/latest)**:

| System | File | Type |
|---|---|---|
| Windows 10/11 | `VirtualSurroundHost.exe` | portable, own folder |
| macOS (Apple Silicon and Intel) | `VirtualSurroundHost-macOS.zip` | portable app, own folder |

**What portable means here:**

- **Advantages:** no administrator rights, nothing to install; program, save states and imported rooms are in one folder, easy to back up or copy.
- **Disadvantages:** you create the folder yourself; no entry in the Start menu or the list of installed apps; after moving the folder, start VSH once so that its autostart points to the new place.

Nothing is missing compared with an installed program: VSH only processes sound and shows nothing over games, so fullscreen games make no difference.

There is no Linux version; for SteamOS there is [Decky Headphone Surround](https://github.com/lumen-tools/Decky-Headphone-Surround).

### Windows

1. **Create a folder for it**, e.g. `C:\Tools\Virtual Surround Host`, and move `VirtualSurroundHost.exe` into it. Not into *Program Files*: VSH cannot write there and would keep its files in `%APPDATA%\Virtual Surround Host` instead.
2. Start it. The app is not commercially code-signed, so SmartScreen warns once: *More info → Run anyway*.
3. Go on with [Setup on Windows](#setup-on-windows) (virtual audio device).

### Mac

1. Unzip the download.
2. **Create a folder for it**, e.g. `/Applications/Virtual Surround Host`, and move `Virtual Surround Host.app` into it **before the first start**. Do not put the app directly into *Applications*, or its files end up there between your other apps. Do not start it from *Downloads* either: macOS then runs it from a hidden place, and VSH cannot store its files next to it.
3. Open it once, then *System Settings → Privacy & Security → Open Anyway* (the app is not notarized).
4. Go on with [Setup on macOS](#setup-on-macos) (virtual audio device and microphone permission).

### Update and uninstall

- **Update:** quit VSH and replace only the EXE or app in its folder. Your settings and save states stay.
- **Uninstall:** turn off *Start with Windows* / *Start at login*, quit VSH and delete its folder (keep a copy of `Save States` if you may need it again). The virtual audio device is a separate program: choose your normal sound output again and uninstall it on its own.

### Updating from Head Tracking Host

Up to version 2.x the app was called **Head Tracking Host**. To update, put the new program into
the **same folder** as the old one (Windows: `VirtualSurroundHost.exe` next to `HeadTrackingHost.exe`;
Mac: `Virtual Surround Host.app` next to `Head Tracking Host.app`) and start it. At the first start
it takes over everything by itself:

- save states `<name>.hthstate` become `<name>.vshstate` (the default stays the default),
- `Head Tracking Host.cache` becomes `Virtual Surround Host.cache` (plugin list – no rescan –
  and the global options),
- the audio device type **HTH Direct** becomes **VSH Direct**,
- *Start with Windows* / *Start at login* is moved to the new program,
- the fallback folder `Head Tracking Host` in your user folder becomes `Virtual Surround Host`.

Nothing is overwritten: if a file with the new name already exists, the old file is kept. After
that you can delete the old program (`HeadTrackingHost.exe` or `Head Tracking Host.app`).
**Mac:** the app has a new name, so macOS asks once more for the microphone (and system audio)
permission.

## Setup on Windows

**1. Virtual 7.1 device (VB-Audio HiFi-Cable)**
1. Install VB-Audio HiFi-Cable and restart.
2. Open the Windows sound control panel (*Sound settings → More sound settings*), tab *Playback*.
3. Set **Hi-Fi Cable Input** as the default device, click **Configure** and choose **7.1 Surround**.
4. In its *Properties → Advanced*, set the **same sample rate as your headphones** (e.g. 24 bit,
   48000 Hz). Set your headphones to that rate too.

**2. Virtual Surround Host**
1. Start the app. It starts with **Headphone Surround (built-in)**; pick a room there, or another
   plugin from the **Plugin** list (or **Open a plugin file...**).
2. **Audio settings...**:
   - Audio device type **VSH Direct**
   - Output: **your headphones**
   - Input: **Hi-Fi Cable Input (VB-Audio Hi-Fi Cable) [Loopback]**
   - Active input channels: all four pairs, **IN 0 + 1** to **IN 6 + 7**
   - Buffer size e.g. 256
3. Leave the format on **Auto**: VSH plays what you chose under **Configure** (7.1, 5.1 or stereo).
4. Check that **Channels** shows *Standard* – this is the default (on Windows it puts the side
   surrounds before the rear ones, as plugins expect them); otherwise click **Channels** →
   **Standard**.

VSH Direct records what is played into *Hi-Fi Cable Input* and plays the result on your
headphones. The two devices run on their own clocks, which drift apart slowly; VSH Direct keeps
them in sync (with an inaudible, tiny speed adjustment), so there are no clicks after a few
minutes of playback.

**Headphones on an audio interface (ASIO).** The ASIO drivers of your PC are in the **Output** list too,
as **"name" [ASIO]**. The input stays **Hi-Fi Cable Input (VB-Audio Hi-Fi Cable) [Loopback]**.
- *Active output channels*: tick only the pair your headphones are connected to (e.g. outputs 3 + 4).
- Set *Hi-Fi Cable Input* to a sample rate your interface supports; VSH opens the interface at that rate.
- Many ASIO drivers work with one program at a time. To listen to a DAW this way, let the DAW play
  into *Hi-Fi Cable Input*, not into the interface.
- ASIO has no Windows volume: with *Volume keys control output*, VSH turns the sound down itself.

Then continue with [Head tracking](#head-tracking-optional).

<details>
<summary><b>Alternative: FlexASIO</b> (the setup required up to version 2.0.x – still works)</summary>

**1. Virtual 7.1 device** – as above.

**2. FlexASIO**
1. Install [FlexASIO](https://github.com/dechamps/FlexASIO) and FlexASIO GUI.
2. In FlexASIO GUI: backend **WASAPI**, input device **Hi-Fi Cable Output**, output device
   **your headphones**, channels **8** (input) and **2** (output). Leave buffer size, latency
   and the WASAPI exclusive options unset. *Save to default*.

**3. Virtual Surround Host**
1. **Audio settings...**: type **ASIO**, device **FlexASIO**, sample rate as your headphones,
   buffer size e.g. 256. Enable the inputs **IN 0 – IN 7**.
2. Set the format to **7.1** and check that **Channels** shows *Standard*
   (the default; otherwise **Channels** → **Standard**).
3. Optional: turn on **FlexASIO start sound** (see [below](#flexasio-start-sound-windows)), so you
   don't have to start playback before opening the app.

FlexASIO does not correct clock drift between its input and output device, so you may hear a
click every few minutes. VSH Direct avoids this.

**No sound with FlexASIO? Restart Virtual Surround Host.** FlexASIO only starts while audio comes in.
At program start, *FlexASIO start sound* takes care of that. *Auto-reconnect audio device* does
not work with FlexASIO: its attempts play no start sound, so FlexASIO does not start and the
attempts fail one after another – turn it off when you use FlexASIO.

</details>

## Setup on macOS

**1. Virtual device (BlackHole)**
1. Install BlackHole 16ch.
2. In *Audio MIDI Setup*, configure the speakers of BlackHole 16ch as **7.1 Rear Surround** and set
   it to the **same sample rate as your headphones**.
3. Choose **BlackHole 16ch** as sound output in *System Settings → Sound*.

**2. Virtual Surround Host**
1. Start the app and allow **microphone access** (otherwise no audio arrives from BlackHole).
2. Pick your plugin from the **Plugin** list (or **Open a plugin file...**).
3. **Audio settings...**:
   - Audio device type **VSH Direct**
   - Output: **your headphones**
   - Input: **BlackHole 16ch**
   - **8 inputs** active
   - Buffer size e.g. 128 or 256
4. Leave the format on **Auto**: VSH reads it (7.1) from BlackHole. **Channels** stays on *Standard*.

<details>
<summary><b>Alternative: aggregate device</b> (the setup required up to version 2.0.x – still works)</summary>

1. In *Audio MIDI Setup*, create an **Aggregate Device** with BlackHole 16ch (drift correction
   **on**) and your headphones (drift correction off). Use the headphones as **clock source**.
2. **Audio settings...**: type **CoreAudio**, input = the **aggregate device**, output = **your
   headphones**, sample rate as your headphones, buffer size e.g. 128. Enable **8 inputs**.
3. Set the format to **7.1**.

</details>

## Head tracking (optional)

Skip this section if you have no head tracker – virtual surround works without it.

1. Start your head tracker app. With Supperware: connect the tracker, open Bridgehead, choose the
   profile **IEM Scene Rotator YPR** (port 9000), tracking rate 25 Hz or higher.
2. Close other programs that listen on the same port (e.g. a plugin's standalone app with its
   own OSC head tracking).
3. In Virtual Surround Host turn on **Head tracking** (off by default) and keep **OSC port** at 9000.
   **Head indicator** (also off by default) shows the received angles.
4. For **Yaw**, **Pitch** and **Roll** choose the matching plugin parameters
   (APL Virtuoso: *HT Yaw*, *HT Pitch*, *HT Roll*). If the plugin only has one rotation control,
   use it for Yaw and leave Pitch and Roll at **- none -**.
5. If an axis turns the wrong way, tick **Invert** for it.
6. In the plugin, turn off its own head tracking input (Virtuoso: *Head tracking → Manual*) and
   choose its 7.1 input configuration (Virtuoso: *7.1 A SMPTE*).

When everything runs, the dot at the top left is green and shows sample rate, format, latency and
the tracker rate.

## Using the app

### Save states

A save state holds **everything**: the plugin and all its settings, the audio device, input and
channel routing, head tracking (port, parameters, invert), the headphone correction and every
switch. The list at the top shows which one is in use – or **No save state** if
none is loaded. The name is also shown in the window title.

- **Nothing is saved automatically.** Click **Save** to write the current settings into the save
  state in use. While something is not saved yet, its name shows a **\***; before loading another
  save state, changing the plugin or quitting, the app asks whether to save.
- **Choose a save state** from the list to load it (the audio device and plugin are reopened).
- **More...**: *Save as new*, *Rename*, *Delete*, *Use as default at start*, *Reload* (discard
  changes), *New with standard settings* and *Open save state folder*.
- **Default:** one save state is marked **(default)** – it is loaded at every start. The first save
  state you create becomes the default; change it with *More... → Use as default at start*.
  Without a default, the app starts with the standard settings.
- **Choosing another plugin** opens it with its own default settings. To keep a plugin's settings,
  save them in a save state.
- **Backups:** every save state is a single file (`<name>.vshstate`) in the folder **Save States**
  next to the program. Copy these files to back them up or to move them to another computer.

When you update from version 2.1 or older, your previous settings become the save state
**Default** (with the plugin that was loaded last and the headphone correction that was chosen).

### Plugin, input and output

**Plugin list.** On the first start the app scans your VST3 folder like a DAW. Plugins inside
shell files are listed by name. A plugin that crashes or
hangs during the scan is marked **(skipped by scan)** and can still be loaded by hand. After
installing new plugins, choose **Rescan plugins** at the end of the list.
Choose **(none - headphone correction only)** to use the app purely as a headphone EQ.

**Input and channels.** The format list shows what your cable is set up for: **Stereo**, **5.1** or **7.1**.
Choosing another one sets the cable up in the system as well (a running game may have to be restarted to
notice). For headphones, take 7.1. If a plugin takes fewer channels, VSH mixes the others in. *Channels* lets you route any device input to any plugin channel:
*Standard* is right for almost everything; *Side/Rear swapped* is for sources that send the side and
rear surrounds the other way round (e.g. some older games). *Custom* is any other routing.
[Live Meter](https://github.com/lumen-tools/Live-Meter) shows the routing below its bars while VSH
runs (version 1.1.5 or newer). The same happens if a plugin accepts fewer channels.

**Output.**
- **Speaker simulation** – off: you hear the input without the plugin (downmixed to stereo), handy
  for A/B comparisons.
- **Headphone correction** – one per save state; **Choose...** opens the correction window:
  search the AutoEq database (*Find in database...*, recommended measurement per headphone,
  *Show all measurements* for every source) or **import** an *EqualizerAPO ParametricEq* file
  from [autoeq.app](https://autoeq.app). Don't combine it with a correction inside the plugin
  (e.g. Virtuoso's HPC EQ), or your headphones are corrected twice. The switch can only be turned
  on once a correction is chosen.

**Volume keys control output** (on by default). The system volume –
keys, slider, volume pop-up – changes the virtual device you play into. With this switch on, the
app passes it on to your headphones, so you no longer have to change the headphones' volume in the
sound settings. At start (and when you load a save state) the headphones take the current system
volume right away. When you switch it on by hand, the system volume first takes over the
headphones' current volume, so nothing suddenly gets louder. Every start fades in softly over two
seconds.

**Window.** All windows can be resized; **Plugin zoom** scales plugins that support it. The
**input levels** show the audio going into the plugin, the **head indicator** shows your head
movement.

**Status.** The line at the top left only speaks up when something needs doing: green means all
good, yellow or red names the problem and what to do. **Input** and **Output** are
shown below it with the name of the device, each as soon as it is chosen, connected and set up right.

**Without head tracking.** With **Head tracking** off, the app frees the port and sets the chosen
yaw / pitch / roll parameters to 0° – also at every start and plugin load – and leaves the
plugin's controls to you.

<a id="flexasio-start-sound-windows"></a>**FlexASIO start sound (Windows, off by default; only for
the FlexASIO setup).** FlexASIO only starts once its input receives audio, so normally you have to start playback first.
With this switch on (under *More settings*), the app plays a short, very quiet burst of soft
noise (about half a second) into the playback side of FlexASIO's input whenever FlexASIO is
opened – at program start or when you choose it in *Audio settings...*. FlexASIO starts right
away; nothing else is played. Automatic reconnects play no sound.

**Auto-reconnect audio device** (on for new save states). If the audio device stops unexpectedly,
e.g. because Windows resets the virtual device when you switch the output, the app reopens your
saved device after a moment. **Disable it when you use FlexASIO:** FlexASIO cannot be opened while
nothing plays, so every attempt would pause the program briefly. With the switch off, the status
shows *Audio device stopped* – click **Audio settings...** to reconnect.

**Device not connected.** If the device of the save state is missing (e.g. headphones not plugged
in), the app does **not** switch to another device. The status shows *Waiting for: …* and the device
is opened automatically as soon as it is connected. In *Audio settings...* (VSH Direct) the save
state's devices stay selected, whether they are connected or not. Sample rate, buffer size and channels stay
as well, so the device comes back exactly as the save state set it.

**System output.** With VSH Direct the app records a device (e.g. *Hi-Fi Cable Input* or BlackHole).
If Windows or macOS plays to another device, nothing arrives; the status then shows *No sound from
…* and names the device the system plays to. Choose the recorded device as output in the system
sound settings.

**Global (all save states).**
- **Minimize to tray** (Mac: **Minimize to menu bar**): the window's close button hides the app in
  the system tray or the menu bar and it keeps running. Click the icon to open it again;
  right-click for *Open* and *Exit* (a normal Windows or macOS menu, light or dark like the
  system).
- **Start with Windows in tray** (Mac: **Start at login in menu bar**): starts the app when you log
  in, hidden in the tray or the menu bar.
- **Exit** quits the app.

**Protection.**
- **Feedback loop: Mute audio input** (top of **Audio settings**). With standard settings, or when
  the audio devices differ from the save state (a saved device is missing, or you chose another
  one), the input is muted – e.g. microphone and speakers would feed back. The status line turns
  red (*Input muted*) and the button reads **Audio settings (muted)**. Check the devices, then
  untick **Mute audio input**; save the save state so it opens unmuted next time.
- The sound fades in softly after every start or device change.
- If a loopback device is used as input **and** output (also inside FlexASIO's configuration),
  the output stays muted and a warning is shown.
- If the last two starts did not complete, the next one starts without the audio device and plugin of
  the default save state (*Safe start*) – choose the save state again to load them. Changes made
  meanwhile are only kept if you click **Save**; the app does not ask.

## HeSuVi presets (X-MCFX)

HeSuVi HRIRs (14-channel WAVs, e.g. from the HRTF Database on Airtable) can be used in Virtual Surround
Host with the free [X-MCFX](https://angelofarina.it/X-MCFX.htm) convolver. X-MCFX needs them in its
own matrix format; [tools/hesuvi-to-xmcfx.html](tools/hesuvi-to-xmcfx.html) converts them.

1. Download `tools/hesuvi-to-xmcfx.html` and open it in a browser (it works offline; nothing is
   uploaded).
2. Drop the HeSuVi WAVs (or a ZIP) on it and save the converted WAV. The file stores its channel
   count, so X-MCFX does not ask for it.
3. Install X-MCFX and load `X-MCFX-Convolver_8x2` in Virtual Surround Host with **Input 7.1**. In
   X-MCFX choose the folder with the converted WAVs and pick one.
4. Leave **Channels** on *Standard*, as with most other plugins, and check the result with the
   speaker test of Windows or Audio MIDI Setup.

HeSuVi has no LFE filter, so the LFE channel plays through the centre filter. Head tracking is not
possible with HeSuVi files – they are fixed to one head position.

## Troubleshooting

| Status | What to do |
|---|---|
| **Port 9000 is in use** | Another program listens on that port – close it. |
| **No head tracking data** | Start your head tracker app, or turn head tracking off. |
| **Receiving … but no yaw/pitch/roll** | Your tracker sends another format – switch it to the IEM SceneRotator format. |
| **Output muted: input and output are the same loopback device** | Choose your headphones as output (with FlexASIO: in FlexASIO GUI). |
| **Input (… Hz) and output (… Hz) run at different sample rates** | Set the virtual device and your headphones to the same sample rate in the system sound settings. |
| **Audio device stopped** | Click *Audio settings...* or turn on *Auto-reconnect audio device*. |
| **Waiting for: …** | The save state's device is not connected – connect it, it is opened automatically. |
| No sound at all | Check the enabled channels in *Audio settings...*; on the Mac check microphone access. |

**Files.** Next to the program:
- **Save States** – one file per save state (see [Save states](#save-states)).
- `Virtual Surround Host.cache` – the plugin list of the VST3 scan, the safe-start check and the
  global options (tray, start with Windows). Deleting it is harmless (the plugins are scanned
  again, the global options are reset).

If that folder is not writable, `%APPDATA%\Virtual Surround Host` (Windows) or
`~/Library/Application Support/Virtual Surround Host` (Mac) is used instead.

## Building from source

Requires CMake 3.22+ and a C++17 compiler (Visual Studio on Windows, Xcode command line tools on
macOS). JUCE is downloaded and patched automatically.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

## License

Virtual Surround Host is free software under the **GNU Affero General Public License v3.0 or later**
– see [LICENSE](LICENSE). Third-party software and its licenses are listed in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) and shown in the app under **About & licenses**.

Virtual Surround Host is an independent project and is not affiliated with or endorsed by Supperware,
APL, Waves, Dear Reality, Sennheiser, VB-Audio, Steinberg or any other company mentioned here. VST
and ASIO are trademarks of Steinberg Media Technologies GmbH; all other names belong to their
respective owners.

## Credits

- [lumen-tools](https://github.com/lumen-tools) – idea, design and testing with real hardware
- Claude (Anthropic) – co-author of the code
- [AutoEq](https://github.com/jaakkopasanen/AutoEq) by Jaakko Pasanen – headphone correction data
- Built with [JUCE](https://juce.com)
