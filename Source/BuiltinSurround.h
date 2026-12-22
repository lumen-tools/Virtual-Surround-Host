// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The built-in plugin "Headphone Surround": binaural rooms in the HeSuVi format (7.1 speakers, two
// impulse responses per speaker, one for each ear), the same engine as Sidebar's headphone surround.
// It is listed first in the plugin list, cannot be removed and is used when nothing else is set as
// default. Everything around it (channels, headphone correction, volume keys, save states ...) works
// as with any VST3 plugin.

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include "BinaryData.h"
#include "SaveStates.h"

#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace builtin
{
using namespace juce;

// Stored as "pluginPath": not a file, the built-in plugin.
inline const String path ("builtin:headphone-surround");
inline const String displayName ("Headphone Surround (built-in)");
inline const String defaultRoom ("Studio Small - WDR Control Room 1");

// The bundled rooms (from Decky Headphone Surround) in this order, with their short names.
inline const std::vector<std::pair<String, String>>& bundledRooms()
{
    static const std::vector<std::pair<String, String>> rooms {
        { "Studio Small - WDR Control Room 1", "Small Studio" },
        { "Studio Medium - WDR Control Room 7", "Medium Studio" },
        { "Studio Large - WDR Small Broadcast Studio", "Large Studio" },
        { "Studio TV - TU Ilmenau TV Studio", "TV Studio" },
        { "Room Listening - University of Salford Listening Room", "Listening Room" },
        { "Room Audio Lab - University of Rostock Audio Lab", "Audio Lab" },
        { "Room Conference - TU Ilmenau Conference Room", "Conference Room" },
        { "Room Lecture Hall - TU Berlin Auditorium 3", "Lecture Hall" },
        { "No Room - Neumann KU100 (SADIE II D01)", String::fromUTF8 ("Dry \xc2\xb7 Neumann KU100") },
        { "No Room - KEMAR (SADIE II D02)", String::fromUTF8 ("Dry \xc2\xb7 KEMAR") },
    };
    return rooms;
}

// HeSuVi presets imported by the user: next to the save states, so a portable copy takes them along.
inline File ownRoomsFolder() { return states::baseFolder().getChildFile ("Rooms"); }

// HeSuVi's own presets, if HeSuVi is installed (Windows).
inline File hesuviFolder()
{
   #if JUCE_WINDOWS
    return File ("C:\\Program Files\\EqualizerAPO\\config\\HeSuVi\\hrir");
   #else
    return {};
   #endif
}

struct Room { String id, name; };

// Bundled rooms first, then the imported ones ("own:"), then HeSuVi's ("hesuvi:").
inline std::vector<Room> rooms()
{
    std::vector<Room> list;
    for (auto& [stem, name] : bundledRooms())
        list.push_back ({ stem, name });
    auto addFolder = [&] (const File& folder, const String& prefix, const String& label)
    {
        if (folder == File() || ! folder.isDirectory())
            return;
        auto files = folder.findChildFiles (File::findFiles, false, "*.wav");
        files.sort();
        for (auto& f : files)
            list.push_back ({ prefix + f.getFileName(), label + f.getFileNameWithoutExtension() });
    };
    addFolder (ownRoomsFolder(), "own:", String::fromUTF8 ("Own \xc2\xb7 "));
    addFolder (hesuviFolder(), "hesuvi:", String::fromUTF8 ("HeSuVi \xc2\xb7 "));
    return list;
}

// Opens a room's WAV (bundled: from the program itself).
inline std::unique_ptr<AudioFormatReader> openRoom (const String& id)
{
    WavAudioFormat wav;
    if (id.startsWith ("own:") || id.startsWith ("hesuvi:"))
    {
        const auto folder = id.startsWith ("own:") ? ownRoomsFolder() : hesuviFolder();
        const auto file = folder.getChildFile (File::createLegalFileName (id.fromFirstOccurrenceOf (":", false, false)));
        auto stream = file.createInputStream();
        if (stream == nullptr)
            return nullptr;
        return std::unique_ptr<AudioFormatReader> (wav.createReaderFor (stream.release(), true));
    }
    const String wanted = id + ".wav";
    for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
    {
        const char* resource = BinaryData::namedResourceList[i];
        if (wanted == String::fromUTF8 (BinaryData::getNamedResourceOriginalFilename (resource)))
        {
            int size = 0;
            if (const char* data = BinaryData::getNamedResource (resource, size))
                return std::unique_ptr<AudioFormatReader> (
                    wav.createReaderFor (new MemoryInputStream (data, (size_t) size, false), true));
        }
    }
    return nullptr;
}

// The seven virtual speakers and, in the HeSuVi file, the channel for the left and the right ear.
// HeSuVi channel order: FL-L, FL-R, SL-L, SL-R, BL-L, BL-R, FC-L, FR-R, FR-L, SR-R, SR-L, BR-R, BR-L, FC-R.
enum Speaker { FL, FR, FC, BL, BR, SL, SR, numSpeakers };
inline constexpr int earChannels[numSpeakers][2] {
    { 0, 1 },   // FL
    { 8, 7 },   // FR
    { 6, 13 },  // FC
    { 4, 5 },   // BL
    { 12, 11 }, // BR
    { 2, 3 },   // SL
    { 10, 9 },  // SR
};

// Reads a HeSuVi preset into one stereo impulse response (left ear, right ear) per speaker, each
// speaker's pair scaled to the same energy (as in Sidebar). Empty if it is not a HeSuVi preset.
inline std::vector<AudioBuffer<float>> readPreset (AudioFormatReader& reader, String& error)
{
    const int channels = (int) reader.numChannels;
    const int length = (int) std::min<int64> (reader.lengthInSamples, (int64) (1 << 20));
    if (channels != 7 && channels != 14)
    {
        error = "not a HeSuVi preset (7 or 14 channels expected, it has " + String (channels) + ")";
        return {};
    }
    if (length <= 0)
    {
        error = "the file is empty";
        return {};
    }
    AudioBuffer<float> data (14, length);
    reader.read (&data, 0, length, 0, true, true);
    if (channels == 7) // symmetric presets: the second half is the same as the first
        for (int ch = 0; ch < 7; ++ch)
            data.copyFrom (ch + 7, 0, data, ch, 0, length);

    std::vector<AudioBuffer<float>> result;
    for (int s = 0; s < numSpeakers; ++s)
    {
        AudioBuffer<float> ir (2, length);
        ir.copyFrom (0, 0, data, earChannels[s][0], 0, length);
        ir.copyFrom (1, 0, data, earChannels[s][1], 0, length);
        double energy = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < length; ++i)
                energy += (double) ir.getSample (ch, i) * ir.getSample (ch, i);
        if (energy <= 1.0e-12)
        {
            error = "the file contains silent channels";
            return {};
        }
        ir.applyGain ((float) (1.0 / std::sqrt (energy)));
        result.push_back (std::move (ir));
    }
    return result;
}

