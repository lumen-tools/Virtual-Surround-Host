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

class SurroundEditor : public AudioProcessorEditor
{
public:
    explicit SurroundEditor (Surround& p);
    void resized() override;
    void paint (Graphics& g) override;
    void refresh();

private:
    Surround& surround;
    Label title, roomLabel, note, status;
    ComboBox roomBox;
    TextButton importButton { "Import HeSuVi preset..." };
    std::vector<Room> list;
    std::unique_ptr<FileChooser> chooser;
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
        for (int i = 0; i < n; ++i)
        {
            const float bass = lfeIn != nullptr ? lfe.processSample (lfeIn[i]) : 0.0f;
            float l = (left[i] + bass) * mixGain;
            float r = (right[i] + bass) * mixGain;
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
        MemoryOutputStream out (dest, false);
        state.writeToStream (out);
    }

    void setStateInformation (const void* data, int size) override
    {
        const auto state = ValueTree::readFromData (data, (size_t) size);
        if (state.hasType ("HeadphoneSurround"))
        {
            const String wanted = state.getProperty ("room", defaultRoom);
            if (! setRoom (wanted))
                setRoom (defaultRoom);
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
    dsp::IIR::Filter<float> lfe;
    AudioBuffer<float> scratch, sum;
    float limiterGain = 1.0f, limiterRelease = 0.9998f;
    String room, roomError;
};

// ---------- the plugin's window: room, import, and a note on head tracking ----------

inline SurroundEditor::SurroundEditor (Surround& p) : AudioProcessorEditor (p), surround (p)
{
    title.setText ("Headphone Surround", dontSendNotification);
    title.setFont (FontOptions (20.0f, Font::bold));
    addAndMakeVisible (title);

    roomLabel.setText ("Room", dontSendNotification);
    addAndMakeVisible (roomLabel);
    addAndMakeVisible (roomBox);
    roomBox.onChange = [this]
    {
        const int i = roomBox.getSelectedItemIndex();
        if (isPositiveAndBelow (i, (int) list.size()) && list[(size_t) i].id != surround.getRoom())
        {
            surround.setRoom (list[(size_t) i].id);
            surround.updateHostDisplay(); // counts as a change of the plugin (save state not saved yet)
            refresh();
        }
    };

    addAndMakeVisible (importButton);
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
                                  safe->status.setText (skipped.isEmpty() ? String()
                                                            : "Not a HeSuVi preset: " + skipped.joinIntoString (", "),
                                                        dontSendNotification);
                              });
    };

    note.setText ("Binaural rooms in the HeSuVi format: a 7.1 speaker setup in a real room, for headphones. "
                  "Head tracking has no effect here: the rooms are fixed recordings. "
                  "For head tracking, choose a plugin that can turn the sound (e.g. APL Virtuoso).",
                  dontSendNotification);
    note.setJustificationType (Justification::topLeft);
    note.setMinimumHorizontalScale (1.0f);
    addAndMakeVisible (note);

    status.setJustificationType (Justification::topLeft);
    addAndMakeVisible (status);

    setSize (560, 200);
    refresh();
}

inline void SurroundEditor::refresh()
{
    list = rooms();
    roomBox.clear (dontSendNotification);
    int selected = 0;
    for (int i = 0; i < (int) list.size(); ++i)
    {
        roomBox.addItem (list[(size_t) i].name, i + 1);
        if (list[(size_t) i].id == surround.getRoom())
            selected = i + 1;
    }
    roomBox.setSelectedId (selected, dontSendNotification);
    status.setText (surround.getRoomError(), dontSendNotification);
}

inline void SurroundEditor::paint (Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (ResizableWindow::backgroundColourId));
}

inline void SurroundEditor::resized()
{
    auto r = getLocalBounds().reduced (16, 12);
    title.setBounds (r.removeFromTop (28));
    r.removeFromTop (8);
    auto row = r.removeFromTop (28);
    roomLabel.setBounds (row.removeFromLeft (60));
    importButton.setBounds (row.removeFromRight (190));
    row.removeFromRight (8);
    roomBox.setBounds (row);
    r.removeFromTop (10);
    note.setBounds (r.removeFromTop (54));
    status.setBounds (r);
}
} // namespace builtin