class Surround;

class SurroundEditor : public AudioProcessorEditor, private ListBoxModel, private Timer
{
public:
    explicit SurroundEditor (Surround& p);
    void resized() override;
    void paint (Graphics& g) override;
    void refresh();

private:
    int getNumRows() override { return (int) list.size(); }
    void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override;
    void selectedRowsChanged (int row) override;
    MouseCursor getMouseCursorForRow (int) override { return MouseCursor::PointingHandCursor; }
    void timerCallback() override;
    Rectangle<int> planArea() const { return getLocalBounds().withTrimmedRight (listWidth); }

    static constexpr int listWidth = 250;
    Surround& surround;
    ListBox roomList;
    TextButton importButton { "Import HeSuVi preset..." };
    Label gainTitle { {}, "Gain" }, gainValue;
    Slider gainSlider { Slider::LinearHorizontal, Slider::NoTextBox };
    void showGain();
    std::vector<Room> list;
    std::unique_ptr<FileChooser> chooser;
    String message;
    std::array<float, 8> shown {};      // smoothed levels, 0..1: the seven speakers and the sub
};

class Surround : public AudioPluginInstance
{
public:
    Surround()
        : AudioPluginInstance (BusesProperties()
                                   .withInput ("Input", AudioChannelSet::create7point1(), true)
                                   .withOutput ("Output", AudioChannelSet::stereo(), true))
    {
        setRoom (defaultRoom);
    }

    // ---------- the room ----------

    String getRoom() const { return room; }
    String getRoomError() const { return roomError; }

    // Turns the room down before the limiter: loud presets push a hard kick into it, which can be heard as a crackle.
    static constexpr float lowestGainDb = -18.0f;
    float getGainDb() const    { return gainDb; }
    float getGain() const      { return Decibels::decibelsToGain (gainDb.load()); }
    void setGainDb (float db)  { gainDb = jlimit (lowestGainDb, 0.0f, db); }

    // For the picture: is a speaker (or the sub, index numSpeakers) fed, and its peak since the last call.
    bool hasSpeaker (int s) const { return (s == numSpeakers ? lfeChannel : speakerChannel[(size_t) s]) >= 0; }
    float takeLevel (int s)       { return levels[(size_t) s].exchange (0.0f) * getGain(); }

    // Loads a room (on the message thread; the audio keeps running and switches when it is ready).
    bool setRoom (const String& id)
    {
        auto reader = openRoom (id);
        String error;
        std::vector<AudioBuffer<float>> irs;
        if (reader != nullptr)
            irs = readPreset (*reader, error);
        else
            error = "not found";
        if (irs.empty())
        {
            roomError = "Could not load this room: " + error;
            if (id != defaultRoom && room.isEmpty())
                return setRoom (defaultRoom);
            return false;
        }
        const double rate = reader->sampleRate > 0 ? reader->sampleRate : 48000.0;
        for (int s = 0; s < numSpeakers; ++s)
            convolutions[(size_t) s].loadImpulseResponse (std::move (irs[(size_t) s]), rate,
                                                          dsp::Convolution::Stereo::yes,
                                                          dsp::Convolution::Trim::no,
                                                          dsp::Convolution::Normalise::no);
        room = id;
        roomError = {};
        return true;
    }

    // Imports HeSuVi presets into the Rooms folder; returns the id of the last one that worked.
    String importRooms (const Array<File>& files, StringArray& skipped)
    {
        String last;
        const auto folder = ownRoomsFolder();
        folder.createDirectory();
        for (auto& f : files)
        {
            String error;
            WavAudioFormat wav;
            auto stream = f.createInputStream();
            std::unique_ptr<AudioFormatReader> reader (stream != nullptr ? wav.createReaderFor (stream.release(), true) : nullptr);
            if (reader == nullptr || readPreset (*reader, error).empty())
            {
                skipped.add (f.getFileName());
                continue;
            }
            const auto target = folder.getChildFile (File::createLegalFileName (f.getFileName()));
            if (target != f && ! f.copyFileTo (target))
            {
                skipped.add (f.getFileName());
                continue;
            }
            last = "own:" + target.getFileName();
        }
        return last;
    }

    // ---------- AudioProcessor ----------

    const String getName() const override { return "Headphone Surround"; }

    void fillInPluginDescription (PluginDescription& d) const override
    {
        d.name = getName();
        d.descriptiveName = displayName;
        d.pluginFormatName = "Built-in";
        d.category = "Spatial";
        d.manufacturerName = "lumen-tools";
        d.version = JUCE_APPLICATION_VERSION_STRING;
        d.fileOrIdentifier = path;
        d.uniqueId = 0x56534855; // "VSHU"
        d.isInstrument = false;
        d.numInputChannels = 8;
        d.numOutputChannels = 2;
    }

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto in = l.getMainInputChannelSet();
        return l.getMainOutputChannelSet() == AudioChannelSet::stereo() && ! in.isDisabled() && in.size() <= 8;
    }

    void prepareToPlay (double sampleRate, int maxBlock) override
    {
        const dsp::ProcessSpec spec { sampleRate, (uint32) jmax (1, maxBlock), 2 };
        for (auto& c : convolutions)
            c.prepare (spec);
        lfe.coefficients = dsp::IIR::Coefficients<float>::makeLowPass (sampleRate, 120.0f);
        lfe.reset();
        scratch.setSize (2, jmax (1, maxBlock));
        sum.setSize (2, jmax (1, maxBlock));
        limiterGain = 1.0f;
        gain.reset (sampleRate, 0.03);
        gain.setCurrentAndTargetValue (getGain());
        limiterRelease = (float) std::exp (-1.0 / (0.1 * sampleRate));
        updateChannelMap();
    }

    void releaseResources() override {}

    void numChannelsChanged() override { updateChannelMap(); }

    using AudioPluginInstance::processBlock;
    void processBlock (AudioBuffer<float>& buffer, MidiBuffer&) override
    {
        const int n = buffer.getNumSamples();
        if (scratch.getNumSamples() < n)
        {
            scratch.setSize (2, n, false, false, true);
            sum.setSize (2, n, false, false, true);
        }
        sum.clear (0, 0, n);
        sum.clear (1, 0, n);

        for (int s = 0; s < numSpeakers; ++s)
        {
            const int ch = speakerChannel[(size_t) s];
            if (! isPositiveAndBelow (ch, buffer.getNumChannels()))
                continue;
            if (const float peak = buffer.getMagnitude (ch, 0, n); peak > levels[(size_t) s].load())
                levels[(size_t) s] = peak;
            scratch.copyFrom (0, 0, buffer, ch, 0, n);
            scratch.copyFrom (1, 0, buffer, ch, 0, n);
            dsp::AudioBlock<float> block (scratch.getArrayOfWritePointers(), 2, (size_t) n);
            convolutions[(size_t) s].process (dsp::ProcessContextReplacing<float> (block));
            sum.addFrom (0, 0, scratch, 0, 0, n);
            sum.addFrom (1, 0, scratch, 1, 0, n);
        }

        // LFE: below 120 Hz to both ears, then the mix level of the Headphone Surround plugin and a
        // limiter (instant attack, 100 ms release) so the sum of seven speakers never clips.
        auto* left = sum.getWritePointer (0);
        auto* right = sum.getWritePointer (1);
        const bool hasLfe = isPositiveAndBelow (lfeChannel, buffer.getNumChannels());
        const float* lfeIn = hasLfe ? buffer.getReadPointer (lfeChannel) : nullptr;
        if (hasLfe)
            if (const float peak = buffer.getMagnitude (lfeChannel, 0, n); peak > levels[numSpeakers].load())
                levels[numSpeakers] = peak;
        gain.setTargetValue (getGain());
        for (int i = 0; i < n; ++i)
        {
            const float level = mixGain * gain.getNextValue();
            const float bass = lfeIn != nullptr ? lfe.processSample (lfeIn[i]) : 0.0f;
            float l = (left[i] + bass) * level;
            float r = (right[i] + bass) * level;
            const float peak = jmax (std::abs (l), std::abs (r));
            const float target = peak > ceiling ? ceiling / peak : 1.0f;
            limiterGain = target < limiterGain ? target : target + (limiterGain - target) * limiterRelease;
            left[i] = l * limiterGain;
            right[i] = r * limiterGain;
        }

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            if (ch < 2)
                buffer.copyFrom (ch, 0, sum, ch, 0, n);
            else
                buffer.clear (ch, 0, n);
        }
    }

    double getTailLengthSeconds() const override { return 0.5; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    AudioProcessorEditor* createEditor() override { return new SurroundEditor (*this); }
    bool hasEditor() const override { return true; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const String getProgramName (int) override { return {}; }
    void changeProgramName (int, const String&) override {}

    void getStateInformation (MemoryBlock& dest) override
    {
        ValueTree state ("HeadphoneSurround");
        state.setProperty ("room", room, nullptr);
        if (gainDb.load() != 0.0f)
            state.setProperty ("gain", gainDb.load(), nullptr);
        MemoryOutputStream out (dest, false);
        state.writeToStream (out);
    }

    void setStateInformation (const void* data, int size) override
    {
        const auto state = ValueTree::readFromData (data, (size_t) size);
        if (state.hasType ("HeadphoneSurround"))
        {
            setGainDb ((float) state.getProperty ("gain", 0.0f));
            const String wanted = state.getProperty ("room", defaultRoom);
            if (! setRoom (wanted))
            {
                const auto why = roomError;
                setRoom (defaultRoom);
                roomError = why;            // the window tells that another room plays
            }
        }
    }

private:
    // Where each virtual speaker's signal is in the input, by channel type (7.1, 5.1 or stereo).
    void updateChannelMap()
    {
        const auto layout = getChannelLayoutOfBus (true, 0);
        auto index = [&] (std::initializer_list<AudioChannelSet::ChannelType> types)
        {
            for (auto t : types)
            {
                const int i = layout.getChannelIndexForType (t);
                if (i >= 0)
                    return i;
            }
            return -1;
        };
        using T = AudioChannelSet;
        speakerChannel[FL] = index ({ T::left });
        speakerChannel[FR] = index ({ T::right });
        speakerChannel[FC] = index ({ T::centre });
        speakerChannel[BL] = index ({ T::leftSurroundRear });
        speakerChannel[BR] = index ({ T::rightSurroundRear });
        // 5.1 has one surround pair: it plays on the side speakers (as in Sidebar).
        speakerChannel[SL] = index ({ T::leftSurroundSide, T::leftSurround });
        speakerChannel[SR] = index ({ T::rightSurroundSide, T::rightSurround });
        lfeChannel = index ({ T::LFE });
    }

    static constexpr float mixGain = 0.354f; // as in the Headphone Surround plugin
    static constexpr float ceiling = 0.89f;

    std::array<dsp::Convolution, numSpeakers> convolutions;
    std::array<int, numSpeakers> speakerChannel { 0, 1, 2, 6, 7, 4, 5 };
    int lfeChannel = 3;
    std::array<std::atomic<float>, numSpeakers + 1> levels {};
    dsp::IIR::Filter<float> lfe;
    AudioBuffer<float> scratch, sum;
    float limiterGain = 1.0f, limiterRelease = 0.9998f;
    std::atomic<float> gainDb { 0.0f };
    SmoothedValue<float> gain { 1.0f };
    String room, roomError;
};

// ---------- the plugin's window: room, import, and a note on head tracking ----------

inline SurroundEditor::SurroundEditor (Surround& p) : AudioProcessorEditor (p), surround (p)
{
    addAndMakeVisible (roomList);
    roomList.setModel (this);
    roomList.setRowHeight (36);
    roomList.setColour (ListBox::backgroundColourId, Colours::transparentBlack);
    roomList.setTitle ("Room");

    addAndMakeVisible (importButton);
    importButton.setTooltip ("Add your own rooms in the HeSuVi format (WAV files with 7 or 14 channels).");
    importButton.onClick = [this]
    {
        // A plain local first: MSVC does not take "this" inside the inner lambda's capture.
        SurroundEditor* self = this;
        Component::SafePointer<SurroundEditor> safeEditor (self);
        chooser = std::make_unique<FileChooser> ("Import HeSuVi presets", File(), "*.wav");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles
                                  | FileBrowserComponent::canSelectMultipleItems,
                              [safe = safeEditor] (const FileChooser& fc)
                              {
                                  if (safe == nullptr || fc.getResults().isEmpty())
                                      return;
                                  StringArray skipped;
                                  const auto last = safe->surround.importRooms (fc.getResults(), skipped);
                                  if (last.isNotEmpty())
                                  {
                                      safe->surround.setRoom (last);
                                      safe->surround.updateHostDisplay();
                                  }
                                  safe->refresh();
                                  if (! skipped.isEmpty())
                                      safe->message = "Not a HeSuVi preset: " + skipped.joinIntoString (", ");
                                  safe->repaint();
                              });
    };

    // Before the limiter: a loud room that crackles with a hard kick is turned down here. Stays as it is when another
    // room is chosen.
    for (auto* l : { &gainTitle, &gainValue })
    {
        addAndMakeVisible (l);
        l->setFont (ui::font (14.0f));
        l->setBorderSize ({ 0, 0, 0, 0 });
        l->setInterceptsMouseClicks (false, false);
    }
    gainTitle.setColour (Label::textColourId, ui::secondary);
    gainValue.setColour (Label::textColourId, ui::label);
    gainValue.setJustificationType (Justification::centredRight);
    addAndMakeVisible (gainSlider);
    gainSlider.setTitle ("Gain");
    gainSlider.setTooltip ("Turn this down if a loud room crackles. Double-click: 0 dB.");
    gainSlider.setRange (Surround::lowestGainDb, 0.0, 0.5);
    gainSlider.setDoubleClickReturnValue (true, 0.0);
    gainSlider.setColour (Slider::trackColourId, ui::accent.withAlpha (0.7f));
    gainSlider.setColour (Slider::backgroundColourId, ui::field);
    gainSlider.setValue (surround.getGainDb(), dontSendNotification);
    gainSlider.onValueChange = [this]
    {
        surround.setGainDb ((float) gainSlider.getValue());
        surround.updateHostDisplay();
        showGain();
    };

    setSize (820, 600);
    refresh();
    showGain();
    startTimerHz (30);
}

inline void SurroundEditor::showGain()
{
    const auto db = (double) surround.getGainDb();
    gainValue.setText (db == 0.0 ? String ("0 dB") : String (db, 1) + " dB", dontSendNotification);
}

inline void SurroundEditor::refresh()
{
    list = rooms();
    roomList.updateContent();
    for (int i = 0; i < (int) list.size(); ++i)
        if (list[(size_t) i].id == surround.getRoom())
            roomList.selectRow (i, false, true);
    message = surround.getRoomError();
    repaint();
}

inline void SurroundEditor::selectedRowsChanged (int row)
{
    if (! isPositiveAndBelow (row, (int) list.size()) || list[(size_t) row].id == surround.getRoom())
        return;
    surround.setRoom (list[(size_t) row].id);
    surround.updateHostDisplay(); // counts as a change of the plugin (save state not saved yet)
    message = surround.getRoomError();
    repaint();
}

inline void SurroundEditor::paintListBoxItem (int row, Graphics& g, int w, int h, bool selected)
{
    if (! isPositiveAndBelow (row, (int) list.size()))
        return;
    if (selected)
    {
        g.setColour (ui::accent.withAlpha (0.18f));
        g.fillRoundedRectangle (Rectangle<int> (w, h).toFloat().reduced (0.0f, 1.0f), 7.0f);
    }
    g.setColour (selected ? ui::label : ui::label.withAlpha (0.82f));
    g.setFont (ui::font (15.0f, selected ? 2 : 0));
    g.drawText (list[(size_t) row].name, 12, 0, w - 18, h, Justification::centredLeft);
}

inline void SurroundEditor::timerCallback()
{
    bool changed = false;
    for (int s = 0; s <= numSpeakers; ++s)
    {
        const float peak = surround.takeLevel (s);
        const float target = peak > 0.001f ? jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (peak) + 54.0f) / 54.0f) : 0.0f;
        auto& v = shown[(size_t) s];
        float next = v + (target - v) * (target > v ? 0.6f : 0.14f);
        if (next < 0.004f) next = 0.0f;
        changed = changed || std::abs (next - v) > 0.002f;
        v = next;
    }
    if (changed && isShowing())
        repaint (planArea());
}

// The room from above: the listener in the middle, the speakers around, each sending waves towards
// the listener that light up with its level.
inline void SurroundEditor::paint (Graphics& g)
{
    g.fillAll (ui::window);
    const auto plan = planArea().toFloat();
    String name;
    for (auto& r : list)
        if (r.id == surround.getRoom())
            name = r.name;
    g.setColour (ui::label);
    g.setFont (ui::font (26.0f, 2));
    g.drawText (name, plan.reduced (32, 0).withTrimmedTop (24).withHeight (34), Justification::centredLeft);
    g.setFont (ui::font (14.0f));
    g.setColour (message.isNotEmpty() ? ui::yellow : ui::secondary);
    g.drawFittedText (message.isNotEmpty() ? message : String ("A recorded room for headphones. It stays fixed when you turn your head."),
                      plan.reduced (32, 0).withTrimmedTop (57).withHeight (22).toNearestInt(), Justification::centredLeft, 1, 0.8f);

    const Point<float> c (plan.getCentreX(), plan.getY() + 90.0f + (plan.getHeight() - 90.0f) * 0.5f - 4.0f);
    const float radius = jmin (plan.getWidth() * 0.5f - 74.0f, (plan.getHeight() - 90.0f) * 0.5f - 46.0f);
    if (radius < 60.0f)
        return;
    g.setColour (ui::separator);
    g.drawEllipse (Rectangle<float> (radius * 2, radius * 2).withCentre (c), 1.0f);

    static const char* names[] { "Left", "Right", "Center", "Rear left", "Rear right", "Side left", "Side right", "Sub" };
    static const float angles[] { -30, 30, 0, -146, 146, -90, 90, 60 };
    for (int s = 0; s <= numSpeakers; ++s)
    {
        const bool used = surround.hasSpeaker (s);
        const float level = used ? shown[(size_t) s] : 0.0f;
        const float a = degreesToRadians (angles[s]);
        const Point<float> p (c.x + radius * std::sin (a), c.y - radius * std::cos (a));

        // waves: arcs around the speaker, opening towards the listener
        for (int w = 0; w < 5 && used; ++w)
        {
            const float lit = jlimit (0.0f, 1.0f, level * 5.0f - (float) w);
            if (lit <= 0.0f)
                break;
            Path arc;
            const float d = 27.0f + 13.0f * (float) w;
            arc.addCentredArc (p.x, p.y, d, d, a + MathConstants<float>::pi, -0.52f, 0.52f, true);
            g.setColour (ui::accent.withAlpha (lit * (0.95f - 0.15f * (float) w)));
            g.strokePath (arc, PathStrokeType (3.0f - 0.3f * (float) w, PathStrokeType::curved, PathStrokeType::rounded));
        }

        // the speaker, turned to the listener
        const auto turn = AffineTransform::rotation (a, p.x, p.y);
        const auto body = ! used ? ui::field.withAlpha (0.5f) : ui::field.interpolatedWith (ui::accent, 0.12f + 0.55f * level);
        Path box, cone;
        if (s == numSpeakers)
        {
            box.addRoundedRectangle (p.x - 15.0f, p.y - 15.0f, 30.0f, 30.0f, 5.0f);
            cone.addEllipse (p.x - 8.0f, p.y - 8.0f, 16.0f, 16.0f);
        }
        else
        {
            box.addRoundedRectangle (p.x - 17.0f, p.y - 12.0f, 34.0f, 21.0f, 4.0f);
            cone.addRoundedRectangle (p.x - 11.0f, p.y + 9.0f, 22.0f, 4.0f, 2.0f);
        }
        g.setColour (body);
        g.fillPath (box, turn);
        g.setColour (used ? ui::label.withAlpha (0.65f + 0.35f * level) : ui::separator);
        g.fillPath (cone, turn);

        const Point<float> t (c.x + (radius + 31.0f) * std::sin (a), c.y - (radius + 31.0f) * std::cos (a));
        g.setFont (ui::font (13.0f, 1));
        g.setColour (used ? ui::secondary : ui::separator.brighter (0.2f));
        const bool atSide = std::abs (std::sin (a)) > 0.95f;
        g.drawText (names[s], Rectangle<float> (84, 18).withCentre (atSide ? Point<float> (p.x, p.y + 31.0f) : t), Justification::centred, false);
    }

    // the listener from above, facing the center speaker
    g.setColour (ui::field.brighter (0.25f));
    g.fillEllipse (Rectangle<float> (92, 34).withCentre (c.translated (0, 7.0f)));
    Path nose;
    nose.addTriangle (c.x - 7.0f, c.y - 22.0f, c.x + 7.0f, c.y - 22.0f, c.x, c.y - 33.0f);
    g.setColour (ui::label);
    g.fillPath (nose);
    g.fillEllipse (Rectangle<float> (44, 50).withCentre (c));
    g.setColour (ui::accent.darker (0.25f));
    g.fillRoundedRectangle (Rectangle<float> (50, 7).withCentre (c), 3.5f);
    for (float side : { -1.0f, 1.0f })
        g.fillRoundedRectangle (Rectangle<float> (11, 27).withCentre (c.translated (side * 26.0f, 0)), 5.0f);
}

inline void SurroundEditor::resized()
{
    auto r = getLocalBounds().removeFromRight (listWidth).reduced (0, 22).withTrimmedRight (22);
    importButton.setBounds (r.removeFromBottom (32));
    r.removeFromBottom (14);
    gainSlider.setBounds (r.removeFromBottom (26).expanded (6, 0));
    auto words = r.removeFromBottom (20);
    gainValue.setBounds (words.removeFromRight (80));
    gainTitle.setBounds (words);
    r.removeFromBottom (12);
    roomList.setBounds (r);
}
} // namespace builtin
