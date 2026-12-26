// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Hosts a VST3 plugin (e.g. APL Virtuoso) and turns three of its parameters (yaw, pitch, roll)
// with head tracking received as OSC in the IEM SceneRotator format (/SceneRotator/yaw, /pitch,
// /roll), e.g. from Supperware's Bridgehead.

#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_osc/juce_osc.h>
#include "BinaryData.h"
#include "DirectDevice.h"
#include "SystemVolume.h"
#include "SpeakerSetup.h"
#include "DeviceNames.h"
#include "CableSetup.h"
#include "OutputVolume.h"
#include "TrayMenu.h"
#include "SaveStates.h"
#include "NativeClip.h"
#include "Look.h"
#include "BuiltinSurround.h"
#include "AutoEqData.h"

#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <set>

using namespace juce;

#if JUCE_MAC
void requestMicrophoneAccess (std::function<void (bool)> callback); // MicrophonePermission.mm
#endif
#if VSH_ASAN
void setAsanReportFolder (const std::string& folder); // AsanOptions.cpp (diagnose build only)
#endif

namespace
{
constexpr int defaultOscPort = 9000; // port of the IEM SceneRotator format (e.g. Bridgehead profile "IEM Scene Rotator YPR")
constexpr int minWidth = 900;
constexpr int barHeight = 268;
const String autoEqBase ("https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/");
const std::array<const char*, 3> axisNames { "Yaw", "Pitch", "Roll" };
const std::array<float, 3> fallbackRange { 180.0f, 90.0f, 90.0f }; // +/- degrees if the plugin text can't be parsed
const std::array<bool, 3> defaultInvert { false, false, false };

const Colour green (0xff63d6a6);
const Colour amber (0xfff3c659);
const Colour red   (0xfff27b69);
const Colour grey  (0xff8a8a8a);
const Colour panel (0xff1a2632);

// Channel routing that puts side before back (Windows sends 7.1 as L R C LFE back back side side).
const char* const swapSideRear = "0,1,2,3,6,7,4,5";

// The standard routing of the system (as most plugins want it) and the one with side and rear
// swapped, as stored in "inputMap" ("" = 1:1). Windows needs the swap as standard, the Mac not.
#if JUCE_WINDOWS
const char* const standardRouting = swapSideRear;
const char* const swappedRouting  = "";
#else
const char* const standardRouting = "";
const char* const swappedRouting  = swapSideRear;
#endif

// The numbers in the Channels window follow the speakers (5/6 side, 7/8 rear), so Standard reads 1 to 8 on
// both systems. Windows itself sends the rear pair first; that order only exists in the stored routing.
// Turns a device channel into the shown one and back.
inline int shownChannel (int channel)
{
   #if JUCE_WINDOWS
    if (channel >= 4 && channel < 8)
        return channel < 6 ? channel + 2 : channel - 2;
   #endif
    return channel;
}

// While VSH runs, it tells other programs (Live Meter) its channel routing and the device it
// records: a small text file in the user folder, refreshed every two seconds and deleted on exit.
// Readers treat a file older than a few seconds as "VSH is not running" (e.g. after a crash).
inline File statusFile() { return states::userFolder (states::appName).getChildFile ("status.txt"); }

inline void writeStatus (const String& routing, const String& device, const String& output)
{
    const auto file = statusFile();
    const auto text = "routing=" + routing + "\ndevice=" + device + "\n" + (output.isNotEmpty() ? "output=" + output + "\n" : String());
    if (file.existsAsFile() && file.loadFileAsString() == text)
        file.setLastModificationTime (Time::getCurrentTime()); // only the heartbeat
    else if (file.getParentDirectory().createDirectory())
        file.replaceWithText (text, false, false, "\n");
}

struct InputLayout
{
    const char* name;
    AudioChannelSet set;
};

std::vector<InputLayout> inputLayouts()
{
    return { { "7.1 (8 channels)",    AudioChannelSet::create7point1() },
             { "5.1 (6 channels)",    AudioChannelSet::create5point1() },
             { "Stereo (2 channels)", AudioChannelSet::stereo() } };
}


Array<File> pluginFolders()
{
    Array<File> roots;
   #if JUCE_WINDOWS
    roots.add (File ("C:\\Program Files\\Common Files\\VST3"));
   #elif JUCE_MAC
    roots.add (File ("/Library/Audio/Plug-Ins/VST3"));
    roots.add (File::getSpecialLocation (File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins/VST3"));
   #else
    roots.add (File::getSpecialLocation (File::userHomeDirectory).getChildFile (".vst3"));
    roots.add (File ("/usr/lib/vst3"));
   #endif
    return roots;
}

// Lists installed VST3 plugins by file name only - nothing is loaded, so this is fast and safe.
Array<File> findInstalledPlugins()
{
    Array<File> result;
    for (auto& root : pluginFolders())
    {
        if (! root.isDirectory())
            continue;
        for (const auto& entry : RangedDirectoryIterator (root, true, "*.vst3", File::findFilesAndDirectories))
        {
            auto f = entry.getFile();
            // Skip files inside another .vst3 bundle.
            if (f.getParentDirectory().getFullPathName().containsIgnoreCase (".vst3"))
                continue;
            result.addIfNotAlreadyThere (f);
        }
    }
    std::sort (result.begin(), result.end(),
               [] (const File& a, const File& b) { return a.getFileName().compareIgnoreCase (b.getFileName()) < 0; });
    return result;
}

// Plugin scanning runs in a separate process (this program started with --scan-plugin), like in
// a DAW: a plugin that crashes or hangs while being scanned only ends that process.
constexpr const char* scanPluginArg = "--scan-plugin";

// Child process: writes the plugins inside one file as XML, then the process ends.
void scanPluginFileToXml (const String& pluginFile, const File& resultFile)
{
    AudioPluginFormatManager formats;
    addDefaultFormatsToManager (formats);
    KnownPluginList found;
    for (auto* format : formats.getFormats())
        if (format->fileMightContainThisPluginType (pluginFile))
        {
            OwnedArray<PluginDescription> types;
            format->findAllTypesForFile (types, pluginFile);
            for (auto* t : types)
                found.addType (*t);
        }
    if (auto xml = found.createXml())
        xml->writeTo (resultFile);
}

// Main program: scans the given files one by one, each in its own child process.
class PluginScanThread : public Thread
{
public:
    // Results are delivered on the message thread. xml == nullptr: the scan crashed or hung.
    std::function<void (const String& file, int index, int total)> onProgress;
    std::function<void (const String& file, std::shared_ptr<XmlElement> xml)> onResult;
    std::function<void()> onFinished;

    explicit PluginScanThread (StringArray filesToScan) : Thread ("Plugin scan"), files (std::move (filesToScan))
    {
        selfRef = this; // created here on the message thread, copied by the scan thread
    }
    ~PluginScanThread() override { stopThread (10000); }

    void run() override
    {
        const auto exe = File::getSpecialLocation (File::currentExecutableFile).getFullPathName();
        for (int i = 0; i < files.size() && ! threadShouldExit(); ++i)
        {
            const auto file = files[i];
            post ([this, file, i] { if (onProgress) onProgress (file, i, files.size()); });

            auto resultFile = File::createTempFile (".xml");
            std::shared_ptr<XmlElement> xml;
            ChildProcess child;
            if (child.start (StringArray { exe, scanPluginArg, file, resultFile.getFullPathName() }, 0))
            {
                const auto start = Time::getMillisecondCounter();
                while (child.isRunning() && ! threadShouldExit() && Time::getMillisecondCounter() - start < 120000)
                    child.waitForProcessToFinish (200);
                if (child.isRunning())
                    child.kill();                        // hung, or the program is closing
                else if (child.getExitCode() == 0)
                    xml = parseXML (resultFile);        // nullptr if it crashed before writing
            }
            resultFile.deleteFile();
            if (threadShouldExit())
                return;
            post ([this, file, xml] { if (onResult) onResult (file, xml); });
        }
        post ([this] { if (onFinished) onFinished(); });
    }

private:
    void post (std::function<void()> f)
    {
        MessageManager::callAsync ([safe = selfRef, f]
                                   { if (safe != nullptr) f(); });
    }

    StringArray files;
    WeakReference<PluginScanThread> selfRef;
    JUCE_DECLARE_WEAK_REFERENCEABLE (PluginScanThread)
};

// Returns the loopback "family" of a virtual audio device (input and output side of the same
// cable have different names, e.g. "CABLE Output" / "CABLE Input"), or an empty string.
String loopbackFamily (const String& name)
{
    for (auto* word : { "blackhole", "loopback", "soundflower", "vb-audio", "cable", "voicemeeter", "virtual" })
        if (name.containsIgnoreCase (word))
            return word;
    return {};
}

bool sameLoopback (const String& input, const String& output)
{
    // A playback device that is recorded hears itself only if VSH plays to that very device.
    if (input.endsWith (" [Loopback]"))
        return input.dropLastCharacters (11) == output;
    const auto family = loopbackFamily (input);
    return family.isNotEmpty() && family == loopbackFamily (output);
}

// FlexASIO keeps its input/output devices in %USERPROFILE%\FlexASIO.toml.
std::pair<String, String> readFlexAsioDevices()
{
    const auto file = File::getSpecialLocation (File::userHomeDirectory).getChildFile ("FlexASIO.toml");
    String section, input, output;
    for (auto line : StringArray::fromLines (file.loadFileAsString()))
    {
        line = line.trim();
        if (line.startsWith ("["))
            section = line.removeCharacters ("[] ").toLowerCase();
        else if (line.startsWithIgnoreCase ("device") && line.contains ("="))
        {
            const auto value = line.fromFirstOccurrenceOf ("=", false, false).trim().unquoted();
            if (section == "input")  input = value;
            if (section == "output") output = value;
        }
    }
    return { input, output };
}

#if JUCE_WINDOWS
//==============================================================================
// FlexASIO only starts when its input already receives audio (e.g. the VB-Audio Hi-Fi Cable that the
// music is played into). With "FlexASIO start sound" on, every deliberate opening of FlexASIO - app start
// with FlexASIO as the saved device, or choosing it in Audio settings - first plays a short, very quiet
// noise burst into the playback side of that input, so the driver starts without playing music first.
// Automatic reopening by the watchdog plays nothing.

// The playback device that feeds a capture device:
// "Hi-Fi Cable Output (VB-Audio Hi-Fi Cable)" -> "Hi-Fi Cable Input (VB-Audio Hi-Fi Cable)",
// "Speakers (Realtek) [Loopback]" -> "Speakers (Realtek)".
String playbackSideOf (const String& capture, const StringArray& outputs)
{
    if (capture.isEmpty())
        return {};

    const String loopbackSuffix (" [Loopback]");
    if (capture.endsWithIgnoreCase (loopbackSuffix))
    {
        const auto name = capture.dropLastCharacters (loopbackSuffix.length()).trim();
        for (auto& o : outputs)
            if (o.equalsIgnoreCase (name))
                return o;
    }

    // Same name with "Output" -> "Input" (MME cuts names short, so a prefix is enough).
    const auto swapped = capture.replace ("Output", "Input");
    if (swapped != capture)
        for (auto& o : outputs)
            if (o.startsWithIgnoreCase (swapped))
                return o;

    // Same driver in brackets, e.g. "(VB-Audio Hi-Fi Cable)", on its input side.
    const auto driver = capture.fromLastOccurrenceOf ("(", true, false).upToFirstOccurrenceOf (")", true, false);
    if (driver.length() > 2)
        for (auto& o : outputs)
            if (o.containsIgnoreCase (driver) && o.containsIgnoreCase ("Input"))
                return o;
    return {};
}

// A short, very quiet burst of soft white noise (about half a second, faded in and out).
class StartSound : private AudioIODeviceCallback
{
public:
    ~StartSound() override { stop(); }

    // Starts the noise on the playback side of FlexASIO's input. False if that device was not found.
    bool start()
    {
        stop();
        if (wasapi == nullptr)
            wasapi.reset (AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::shared));
        if (wasapi == nullptr)
            return false;

        wasapi->scanForDevices();
        auto capture = readFlexAsioDevices().first;
        if (capture.isEmpty()) // FlexASIO uses the default recording device
            capture = wasapi->getDeviceNames (true)[wasapi->getDefaultDeviceIndex (true)];

        const auto target = playbackSideOf (capture, wasapi->getDeviceNames (false));
        if (target.isEmpty())
            return false;

        device.reset (wasapi->createDevice (target, {}));
        if (device == nullptr)
            return false;

        BigInteger outputs;
        outputs.setRange (0, jlimit (1, 2, device->getOutputChannelNames().size()), true);
        const auto rates = device->getAvailableSampleRates();
        const double rate = rates.contains (48000.0) || rates.isEmpty() ? 48000.0 : rates[0];
        if (device->open ({}, outputs, rate, device->getDefaultBufferSize()).isNotEmpty())
        {
            device.reset();
            return false;
        }
        device->start (this);
        return true;
    }

    void stop()
    {
        if (device != nullptr)
        {
            device->stop();
            device->close();
            device.reset();
        }
    }

private:
    void audioDeviceAboutToStart (AudioIODevice* d) override
    {
        position = 0;
        length = jmax (1, (int) (d->getCurrentSampleRate() * 0.5));
    }

    void audioDeviceStopped() override {}

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int numSamples,
                                           const AudioIODeviceCallbackContext&) override
    {
        for (int i = 0; i < numSamples; ++i, ++position)
        {
            float s = 0.0f;
            if (position < length)
            {
                // Raised-cosine envelope over the whole burst: a soft "shh" without clicks.
                const auto env = 0.5f - 0.5f * std::cos (MathConstants<float>::twoPi * (float) position / (float) length);
                s = gain * env * (random.nextFloat() * 2.0f - 1.0f);
            }
            for (int ch = 0; ch < numOut; ++ch)
                if (out[ch] != nullptr)
                    out[ch][i] = s;
        }
    }

    static constexpr float gain = 0.004f; // peak about -48 dBFS
    std::unique_ptr<AudioIODeviceType> wasapi;
    std::unique_ptr<AudioIODevice> device;
    Random random;
    int position = 0, length = 1;
};

struct FlexAsioStart
{
    bool enabled = false;     // global switch "FlexASIO start sound"
    bool suppressed = false;  // automatic reopen by the watchdog: no sound
    int generation = 0;
    StartSound sound;
};

// Wraps JUCE's ASIO device: plays the start sound while FlexASIO is being opened (and started).
class StartingAsioDevice : public AudioIODevice
{
public:
    StartingAsioDevice (std::unique_ptr<AudioIODevice> d, std::shared_ptr<FlexAsioStart> s)
        : AudioIODevice (d->getName(), d->getTypeName()), inner (std::move (d)), starter (std::move (s)) {}

    AudioIODevice& getInner() { return *inner; }

    String open (const BigInteger& ins, const BigInteger& outs, double rate, int block) override
    {
        const bool withSound = starter->enabled && ! starter->suppressed
                               && getName().containsIgnoreCase ("FlexASIO") && starter->sound.start();
        if (! withSound)
            return inner->open (ins, outs, rate, block);

        const int generation = ++starter->generation;
        Thread::sleep (250); // let the noise reach FlexASIO's input first
        const auto error = inner->open (ins, outs, rate, block); // also starts the driver
        Timer::callAfterDelay (1000, [weak = std::weak_ptr<FlexAsioStart> (starter), generation]
                               {
                                   if (auto s = weak.lock(); s != nullptr && s->generation == generation)
                                       s->sound.stop();
                               });
        return error;
    }

    void close() override                                  { inner->close(); }
    bool isOpen() override                                 { return inner->isOpen(); }
    void start (AudioIODeviceCallback* c) override         { inner->start (c); }
    void stop() override                                   { inner->stop(); }
    bool isPlaying() override                              { return inner->isPlaying(); }
    String getLastError() override                         { return inner->getLastError(); }
    StringArray getOutputChannelNames() override           { return inner->getOutputChannelNames(); }
    StringArray getInputChannelNames() override            { return inner->getInputChannelNames(); }
    std::optional<BigInteger> getDefaultOutputChannels() const override { return inner->getDefaultOutputChannels(); }
    std::optional<BigInteger> getDefaultInputChannels() const override  { return inner->getDefaultInputChannels(); }
    Array<double> getAvailableSampleRates() override       { return inner->getAvailableSampleRates(); }
    Array<int> getAvailableBufferSizes() override          { return inner->getAvailableBufferSizes(); }
    int getDefaultBufferSize() override                    { return inner->getDefaultBufferSize(); }
    int getCurrentBufferSizeSamples() override             { return inner->getCurrentBufferSizeSamples(); }
    double getCurrentSampleRate() override                 { return inner->getCurrentSampleRate(); }
    int getCurrentBitDepth() override                      { return inner->getCurrentBitDepth(); }
    BigInteger getActiveOutputChannels() const override    { return inner->getActiveOutputChannels(); }
    BigInteger getActiveInputChannels() const override     { return inner->getActiveInputChannels(); }
    int getOutputLatencyInSamples() override               { return inner->getOutputLatencyInSamples(); }
    int getInputLatencyInSamples() override                { return inner->getInputLatencyInSamples(); }
    AudioWorkgroup getWorkgroup() const override           { return inner->getWorkgroup(); }
    bool hasControlPanel() const override                  { return inner->hasControlPanel(); }
    bool showControlPanel() override                       { return inner->showControlPanel(); }
    bool setAudioPreprocessingEnabled (bool b) override    { return inner->setAudioPreprocessingEnabled (b); }
    int getXRunCount() const noexcept override             { return inner->getXRunCount(); }

private:
    std::unique_ptr<AudioIODevice> inner;
    std::shared_ptr<FlexAsioStart> starter;
};

class StartingAsioType : public AudioIODeviceType, private AudioIODeviceType::Listener
{
public:
    StartingAsioType (std::unique_ptr<AudioIODeviceType> t, std::shared_ptr<FlexAsioStart> s)
        : AudioIODeviceType (t->getTypeName()), inner (std::move (t)), starter (std::move (s))
    {
        inner->addListener (this);
    }

    ~StartingAsioType() override { inner->removeListener (this); }

    void scanForDevices() override                               { inner->scanForDevices(); }
    StringArray getDeviceNames (bool forInput) const override    { return inner->getDeviceNames (forInput); }
    int getDefaultDeviceIndex (bool forInput) const override     { return inner->getDefaultDeviceIndex (forInput); }
    bool hasSeparateInputsAndOutputs() const override            { return inner->hasSeparateInputsAndOutputs(); }

    int getIndexOfDevice (AudioIODevice* d, bool asInput) const override
    {
        if (auto* wrapped = dynamic_cast<StartingAsioDevice*> (d))
            d = &wrapped->getInner();
        return inner->getIndexOfDevice (d, asInput);
    }

    AudioIODevice* createDevice (const String& output, const String& input) override
    {
        std::unique_ptr<AudioIODevice> d (inner->createDevice (output, input));
        return d != nullptr ? new StartingAsioDevice (std::move (d), starter) : nullptr;
    }

private:
    void audioDeviceListChanged() override { callDeviceChangeListeners(); }

    std::unique_ptr<AudioIODeviceType> inner;
    std::shared_ptr<FlexAsioStart> starter;
};

#endif

class HostDeviceManager : public AudioDeviceManager
{
public:
   #if JUCE_WINDOWS
    std::shared_ptr<FlexAsioStart> flexAsioStart = std::make_shared<FlexAsioStart>();
   #endif

    void createAudioDeviceTypes (OwnedArray<AudioIODeviceType>& types) override
    {
        AudioDeviceManager::createAudioDeviceTypes (types);
       #if JUCE_WINDOWS
        for (int i = 0; i < types.size(); ++i)
            if (types[i]->getTypeName() == "ASIO")
            {
                std::unique_ptr<AudioIODeviceType> asio (types.removeAndReturn (i));
                types.insert (i, new StartingAsioType (std::move (asio), flexAsioStart));
            }
       #endif
        // Virtual device in, headphones out, with clock drift correction - no ASIO driver or
        // aggregate device needed. Listed first, so it is the default for a new setup.
        if (auto system = vsh::DirectAudioType::createSystemType())
            types.insert (0, new vsh::DirectAudioType (std::move (system)));
    }
};

float parseDegrees (const String& text)
{
    return text.retainCharacters ("-0123456789.").getFloatValue();
}
} // namespace

//==============================================================================
// AutoEq headphone correction: parses AutoEq "ParametricEQ.txt" profiles and runs them as biquads.
struct EqBand
{
    enum Type { peak, lowShelf, highShelf };
    Type type = peak;
    double freq = 1000.0, gainDb = 0.0, q = 0.707;
};

struct EqProfile
{
    double preampDb = 0.0;
    std::vector<EqBand> bands;
    bool isEmpty() const { return bands.empty() && std::abs (preampDb) < 1.0e-9; }
};

// "Preamp: -3.1 dB" / "Filter 1: ON PK Fc 156 Hz Gain -5.2 dB Q 0.73" (also LSC/HSC).
EqProfile parseAutoEq (const String& text)
{
    EqProfile profile;
    for (auto line : StringArray::fromLines (text))
    {
        line = line.trim();
        if (line.startsWithIgnoreCase ("Preamp:"))
        {
            profile.preampDb = line.fromFirstOccurrenceOf (":", false, false).getDoubleValue();
            continue;
        }
        if (! line.startsWithIgnoreCase ("Filter") || ! line.containsIgnoreCase (" ON "))
            continue;

        auto tokens = StringArray::fromTokens (line.fromFirstOccurrenceOf (":", false, false), " ", {});
        tokens.removeEmptyStrings();
        EqBand band;
        const auto type = tokens[1].toUpperCase();
        if (type == "PK" || type == "PEQ")              band.type = EqBand::peak;
        else if (type == "LSC" || type == "LS")         band.type = EqBand::lowShelf;
        else if (type == "HSC" || type == "HS")         band.type = EqBand::highShelf;
        else continue;                                  // unsupported filter types are skipped

        for (int i = 0; i + 1 < tokens.size(); ++i)
        {
            if (tokens[i] == "Fc")        band.freq   = tokens[i + 1].getDoubleValue();
            else if (tokens[i] == "Gain") band.gainDb = tokens[i + 1].getDoubleValue();
            else if (tokens[i] == "Q")    band.q      = tokens[i + 1].getDoubleValue();
        }
        if (band.freq > 0.0 && band.q > 0.0)
            profile.bands.push_back (band);
    }
    return profile;
}

class HeadphoneEq
{
public:
    static constexpr int maxBands = 24;

    bool isActive() const { return enabled; }

    // Called from the message thread.
    void setProfile (const EqProfile& p, bool enable)
    {
        const SpinLock::ScopedLockType sl (lock);
        profile = p;
        enabled = enable && ! p.isEmpty();
        updateCoefficients();
    }

    void prepare (double newSampleRate)
    {
        const SpinLock::ScopedLockType sl (lock);
        sampleRate = newSampleRate;
        updateCoefficients();
    }

    // Audio thread: first two output channels (left/right).
    void process (float* const* outputs, int numOutputs, int numSamples)
    {
        const SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked() || ! enabled)
            return;
        for (int ch = 0; ch < jmin (2, numOutputs); ++ch)
        {
            auto* d = outputs[ch];
            if (d == nullptr)
                continue;
            for (int i = 0; i < numSamples; ++i)
            {
                double x = d[i] * preampGain;
                for (int b = 0; b < numBands; ++b)
                {
                    auto& c = coeffs[(size_t) b];
                    auto& st = state[(size_t) ch][(size_t) b];
                    const double y = c.b0 * x + st.z1;
                    st.z1 = c.b1 * x - c.a1 * y + st.z2;
                    st.z2 = c.b2 * x - c.a2 * y;
                    x = y;
                }
                d[i] = (float) x;
            }
        }
    }

private:
    struct Coeffs { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct State  { double z1 = 0, z2 = 0; };

    // RBJ cookbook biquads (as used by Equalizer APO for AutoEq profiles).
    void updateCoefficients()
    {
        numBands = jmin ((int) profile.bands.size(), maxBands);
        preampGain = std::pow (10.0, profile.preampDb / 20.0);
        for (int b = 0; b < numBands; ++b)
        {
            const auto& band = profile.bands[(size_t) b];
            const double A = std::pow (10.0, band.gainDb / 40.0);
            const double w0 = MathConstants<double>::twoPi * jlimit (10.0, sampleRate * 0.49, band.freq) / sampleRate;
            const double cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * band.q);
            double b0, b1, b2, a0, a1, a2;
            if (band.type == EqBand::peak)
            {
                b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
                a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
            }
            else
            {
                const double sq = 2 * std::sqrt (A) * alpha;
                const double sign = band.type == EqBand::lowShelf ? 1.0 : -1.0;
                b0 =        A * ((A + 1) - sign * (A - 1) * cw + sq);
                b1 = sign * 2 * A * ((A - 1) - sign * (A + 1) * cw);
                b2 =        A * ((A + 1) - sign * (A - 1) * cw - sq);
                a0 =            (A + 1) + sign * (A - 1) * cw + sq;
                a1 = -sign * 2 * ((A - 1) + sign * (A + 1) * cw);
                a2 =            (A + 1) + sign * (A - 1) * cw - sq;
            }
            coeffs[(size_t) b] = { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
        }
        for (auto& ch : state)
            for (auto& st : ch)
                st = {};
    }

    SpinLock lock;
    EqProfile profile;
    bool enabled = false;
    double sampleRate = 48000.0, preampGain = 1.0;
    int numBands = 0;
    std::array<Coeffs, maxBands> coeffs {};
    std::array<std::array<State, maxBands>, 2> state {};
};

// Magnitude response of a profile's bands in dB (preamp excluded), for drawing the curve.
double eqResponseDb (const EqProfile& profile, double freq, double fs = 48000.0)
{
    double totalDb = 0.0;
    const std::complex<double> z1 = std::polar (1.0, -MathConstants<double>::twoPi * freq / fs);
    const auto z2 = z1 * z1;
    for (const auto& band : profile.bands)
    {
        const double A = std::pow (10.0, band.gainDb / 40.0);
        const double w0 = MathConstants<double>::twoPi * jlimit (10.0, fs * 0.49, band.freq) / fs;
        const double cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * band.q);
        double b0, b1, b2, a0, a1, a2;
        if (band.type == EqBand::peak)
        {
            b0 = 1 + alpha * A; b1 = -2 * cw; b2 = 1 - alpha * A;
            a0 = 1 + alpha / A; a1 = -2 * cw; a2 = 1 - alpha / A;
        }
        else
        {
            const double sq = 2 * std::sqrt (A) * alpha;
            const double sign = band.type == EqBand::lowShelf ? 1.0 : -1.0;
            b0 =        A * ((A + 1) - sign * (A - 1) * cw + sq);
            b1 = sign * 2 * A * ((A - 1) - sign * (A + 1) * cw);
            b2 =        A * ((A + 1) - sign * (A - 1) * cw - sq);
            a0 =            (A + 1) + sign * (A - 1) * cw + sq;
            a1 = -sign * 2 * ((A - 1) + sign * (A + 1) * cw);
            a2 =            (A + 1) + sign * (A - 1) * cw - sq;
        }
        const auto h = (b0 + b1 * z1 + b2 * z2) / (a0 + a1 * z1 + a2 * z2);
        totalDb += 20.0 * std::log10 (jmax (1.0e-9, std::abs (h)));
    }
    return totalDb;
}

class EqCurve : public Component
{
public:
    void setProfile (const EqProfile& p) { profile = p; repaint(); }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (Colour (0xff1b1b1b));
        g.fillRoundedRectangle (r, 6.0f);
        auto plot = r.reduced (34.0f, 16.0f).withTrimmedBottom (10.0f);
        const float range = 12.0f;
        auto xFor = [&] (double f) { return plot.getX() + plot.getWidth() * (float) (std::log10 (f / 20.0) / 3.0); };
        auto yFor = [&] (double db) { return plot.getCentreY() - plot.getHeight() * 0.5f * (float) (jlimit (-range, range, (float) db) / range); };

        g.setFont (FontOptions (11.0f));
        for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
        {
            g.setColour (Colours::white.withAlpha (0.08f));
            g.drawVerticalLine ((int) xFor (f), plot.getY(), plot.getBottom());
            g.setColour (Colours::grey);
            g.drawText (f >= 1000.0 ? String ((int) (f / 1000)) + "k" : String ((int) f),
                        (int) xFor (f) - 16, (int) plot.getBottom() + 2, 32, 14, Justification::centred);
        }
        for (double db : { -12.0, -6.0, 0.0, 6.0, 12.0 })
        {
            g.setColour (Colours::white.withAlpha (std::abs (db) < 0.01 ? 0.25f : 0.08f));
            g.drawHorizontalLine ((int) yFor (db), plot.getX(), plot.getRight());
            g.setColour (Colours::grey);
            g.drawText ((db > 0 ? "+" : "") + String ((int) db), 2, (int) yFor (db) - 7, 28, 14, Justification::centredRight);
        }

        if (profile.bands.empty())
        {
            g.setColour (Colours::grey);
            g.setFont (FontOptions (14.0f));
            g.drawText ("No correction", plot, Justification::centred);
            return;
        }

        Path curve;
        for (int i = 0; i <= 300; ++i)
        {
            const double f = 20.0 * std::pow (1000.0, i / 300.0);
            const auto pt = Point<float> (xFor (f), yFor (eqResponseDb (profile, f)));
            if (i == 0) curve.startNewSubPath (pt); else curve.lineTo (pt);
        }
        g.setColour (Colour (0xff4aa3df));
        g.strokePath (curve, PathStrokeType (2.0f));
    }

private:
    EqProfile profile;
};

//==============================================================================
// Apple-style palette (dark appearance).
// Twelve input level meters (green, yellow, red), fed with peak values from the audio thread.
// The list of formats.
static const char* const formatNames[] { "Stereo", "5.1", "7.1" };

class LevelMeters : public Component, private Timer
{
public:
    static constexpr int numMeters = 12;
    std::function<float (int)> takePeak;   // returns and resets the latest peak for a channel
    StringArray names;                     // names of the active channels

    LevelMeters() { startTimerHz (30); }

    void paint (Graphics& g) override
    {
        const int count = jlimit (1, numMeters, names.size());
        const auto r = getLocalBounds().toFloat();
        const float labelH = 16.0f, step = r.getWidth() / (float) count, w = jmin (18.0f, step - 6.0f);
        const auto place = [] (float level) { return jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (level, -60.0f) + 60.0f) / 60.0f); };
        for (int i = 0; i < count; ++i)
        {
            const Rectangle<float> bar (r.getX() + step * ((float) i + 0.5f) - w * 0.5f, r.getY(), w, r.getHeight() - labelH - 3.0f);
            g.setColour (ui::field);
            g.fillRoundedRectangle (bar, 3.0f);
            const float level = place (display[(size_t) i]), top = place (held[(size_t) i]);
            const bool hot = held[(size_t) i] >= 0.99f;
            if (level > 0.0f)
            {
                const auto fill = bar.withTop (bar.getBottom() - bar.getHeight() * level);
                g.setGradientFill ({ hot ? ui::red : ui::accent, 0, bar.getY(), ui::accent.withAlpha (0.45f), 0, bar.getBottom(), false });
                g.fillRoundedRectangle (fill, 3.0f);
            }
            if (top > 0.0f)
            {
                g.setColour (hot ? ui::red : ui::label.withAlpha (0.85f));
                g.fillRect (bar.getX(), bar.getBottom() - bar.getHeight() * top, w, 2.0f);
            }
            g.setColour (level > 0.0f ? ui::label : ui::secondary);
            g.setFont (ui::font (11.5f, 1));
            if (i < names.size())
                g.drawText (names[i], Rectangle<float> (step, labelH).withCentre ({ bar.getCentreX(), r.getBottom() - labelH * 0.5f }),
                            Justification::centred, false);
        }
    }

private:
    void timerCallback() override
    {
        if (! takePeak || ! isShowing())
            return;
        const auto now = Time::getMillisecondCounter();
        for (size_t i = 0; i < (size_t) numMeters; ++i)
        {
            const float peak = takePeak ((int) i);
            display[i] = jmax (peak, display[i] * 0.90f); // slow, calm release
            if (peak >= held[i] || now - heldSince[i] > 1500) { held[i] = peak; heldSince[i] = now; }
        }
        repaint();
    }

    std::array<float, numMeters> held {};
    std::array<uint32, numMeters> heldSince {};
    std::array<float, numMeters> display {};
};

// Top view of the head that turns with the tracked yaw, plus the three angles.
class HeadIndicator : public Component, private Timer
{
public:
    std::function<std::array<float, 3>()> getAngles;   // yaw, pitch, roll in degrees

    HeadIndicator() { startTimerHz (30); }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        auto circleArea = r.removeFromLeft (r.getHeight()).reduced (6.0f);
        const auto c = circleArea.getCentre();
        const float radius = circleArea.getWidth() * 0.5f;

        g.setColour (ui::separator);
        g.drawEllipse (circleArea, 1.0f);
        g.setColour (ui::secondary.withAlpha (0.6f));
        g.setFont (FontOptions (9.0f));
        g.drawText ("front", (int) (c.x - 20), (int) circleArea.getY() - 1, 40, 10, Justification::centred);

        // head: circle + nose, rotated by yaw (positive yaw = turned left)
        const float angle = degreesToRadians (angles[0]);
        Path head;
        head.addEllipse (-radius * 0.40f, -radius * 0.46f, radius * 0.80f, radius * 0.92f);
        Path nose;
        nose.addTriangle (-radius * 0.16f, -radius * 0.40f, radius * 0.16f, -radius * 0.40f, 0.0f, -radius * 0.72f);
        const auto t = AffineTransform::rotation (angle).translated (c);
        head.applyTransform (t);
        nose.applyTransform (t);
        g.setColour (ui::accent);
        g.fillPath (head);
        g.setColour (ui::label);
        g.fillPath (nose);

        g.setColour (ui::label);
        g.setFont (FontOptions (12.0f));
        auto text = r.reduced (10.0f, 0.0f);
        const char* names[] = { "Yaw", "Pitch", "Roll" };
        for (int i = 0; i < 3; ++i)
        {
            auto line = text.removeFromTop (text.getHeight() / (float) (3 - i));
            g.setColour (ui::secondary);
            g.drawText (names[i], line.removeFromLeft (44.0f), Justification::centredLeft);
            g.setColour (ui::label);
            g.drawText (String (angles[(size_t) i], 0) + String::fromUTF8 ("\xc2\xb0"), line, Justification::centredLeft);
        }
    }

private:
    void timerCallback() override
    {
        if (getAngles && isShowing())
        {
            angles = getAngles();
            repaint();
        }
    }

    std::array<float, 3> angles {};
};

// Scrollable sidebar content; the owner paints the grouped sections.
struct SidebarContent : public Component
{
    std::function<void (Graphics&)> onPaint;
    void paint (Graphics& g) override { if (onPaint) onPaint (g); }
};

//==============================================================================
// Runs the plugin on the audio thread.
//==============================================================================
// The plugin area: shows its content in a native child view (Mac) or child window (Windows) of
// its own. JUCE cuts components off at their parent's edges, but a plugin editor is a native view
// that sits right in the main window: scrolled, it lay over the sidebar and the scrollbars. A
// native child cuts off the native views inside it at its edges.
#if JUCE_MAC
using ClippedHostBase = NSViewComponent;
#elif JUCE_WINDOWS
using ClippedHostBase = HWNDComponent;
#else
using ClippedHostBase = Component;
#endif

class ClippedHost : public ClippedHostBase
{
public:
    ClippedHost()
    {
        content.setOpaque (true);
       #if JUCE_MAC
        container = nativeclip::createClippingView();
        setView (container);
       #elif ! JUCE_WINDOWS
        addAndMakeVisible (content);
       #endif
    }

    ~ClippedHost() override
    {
       #if JUCE_MAC || JUCE_WINDOWS
        content.removeFromDesktop();
       #endif
       #if JUCE_MAC
        setView (nullptr);
        nativeclip::release (container);
       #endif
    }

    // What is shown in the area (its children; it always fills the area).
    Component& getContent() { return content; }
    // Mouse wheel turns in the area outside the plugin (e.g. to scroll it).
    std::function<void (const MouseEvent&, const MouseWheelDetails&)> onWheel;

    void resized() override
    {
       #if ! JUCE_WINDOWS // Windows: the child window follows by itself (HWNDComponent)
        if (content.isOnDesktop() || content.getParentComponent() == this)
            content.setBounds (getLocalBounds());
       #endif
    }

    void parentHierarchyChanged() override { attachLater(); }
    void visibilityChanged() override      { attachLater(); }

private:
    struct Content : public Component
    {
        ClippedHost& owner;
        explicit Content (ClippedHost& o) : owner (o) {}
        void paint (Graphics& g) override { g.fillAll (ui::window); }
        void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
        {
            if (owner.onWheel)
                owner.onWheel (e, w);
        }
    };

    // The native child is made once the area is in the main window (not before: it would be a
    // window of its own for a moment).
    void attachLater()
    {
       #if JUCE_MAC || JUCE_WINDOWS
        if (content.isOnDesktop())
            return;
        MessageManager::callAsync ([safe = Component::SafePointer<ClippedHost> (this)]
        {
            if (safe != nullptr)
                safe->attach();
        });
       #endif
    }

    void attach()
    {
       #if JUCE_MAC || JUCE_WINDOWS
        if (content.isOnDesktop() || getPeer() == nullptr)
            return;
       #if JUCE_MAC
        if (! nativeclip::isInWindow (container))
            return;
        content.addToDesktop (0, container);
        content.setBounds (getLocalBounds());
       #else
        content.addToDesktop (0);
        if (auto* peer = content.getPeer())
            setHWND (peer->getNativeHandle());
        updateHWNDBounds();
       #endif
        content.setVisible (true);
       #endif
    }

    Content content { *this }; // destroyed before the base class lets go of its native view
   #if JUCE_MAC
    void* container = nullptr;
   #endif
};

// Tells when its visible area changes (scrolled or resized).
struct PluginViewport : public Viewport
{
    std::function<void()> onVisibleAreaChanged;
    void visibleAreaChanged (const Rectangle<int>&) override
    {
        if (onVisibleAreaChanged)
            onVisibleAreaChanged();
    }
};

class HostEngine : public AudioIODeviceCallback
{
public:
    void setPlugin (AudioPluginInstance* p) { plugin = p; }
    void setMuted (bool m) { muted = m; }
    void setInputMuted (bool m) { inputMuted = m; } // feedback protection: silence instead of the input
    static constexpr int maxChannels = 32;
    // Which device input channel feeds each plugin input channel (-1 = silent).
    // Speaker simulation off (or no plugin): the routed input is downmixed to stereo ("dry").
    void setSpeakerSimulation (bool on) { speakerSimulation = on; }
    void setDryChannels (int n) { dryChannels = jlimit (1, maxChannels, n); }
    HeadphoneEq& getHeadphoneEq() { return headphoneEq; }

    // Stereo downmix gains per plugin input channel, used while bypassed (set while stopped).
    void setDownmixGains (const std::vector<std::pair<float, float>>& gains)
    {
        for (int i = 0; i < maxChannels; ++i)
            downmix[(size_t) i] = i < (int) gains.size() ? gains[(size_t) i] : std::pair<float, float> { 0.0f, 0.0f };
    }

    float takeInputPeak (int ch) { return isPositiveAndBelow (ch, 12) ? inputPeaks[(size_t) ch].exchange (0.0f) : 0.0f; }

    // System volume follow: input gain undoes a volume the virtual device already applied to its
    // audio (the headphones' own volume does that job instead); output gain is the fallback when
    // the headphones have no volume control. Changes are ramped over one block.
    void setVolumeGains (float input, float output)
    {
        inputGain = input;
        outputGain = output;
    }

    void setInputSource (int pluginChannel, int deviceChannel)
    {
        if (isPositiveAndBelow (pluginChannel, maxChannels))
            inputMap[(size_t) pluginChannel] = deviceChannel;
    }

    // Extra device channels mixed in at -3 dB (-1 = none), when fewer channels are played than come in:
    // e.g. the 7.1 rear channels into the surround channels of 5.1.
    static constexpr int maxFolds = 3;
    void setFoldSources (int pluginChannel, std::array<int, maxFolds> deviceChannels)
    {
        if (isPositiveAndBelow (pluginChannel, maxChannels))
            for (size_t i = 0; i < maxFolds; ++i)
                foldMap[(size_t) pluginChannel * maxFolds + i] = deviceChannels[i];
    }
    // Turned down when everything is mixed into two channels, so the sum does not clip.
    void setFoldGain (float gain) { foldGain = gain; }

    void audioDeviceAboutToStart (AudioIODevice* device) override
    {
        headphoneEq.prepare (device->getCurrentSampleRate());
        sampleRate = device->getCurrentSampleRate();
        const int blockSize = device->getCurrentBufferSizeSamples();

        // Soft start after every device (re)start: short silence, then fade in.
        silenceSamples = (int) (0.15 * sampleRate);
        fadeSamples    = (int) (2.0 * sampleRate);  // 2 s fade-in
        fadePosition   = 0;

        const int deviceChannels = jmax (device->getActiveInputChannels().countNumberOfSetBits(),
                                         device->getActiveOutputChannels().countNumberOfSetBits());
        int channels = jmax (deviceChannels, 2, dryChannels.load());

        if (plugin != nullptr)
        {
            plugin->setRateAndBufferSizeDetails (sampleRate, blockSize);
            plugin->prepareToPlay (sampleRate, blockSize);
            plugin->reset();
            channels = jmax (channels, jmax (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()));
        }

        buffer.setSize (channels, jmax (blockSize, 4096));
        buffer.clear();
        midi.ensureSize (256);
    }

    // Watchdog support: the audio callback counts its calls; device errors are flagged.
    uint32 getCallbackCount() const   { return callbackCount.load(); }
    bool takeDeviceError()            { return deviceError.exchange (false); }
    void audioDeviceError (const String&) override { deviceError = true; }

    void audioDeviceStopped() override
    {
        if (plugin != nullptr)
            plugin->releaseResources();
    }

    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                           float* const* outputs, int numOutputs,
                                           int numSamples, const AudioIODeviceCallbackContext&) override
    {
        callbackCount.fetch_add (1);
        auto* p = plugin;
        if (muted || numSamples > buffer.getNumSamples())
        {
            clearOutputs (outputs, numOutputs, numSamples);
            return;
        }

        const bool usePlugin = p != nullptr && speakerSimulation;
        const int pluginIns  = p != nullptr ? p->getTotalNumInputChannels()  : dryChannels.load();
        const int pluginOuts = p != nullptr ? p->getTotalNumOutputChannels() : 2;
        const int channels   = jmin (buffer.getNumChannels(), jmax (pluginIns, pluginOuts));

        AudioBuffer<float> block (buffer.getArrayOfWritePointers(), channels, numSamples);

        for (int ch = 0; ch < channels; ++ch)
        {
            const int src = ch < maxChannels ? inputMap[(size_t) ch].load() : ch;

            if (isPositiveAndBelow (src, numInputs) && ch < pluginIns && inputs[src] != nullptr)
                FloatVectorOperations::copy (block.getWritePointer (ch), inputs[src], numSamples);
            else
                block.clear (ch, 0, numSamples);

            for (size_t i = 0; i < maxFolds && ch < jmin ((int) maxChannels, pluginIns); ++i)
                if (const int fold = foldMap[(size_t) ch * maxFolds + i]; isPositiveAndBelow (fold, numInputs) && inputs[fold] != nullptr)
                    FloatVectorOperations::addWithMultiply (block.getWritePointer (ch), inputs[fold], 0.7071f, numSamples);
            if (const float gain = foldGain; gain != 1.0f)
                block.applyGain (ch, 0, numSamples, gain);

            if (inputMuted)
                block.clear (ch, 0, numSamples);
        }

        // Undo the virtual device's own volume (see setVolumeGains).
        {
            const float target = inputGain.load();
            if (target != currentInputGain || target != 1.0f)
            {
                for (int ch = 0; ch < jmin (channels, pluginIns); ++ch)
                    block.applyGainRamp (ch, 0, numSamples, currentInputGain, target);
                currentInputGain = target;
            }
        }

        // Input meters: peak per routed plugin input channel.
        for (int ch = 0; ch < jmin (12, pluginIns, channels); ++ch)
        {
            const float peak = block.getMagnitude (ch, 0, numSamples);
            if (peak > inputPeaks[(size_t) ch].load())
                inputPeaks[(size_t) ch] = peak;
        }

        if (! usePlugin)
        {
            // Dry signal (speaker simulation off or no plugin): the routed input, downmixed to stereo.
            writeDownmix (block, jmin (channels, pluginIns), outputs, numOutputs, numSamples);
            headphoneEq.process (outputs, numOutputs, numSamples); // headphone correction works on its own too
            applyOutputGain (outputs, numOutputs, numSamples);
            applySoftStart (outputs, numOutputs, numSamples);
            return;
        }

        midi.clear();
        p->processBlock (block, midi);

        // Safety: never pass NaN/inf or extreme values to the headphones.
        for (int ch = 0; ch < jmin (channels, pluginOuts); ++ch)
        {
            auto* d = block.getWritePointer (ch);
            for (int i = 0; i < numSamples; ++i)
                d[i] = std::isfinite (d[i]) ? jlimit (-2.0f, 2.0f, d[i]) : 0.0f;
        }

        for (int ch = 0; ch < numOutputs; ++ch)
        {
            if (outputs[ch] == nullptr)
                continue;
            if (ch < pluginOuts && ch < channels)
                FloatVectorOperations::copy (outputs[ch], block.getReadPointer (ch), numSamples);
            else
                FloatVectorOperations::clear (outputs[ch], numSamples);
        }

        headphoneEq.process (outputs, numOutputs, numSamples);
        applyOutputGain (outputs, numOutputs, numSamples);
        applySoftStart (outputs, numOutputs, numSamples);
    }

private:
    void applyOutputGain (float* const* outputs, int numOutputs, int numSamples)
    {
        const float target = outputGain.load();
        if (target == currentOutputGain && target == 1.0f)
            return;
        const float step = (target - currentOutputGain) / (float) jmax (1, numSamples);
        for (int ch = 0; ch < numOutputs; ++ch)
        {
            if (outputs[ch] == nullptr)
                continue;
            float g = currentOutputGain;
            for (int i = 0; i < numSamples; ++i, g += step)
                outputs[ch][i] *= g;
        }
        currentOutputGain = target;
    }

    void writeDownmix (const AudioBuffer<float>& in, int numIn, float* const* outputs, int numOutputs, int numSamples)
    {
        clearOutputs (outputs, numOutputs, numSamples);
        for (int side = 0; side < jmin (2, numOutputs); ++side)
        {
            if (outputs[side] == nullptr)
                continue;
            for (int ch = 0; ch < numIn; ++ch)
            {
                const auto& g = downmix[(size_t) ch];
                const float gain = side == 0 ? g.first : g.second;
                if (std::abs (gain) > 0.0f)
                    FloatVectorOperations::addWithMultiply (outputs[side], in.getReadPointer (ch), gain, numSamples);
            }
            for (int i = 0; i < numSamples; ++i)
                outputs[side][i] = jlimit (-2.0f, 2.0f, outputs[side][i]);
        }
    }

    static void clearOutputs (float* const* outputs, int numOutputs, int numSamples)
    {
        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                FloatVectorOperations::clear (outputs[ch], numSamples);
    }

    void applySoftStart (float* const* outputs, int numOutputs, int numSamples)
    {
        const int end = silenceSamples + fadeSamples;
        if (fadePosition >= end)
            return;

        for (int i = 0; i < numSamples; ++i)
        {
            const int pos = fadePosition + i;
            const float gain = pos < silenceSamples ? 0.0f
                                                    : jmin (1.0f, (float) (pos - silenceSamples) / (float) fadeSamples);
            for (int ch = 0; ch < numOutputs; ++ch)
                if (outputs[ch] != nullptr)
                    outputs[ch][i] *= gain;
        }
        fadePosition += numSamples;
    }

    AudioPluginInstance* plugin = nullptr;
    std::atomic<bool> muted { false }, inputMuted { false }, speakerSimulation { true }, deviceError { false };
    std::atomic<int> dryChannels { 8 };
    std::array<std::atomic<float>, 12> inputPeaks {};
    HeadphoneEq headphoneEq;
    std::atomic<uint32> callbackCount { 0 };
    std::array<std::pair<float, float>, maxChannels> downmix {};
    struct InputMap
    {
        InputMap() { for (int i = 0; i < maxChannels; ++i) channels[(size_t) i] = i; }
        std::atomic<int>& operator[] (size_t i) { return channels[i]; }
        std::array<std::atomic<int>, maxChannels> channels;
    };
    InputMap inputMap;
    struct FoldMap
    {
        FoldMap() { for (auto& c : channels) c = -1; }
        std::atomic<int>& operator[] (size_t i) { return channels[i]; }
        std::array<std::atomic<int>, maxChannels * maxFolds> channels;
    } foldMap;
    std::atomic<float> foldGain { 1.0f };
    AudioBuffer<float> buffer;
    MidiBuffer midi;
    double sampleRate = 48000.0;
    int silenceSamples = 0, fadeSamples = 1, fadePosition = 0;
    std::atomic<float> inputGain { 1.0f }, outputGain { 1.0f };
    float currentInputGain = 1.0f, currentOutputGain = 1.0f;   // audio thread only
};

//==============================================================================
// Keeps a top-level window (including the system title bar and frame) inside the visible screen
// area: shrinks it if needed and moves it back on screen. The content scrolls instead.
void fitWindowToScreen (Component& window)
{
    if (! window.isOnDesktop())
        return;
    const auto& displays = Desktop::getInstance().getDisplays();
    const auto* display = displays.getDisplayForRect (window.getScreenBounds());
    auto usable = (display != nullptr ? display : displays.getPrimaryDisplay())->userArea;
    if (auto* peer = window.getPeer())
        if (const auto frame = peer->getFrameSizeIfPresent())
            usable = frame->subtractedFrom (usable);   // room for the native title bar and frame

    auto b = window.getBounds();
    b.setSize (jmin (b.getWidth(), usable.getWidth()), jmin (b.getHeight(), usable.getHeight()));
    b = b.constrainedWithin (usable);
    if (b != window.getBounds())
        window.setBounds (b);
}

//==============================================================================
// Global options (not part of a save state): kept in the app's cache file.
#if JUCE_WINDOWS
// "Start with Windows in tray": an entry in the user's autostart list that starts the app hidden.
const String runKey ("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\");

// The entry of version 2.x ("Head Tracking Host", pointing at the old program) is removed.
// Returns true if there was one, so the option stays on after updating.
inline bool removeOldAutostart()
{
    const auto oldKey = runKey + "Head Tracking Host";
    if (! WindowsRegistry::valueExists (oldKey))
        return false;
    WindowsRegistry::deleteValue (oldKey);
    return true;
}

inline void setStartWithWindows (bool on)
{
    removeOldAutostart();
    const String key (runKey + "Virtual Surround Host");
    if (on)
        WindowsRegistry::setValue (key, "\"" + File::getSpecialLocation (File::currentExecutableFile).getFullPathName() + "\" --tray");
    else
        WindowsRegistry::deleteValue (key);
}
#elif JUCE_MAC
// "Start at login in menu bar": a launch agent in ~/Library/LaunchAgents that opens the app at login,
// hidden in the menu bar.
// The launch agent of version 2.x ("Head Tracking Host", opening the old app) is removed.
// Returns true if there was one, so the option stays on after updating.
inline bool removeOldAutostart()
{
    const auto oldAgent = File::getSpecialLocation (File::userHomeDirectory)
                              .getChildFile ("Library/LaunchAgents/io.github.lumen-tools.head-tracking-host.plist");
    return oldAgent.existsAsFile() && oldAgent.deleteFile();
}

inline void setStartWithWindows (bool on)
{
    removeOldAutostart();
    const auto agent = File::getSpecialLocation (File::userHomeDirectory)
                           .getChildFile ("Library/LaunchAgents/io.github.lumen-tools.virtual-surround-host.plist");
    if (! on)
    {
        agent.deleteFile();
        return;
    }
    const auto escape = [] (const String& t)
    {
        return t.replace ("&", "&amp;").replace ("<", "&lt;").replace (">", "&gt;");
    };
    const auto app = File::getSpecialLocation (File::currentApplicationFile).getFullPathName();
    agent.getParentDirectory().createDirectory();
    agent.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                           "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                           "<plist version=\"1.0\">\n<dict>\n"
                           "    <key>Label</key>\n    <string>io.github.lumen-tools.virtual-surround-host</string>\n"
                           "    <key>ProgramArguments</key>\n    <array>\n"
                           "        <string>/usr/bin/open</string>\n        <string>-a</string>\n"
                           "        <string>" + escape (app) + "</string>\n"
                           "        <string>--args</string>\n        <string>--tray</string>\n"
                           "    </array>\n"
                           "    <key>RunAtLoad</key>\n    <true/>\n"
                           "</dict>\n</plist>\n");
}
#endif

#if JUCE_MAC
inline const String trayName ("menu bar");
#else
inline const String trayName ("tray");
#endif

class MainComponent : public Component,
                      private OSCReceiver::Listener<OSCReceiver::MessageLoopCallback>,
                      private ComponentListener,
                      private ChangeListener,
                      private AudioProcessorListener,
                      private Timer
{
public:
    // Starts with the settings of a save state (stateFile; none: standard settings). Loading
    // another save state replaces the whole component (see onLoadState), so everything - audio
    // device, plugin, every switch - comes from the save state.
    MainComponent (PropertiesFile& cacheFile, std::unique_ptr<PropertySet> state, const File& stateFile, bool appStart)
        : cache (cacheFile), currentStateFile (stateFile)
    {
        settings = state != nullptr ? std::move (state) : std::make_unique<PropertySet>();
        addDefaultFormatsToManager (formatManager);

        // The first 3.5.4 kept the volumes of the outputs in the save state.
        for (auto& key : StringArray (settings->getAllProperties().getAllKeys()))   // a copy: the loop removes some
            if (key.startsWith ("outputVolume "))
            {
                if (! cache.containsKey (key))
                    cache.setValue (key, settings->getValue (key));
                settings->removeValue (key);
            }

        // Startup crash guard: if the last two starts never finished, start without opening the
        // audio device and plugin of the save state. (One alone may just have been ended early.) The
        // count is written to disk right away and cleared once the app has been running for a few
        // seconds (and on a normal quit).
        const int unfinishedStarts = cache.getIntValue ("startupPending", 0);
        safeMode = appStart && unfinishedStarts >= 2;
        cache.setValue ("startupPending", unfinishedStarts + 1);
        cache.saveIfNeeded();
        setSize (minWidth, barHeight + 360);

        // Save state: name (or "No save state"), * while something is not saved.
        sidebar.addAndMakeVisible (stateBox);
        stateBox.setTooltip ("The save state in use. Choose another one to load it. "
                             "* = changes that are not saved yet.");
        stateBox.onChange = [this] { stateBoxChanged(); };
        sidebar.addAndMakeVisible (stateSaveButton);
        stateSaveButton.setTooltip ("Save all settings into the save state in use (or into a new one).");
        stateSaveButton.onClick = [this] { saveCurrentState(); };
        sidebar.addAndMakeVisible (stateMenuButton);
        stateMenuButton.onClick = [this] { showStateMenu(); };
        refreshStateList();

        sidebar.addAndMakeVisible (statusDot);
        sidebar.addAndMakeVisible (statusLabel);
        sidebar.addAndMakeVisible (detailLabel);
        sidebar.addChildComponent (statusDot2);
        sidebar.addChildComponent (statusLabel2);
        sidebar.addChildComponent (detailLabel2);
        sidebar.addChildComponent (waitingDot);
        sidebar.addChildComponent (waitingLabel);
        sidebar.addChildComponent (waitingDetail);
        for (auto* l : { &statusLabel, &statusLabel2, &waitingLabel })
        {
            l->setFont (ui::font (15.0f, 2));
            l->setMinimumHorizontalScale (0.8f);
            l->setColour (Label::textColourId, ui::label);
        }
        for (auto* l : { &detailLabel, &detailLabel2, &waitingDetail })
        {
            l->setFont (ui::font (13.0f));
            l->setMinimumHorizontalScale (0.85f);
            l->setColour (Label::textColourId, ui::secondary);
            l->setJustificationType (Justification::topLeft);
        }
        // The input and the output, each once it is set up right (see updateDeviceLines).
        for (auto* l : { &inputLine, &outputLine })
        {
            sidebar.addChildComponent (l);
            l->setFont (ui::font (15.0f, 2));      // like the status
            l->setMinimumHorizontalScale (0.7f);
            l->setColour (Label::textColourId, ui::label);
        }

        // Row 2: plugin, audio, port, input layout
        // (plugin label replaced by the card caption)
        sidebar.addAndMakeVisible (pluginBox);
        pluginBox.setTextWhenNothingSelected ("Choose a plugin...");
        pluginBox.onChange = [this] { pluginBoxChanged(); };
        sidebar.addAndMakeVisible (browseButton);
        browseButton.onClick = [this] { browseForPlugin(); };
        sidebar.addAndMakeVisible (audioButton);
        audioButton.onClick = [this] { showAudioSettings(); };
        sidebar.addAndMakeVisible (aboutButton);
        aboutButton.onClick = [this] { showAbout(); };

        // Global options (the same for every save state)
        sidebar.addAndMakeVisible (trayButton);
        trayButton.getProperties().set ("switch", true);
        trayButton.setToggleState (cache.getBoolValue ("minimizeToTray", false), dontSendNotification);
       #if JUCE_MAC
        trayButton.setTooltip ("On: Virtual Surround Host has an icon in the menu bar, and the window's close button "
                               "hides the app there (it keeps running, without a Dock icon). Use \"Exit\" to quit.");
       #else
        trayButton.setTooltip ("On: the window's close button hides the app in the system tray (it keeps running). "
                               "Use \"Exit\" to quit.");
       #endif
        trayButton.onClick = [this]
        {
            cache.setValue ("minimizeToTray", trayButton.getToggleState());
            cache.saveIfNeeded();
            if (onTraySettingChanged != nullptr)
                onTraySettingChanged();
        };
       #if JUCE_WINDOWS || JUCE_MAC
        sidebar.addAndMakeVisible (autostartButton);
        autostartButton.getProperties().set ("switch", true);
        autostartButton.setToggleState (cache.getBoolValue ("startWithWindows", false), dontSendNotification);
        #if JUCE_MAC
        autostartButton.setTooltip ("Start Virtual Surround Host when you log in, hidden in the menu bar.");
        #else
        autostartButton.setTooltip ("Start Virtual Surround Host with Windows, hidden in the system tray.");
        #endif
        autostartButton.onClick = [this]
        {
            cache.setValue ("startWithWindows", autostartButton.getToggleState());
            cache.saveIfNeeded();
            setStartWithWindows (autostartButton.getToggleState());
        };
       #endif
        // Rarely needed settings, folded away (remembered for every save state).
        sidebar.addAndMakeVisible (moreButton);
        moreButton.getProperties().set ("link", "more");
        moreButton.setToggleState (cache.getBoolValue ("showMoreSettings", false), dontSendNotification);
        moreButton.onClick = [this]
        {
            moreButton.setToggleState (! moreButton.getToggleState(), dontSendNotification);
            cache.setValue ("showMoreSettings", moreButton.getToggleState());
            resized();
        };
        for (auto* b : { &browseButton, &channelsButton, &aboutButton })
            b->getProperties().set ("link", "left");
        for (auto* b : { &autoEqSearchButton, &exitButton, &audioButton })
            b->getProperties().set ("link", "right");
        sidebar.addAndMakeVisible (exitButton);
        exitButton.setTooltip ("Quit Virtual Surround Host.");
        exitButton.onClick = [] { JUCEApplication::getInstance()->systemRequestedQuit(); };

        // (portLabel drawn by the sidebar)
        sidebar.addAndMakeVisible (portEditor);
        portEditor.setInputRestrictions (5, "0123456789");
        portEditor.setJustification (Justification::centred);
        portEditor.setText (String (settings->getIntValue ("oscPort", defaultOscPort)));
        portEditor.onReturnKey = portEditor.onFocusLost = [this] { applyPort(); };

        // (layoutLabel drawn by the sidebar)
        sidebar.addAndMakeVisible (layoutBox);
        // There is one format: the one the cable is set up for in the system (see chooseFormat).
        layoutBox.setTooltip ("The speaker setup of your cable. Choosing another one changes it in the system as well.");
        for (int i = 0; i < 3; ++i)
            layoutBox.addItem (formatNames[i], i + 1);
        layoutBox.setSelectedId (3 - activeInputLayout(), dontSendNotification);
        layoutBox.onChange = [this]
        {
            if (const int id = layoutBox.getSelectedId(); id > 0)
                chooseFormat (id);
        };

        sidebar.addAndMakeVisible (speakerSimButton);
        speakerSimButton.getProperties().set ("switch", true);
        speakerSimButton.setTooltip ("Off: hear the input without the plugin (surround is downmixed to stereo) - e.g. for A/B comparisons.");
        speakerSimButton.setToggleState (settings->getBoolValue ("speakerSim", true), dontSendNotification);
        engine.setSpeakerSimulation (speakerSimButton.getToggleState());
        speakerSimButton.onClick = [this]
        {
            engine.setSpeakerSimulation (speakerSimButton.getToggleState());
            settings->setValue ("speakerSim", speakerSimButton.getToggleState());
            resized();
        };

        sidebar.addAndMakeVisible (channelsButton);
        channelsButton.onClick = [this] { showChannelRouting(); };
        channelsButton.setTooltip ("Choose which audio input feeds each plugin channel.");
        loadInputMap();

        // Headphone correction (one AutoEq profile per save state; works with or without speaker simulation)
        sidebar.addAndMakeVisible (autoEqButton);
        autoEqButton.getProperties().set ("switch", true);
        autoEqButton.setTooltip ("AutoEq headphone correction - works with or without speaker simulation.");
        autoEqButton.setToggleState (settings->getBoolValue ("autoeqEnabled", false), dontSendNotification);
        autoEqButton.onClick = [this] { settings->setValue ("autoeqEnabled", autoEqButton.getToggleState()); applyAutoEq(); };
        sidebar.addAndMakeVisible (autoEqNameLabel);
        autoEqNameLabel.setColour (Label::textColourId, ui::label);
        autoEqNameLabel.setMinimumHorizontalScale (0.7f);
        sidebar.addAndMakeVisible (autoEqSearchButton);
        autoEqSearchButton.onClick = [this] { showHeadphoneWindow(); };
        autoEqSearchButton.setTooltip ("Headphone correction: curve, database search and file import.");
        applyAutoEq();
        updateDownmix(); // dry path is ready even before a plugin is loaded

        // Volume keys: they change the virtual device the system plays into; this lets them turn
        // the headphones up and down instead (global, the same for every plugin).
        sidebar.addAndMakeVisible (volumeFollowButton);
        volumeFollowButton.getProperties().set ("switch", true);
        volumeFollowButton.setToggleState (settings->getBoolValue ("volumeKeysFollow", true), dontSendNotification);
        volumeFollowButton.setTooltip ("The system volume (keys, slider) changes "
                                       "the virtual device you play into. With this on, Virtual Surround Host passes it on to "
                                       "the output device (your headphones), so you don't have to change the headphones' "
                                       "volume in the sound settings. Every output keeps its own volume: when you choose another one, "
                                       "the system volume takes over the volume of that output, so nothing gets loud.");
        volumeFollowButton.onClick = [this]
        {
            const bool on = volumeFollowButton.getToggleState();
            const auto apply = [this, on]
            {
                volumeFollowButton.setToggleState (on, dontSendNotification);
                settings->setValue ("volumeKeysFollow", on);
                updateVolumeDevices();
            };
            if (on || ! vsh::DirectAudioType::isAsioName (volumeTarget))
                return apply();
            // An ASIO output has no volume of its own: without VSH's it plays at full level at once.
            const Component::SafePointer<MainComponent> safe (this);    // (outside: MSVC does not take "this" in there)
            volumeFollowButton.setToggleState (true, dontSendNotification);
            AlertWindow::showAsync (MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::WarningIcon, "This gets loud",
                                        "Without this switch, " + volumeTarget + " plays at full volume. Turn your interface or headphones down first.",
                                        "Play at full volume", "Cancel", this),
                                    [safe, apply] (int result) { if (safe != nullptr && result == 1) apply(); });
        };
        volumeTimer.callback = [this] { followSystemVolume(); };
        clickTimer.callback = [this] { trackPluginInteraction(); };
        clickTimer.startTimerHz (60);
        volumeTimer.startTimerHz (10);

        sidebar.addAndMakeVisible (trackingButton);
        trackingButton.getProperties().set ("switch", true);
        trackingButton.setTooltip ("Off: stops listening for head tracking, frees the port and sets Yaw/Pitch/Roll to 0 degrees.");
        trackingButton.setToggleState (settings->getBoolValue ("headTracking", false), dontSendNotification);
        trackingButton.onClick = [this] { setHeadTracking (trackingButton.getToggleState()); resized(); };

        // Row 3: which plugin parameter is yaw / pitch / roll
        for (size_t i = 0; i < 3; ++i)
        {
            axisLabels[i].setText (String (axisNames[i]) + ":", dontSendNotification);
            axisLabels[i].setJustificationType (Justification::centredRight);
            // (axisLabels[i] drawn by the sidebar)

            axisBoxes[i].setTextWhenNothingSelected ("- none -");
            axisBoxes[i].onChange = [this, i] { axisBoxChanged (i); };
            sidebar.addAndMakeVisible (axisBoxes[i]);

            invertButtons[i].setButtonText ("Invert");
            invertButtons[i].onClick = [this, i] { settings->setValue (pluginKey (String ("invert") + axisNames[i]),
                                                                       invertButtons[i].getToggleState()); };
            sidebar.addAndMakeVisible (invertButtons[i]);
        }

        // Plugin area: scrolls when the window is smaller than the plugin, centres it otherwise.
        // The viewport only scrolls an empty stand-in of the plugin's size and draws the
        // scrollbars; the plugin itself is shown in pluginClip, over the viewport's visible area.
        addAndMakeVisible (viewport);
        viewport.setScrollBarsShown (true, true, true, true);
        viewport.setViewedComponent (&scrollSpace, false);
        viewport.onVisibleAreaChanged = [this] { placePluginClip(); };
        addAndMakeVisible (pluginClip);
        pluginClip.getContent().addAndMakeVisible (pluginHolder);
        pluginClip.onWheel = [this] (const MouseEvent& e, const MouseWheelDetails& w)
        {
            viewport.mouseWheelMove (e.getEventRelativeTo (&viewport), w);
        };

        // Sidebar (System Settings style), scrollable on small screens.
        addAndMakeVisible (sidebarViewport);
        sidebarViewport.setViewedComponent (&sidebar, false);
        sidebarViewport.setScrollBarsShown (true, false);
        sidebar.onPaint = [this] (Graphics& g) { paintSidebar (g); };

        sidebar.addAndMakeVisible (zoomBox);
        for (int z : { 75, 100, 125, 150 })
            zoomBox.addItem (String (z) + " %", z);
        zoomBox.setSelectedId (100, dontSendNotification);
        zoomBox.setTooltip ("Plugin zoom - works with plugins that support scaling.");
        zoomBox.onChange = [this] { applyZoom(); };

        sidebar.addAndMakeVisible (reconnectButton);
        reconnectButton.getProperties().set ("switch", true);
        // On for new profiles (standard settings); save states from before keep what they had.
        if (! settings->containsKey ("autoReconnect"))
            settings->setValue ("autoReconnect", currentStateFile == File());
        reconnectButton.setToggleState (settings->getBoolValue ("autoReconnect", false), dontSendNotification);
        reconnectButton.setTooltip ("If the audio device stops unexpectedly (after it was running), try to reopen it "
                                    "every few seconds. Turn it off when you use FlexASIO: FlexASIO cannot be opened "
                                    "while nothing plays, so every attempt would pause the program briefly.");
        reconnectButton.onClick = [this]
        {
            settings->setValue ("autoReconnect", reconnectButton.getToggleState());
            recovering = false;
            restartAttempts = 0;
        };

       #if JUCE_WINDOWS
        sidebar.addAndMakeVisible (startSoundButton);
        startSoundButton.getProperties().set ("switch", true);
        startSoundButton.setToggleState (settings->getBoolValue ("flexAsioStartSound", false), dontSendNotification);
        startSoundButton.setTooltip ("FlexASIO only starts when its input "
                                     "already receives audio. With this on, a short, very quiet noise is played into "
                                     "FlexASIO's input (e.g. VB-Audio Hi-Fi Cable) whenever FlexASIO is opened - at "
                                     "program start or when choosing it in Audio settings - so nothing has to be "
                                     "playing beforehand.");
        deviceManager.flexAsioStart->enabled = startSoundButton.getToggleState();
        startSoundButton.onClick = [this]
        {
            settings->setValue ("flexAsioStartSound", startSoundButton.getToggleState());
            deviceManager.flexAsioStart->enabled = startSoundButton.getToggleState();
        };
       #endif

        sidebar.addAndMakeVisible (indicatorButton);
        indicatorButton.getProperties().set ("switch", true);
        indicatorButton.setToggleState (settings->getBoolValue ("headIndicator", false), dontSendNotification);
        indicatorButton.onClick = [this]
        {
            settings->setValue ("headIndicator", indicatorButton.getToggleState());
            resized();
        };
        sidebar.addChildComponent (headIndicator);
        headIndicator.setVisible (indicatorButton.getToggleState());
        headIndicator.getAngles = [this] { return lastAngles; };

        sidebar.addAndMakeVisible (meters);
        // With the built-in Headphone Surround after its gain.
        meters.takePeak = [this] (int ch)
        {
            auto* surround = dynamic_cast<builtin::Surround*> (plugin.get());
            return engine.takeInputPeak (ch) * (surround != nullptr && speakerSimButton.getToggleState() ? surround->getGain() : 1.0f);
        };

        deviceManager.addChangeListener (this);
        deviceManager.addAudioCallback (&engine);
       #if JUCE_MAC
        // Ask for audio input access once, then open the devices (avoids repeated dialogs).
        requestMicrophoneAccess ([safe = Component::SafePointer<MainComponent> (this)] (bool granted)
                                 {
                                     if (safe != nullptr)
                                         safe->initialiseAudio (granted);
                                 });
       #else
        initialiseAudio (true);
       #endif

        receiver.addListener (this);
        applyPort();

        loadPluginCache();
        refreshPluginList();
        const auto lastPath = settings->getValue ("pluginPath");
        if (safeMode)
            pluginBox.setSelectedId (0, dontSendNotification); // choosing it again loads it
        else if (lastPath == builtin::path || ! settings->containsKey ("pluginPath"))
            loadBuiltin(); // the built-in Headphone Surround: also when nothing else is set as default
        else if (File::isAbsolutePath (lastPath) && File (lastPath).exists())
            loadPlugin (File (lastPath), settings->getValue ("pluginName"));
        else if (lastPath.isNotEmpty())
            lastError = "Plugin not found: " + lastPath;
        // Plugins are scanned once (first start) and afterwards only on "Rescan plugins", so
        // no plugin is opened in the background on a normal start.
        if (! safeMode && ! cache.getBoolValue ("pluginsScanned", false))
            startPluginScan (false);

        // From here on, every change counts as "not saved yet".
        markStateSaved();
        updateStateDisplay();
        startTimerHz (2);
    }

    // Set by the window: replaces this component by one with these settings (see the constructor).
    std::function<void (std::unique_ptr<PropertySet>, const File&)> onLoadState;
    // Set by the window: "Minimize to menu bar / tray" was switched.
    std::function<void()> onTraySettingChanged;

    // Opens the last audio device (e.g. ASIO / FlexASIO or CoreAudio / aggregate device).
    void initialiseAudio (bool inputAllowed)
    {
        microphoneDenied = ! inputAllowed;
        // In safe mode the saved device is not opened (the system default is used instead).
        std::unique_ptr<XmlElement> savedAudio (safeMode ? nullptr : settings->getXmlValue ("audioDevice"));
        // With a saved device, never switch to another one: if it is not connected, wait for it
        // (see changeListenerCallback). Without one (standard settings), use the system's devices.
        setWantedFormat (savedAudio.get());
        const auto audioError = deviceManager.initialise (inputAllowed ? 16 : 0, 16, savedAudio.get(), savedAudio == nullptr);
        updateWaitingForDevice();
        if (audioError.isNotEmpty() && waitingForDevice.isEmpty())
            lastError = "Audio device: " + audioError;
        audioInitialised = true;
        startupTime = Time::getMillisecondCounter();
        audioStartTime = lastCallbackTime = Time::getMillisecondCounter();
        lastCallbackCount = engine.getCallbackCount();
        audioBaseline = audioStateText(); // the device as the save state opened it counts as saved
        checkFeedback();
    }

    ~MainComponent() override
    {
        storeVolume();
        // Windows opened from here (audio settings, channels, headphone correction ...) refer to
        // this component: close them, e.g. when another save state replaces it.
        for (auto& d : dialogs)
            if (d != nullptr)
                delete d.getComponent();
        volumeTimer.stopTimer();
        clickTimer.stopTimer();
        pluginScan.reset(); // stops the scan (and ends a running scan process)
        cache.setValue ("startupPending", 0);
        cache.saveIfNeeded();
        deviceManager.removeChangeListener (this);
        receiver.removeListener (this);
        receiver.disconnect();
        unloadPlugin();
        deviceManager.removeAudioCallback (&engine);
    }

    //==============================================================================
    // Save states. Nothing is saved automatically; "Save" writes everything into the save state.

    // Puts the audio device and the plugin's state into the settings.
    void captureState()
    {
        // Only store the audio device once it has been opened (on the Mac that waits for the
        // microphone permission), and not the fallback device of a safe start.
        if (audioInitialised && (! safeMode || audioSettingsOpened))
            if (auto xml = deviceManager.createStateXml())
                settings->setValue ("audioDevice", xml.get());
        if (plugin != nullptr)
        {
            MemoryBlock state;
            plugin->getStateInformation (state);
            settings->setValue (pluginKey ("state"), state.toBase64Encoding());
        }
    }

    // The settings as they act, for the "unsaved changes" mark: every switch and choice with its
    // current value - also where the save state has no entry (it then uses the standard value).
    // Comparing only the stored entries, a switch turned on and off again had added its entry and
    // looked like a change although nothing was different.
    StringPairArray effectiveSettings()
    {
        PropertySet s;
        s.addAllPropertiesFrom (*settings);
        s.setValue ("formatChoice", settings->getIntValue ("formatChoice", 0));
        s.setValue ("layout", jlimit (0, 3, settings->getIntValue ("layout", 0)));
        s.setValue ("speakerSim", speakerSimButton.getToggleState());
        s.setValue ("autoeqEnabled", autoEqButton.getToggleState());
        s.setValue ("volumeKeysFollow", volumeFollowButton.getToggleState());
        s.setValue ("autoReconnect", reconnectButton.getToggleState());
       #if JUCE_WINDOWS
        s.setValue ("flexAsioStartSound", startSoundButton.getToggleState());
       #endif
        s.removeValue ("mixRearInto51"); // an option until 3.3, now always on
        s.setValue ("headIndicator", indicatorButton.getToggleState());
        s.setValue ("headTracking", trackingButton.getToggleState());
        s.setValue ("oscPort", settings->getIntValue ("oscPort", defaultOscPort));
        {
            auto map = inputMap; // as applyInputMap stores it: without trailing 1:1 entries
            while (! map.empty() && map.back() == (int) map.size() - 1)
                map.pop_back();
            StringArray tokens;
            for (auto v : map)
                tokens.add (String (v));
            s.setValue ("inputMap", tokens.joinIntoString (","));
            s.removeValue ("swapSurrounds");
        }
        if (plugin != nullptr)
        {
            s.setValue (pluginKey ("zoom"), zoomBox.getSelectedId() > 0 ? zoomBox.getSelectedId() : 100);
            const auto& all = plugin->getParameters();
            for (size_t i = 0; i < axisBoxes.size(); ++i)
            {
                s.setValue (pluginKey (String ("invert") + axisNames[i]), invertButtons[i].getToggleState());
                const int id = axisBoxes[i].getSelectedId();
                const int index = id == noneId ? -1 : id - 1;
                s.setValue (pluginKey (String ("param") + axisNames[i]),
                            isPositiveAndBelow (index, all.size()) ? all[index]->getName (64) : String ("<none>"));
            }
        }
        return s.getAllProperties();
    }

    // The plugin's own state as it is now (compared with the one at the last save/load).
    MemoryBlock pluginStateNow()
    {
        MemoryBlock state;
        if (plugin != nullptr)
            plugin->getStateInformation (state);
        return state;
    }

    String audioStateText()
    {
        if (! audioInitialised || (safeMode && ! audioSettingsOpened))
            return {};
        auto xml = deviceManager.createStateXml();
        if (xml == nullptr)
            return {};
        // What the setup means, not how JUCE happened to write it (e.g. after a device restart it
        // may add the channel lists or write the rate differently): driver, devices, rate, buffer
        // size and the chosen channels.
        auto channels = [&xml] (const char* name)
        {
            BigInteger bits;
            if (xml->hasAttribute (name))
                bits.parseString (xml->getStringAttribute (name), 2);
            return bits.isZero() ? String ("all") : bits.toString (2);
        };
        return xml->getStringAttribute ("deviceType") + "|" + xml->getStringAttribute ("audioOutputDeviceName") + "|"
             + xml->getStringAttribute ("audioInputDeviceName") + "|"
             + String (roundToInt (xml->getDoubleAttribute ("audioDeviceRate"))) + "|"
             + String (xml->getIntAttribute ("audioDeviceBufferSize")) + "|"
             + channels ("audioDeviceInChans") + "|" + channels ("audioDeviceOutChans");
    }

    void markStateSaved()
    {
        savedSettings = effectiveSettings();
        audioBaseline = audioStateText();
        pluginTouched = false;
        pluginBaseline = pluginStateNow();
        pluginBaselineSettled = false;
    }

    bool hasUnsavedChanges()
    {
        // Plugins report changes they make themselves, too (e.g. when processing starts again
        // after Speaker simulation was off, or the audio device was reopened). So a report only
        // counts if the plugin's state really differs from the saved one - checked once per report.
        // The built-in plugin only changes when the user chooses something in it: its state is simply compared,
        // whenever that was (the rules for other plugins below missed some of the room changes).
        if (dynamic_cast<builtin::Surround*> (plugin.get()) != nullptr)
            pluginTouched = savedSettings["pluginPath"] == builtin::path && pluginStateNow() != pluginBaseline;
        else if (pluginTouched && plugin != nullptr)
        {
            if (const auto events = pluginEvents.load(); events != checkedPluginEvents)
            {
                checkedPluginEvents = events;
                pluginDiffers = pluginStateNow() != pluginBaseline;
            }
            if (! pluginDiffers)
                pluginTouched = false;
        }
        return ! unsavedChanges().isEmpty();
    }

    // What differs from the last save/load, by name (shown as tooltip of the save state box).
    StringArray unsavedChanges()
    {
        StringArray changed;
        if (pluginTouched)
            changed.add ("plugin settings");
        const auto now = effectiveSettings();
        StringArray keys (now.getAllKeys());
        keys.mergeArray (savedSettings.getAllKeys());
        for (auto& key : keys)
            if (now.getValue (key, "\x01") != savedSettings.getValue (key, "\x01"))
                changed.addIfNotAlreadyThere (settingLabel (key));
        if (audioStateText() != audioBaseline)
            changed.add ("audio device");
        return changed;
    }

    static String settingLabel (const String& key)
    {
        static const std::map<String, String> labels {
            { "formatChoice", "Format" }, { "layout", "Input" }, { "inputMap", "Channels" }, { "speakerSim", "Speaker simulation" },
            { "autoeqEnabled", "Headphone correction" }, { "eq.name", "Headphone correction" },
            { "eq.text", "Headphone correction" }, { "volumeKeysFollow", "Volume keys control output" },
            { "headTracking", "Head tracking" }, { "oscPort", "OSC port" }, { "headIndicator", "Head indicator" },
            { "autoReconnect", "Auto-reconnect audio device" }, { "flexAsioStartSound", "FlexASIO start sound" },
            { "pluginPath", "plugin" }, { "pluginName", "plugin" },
            { "audioDevice", "audio device" } };
        if (auto it = labels.find (key); it != labels.end())
            return it->second;
        if (key.startsWith ("plugin.param") || key.startsWith ("plugin.invert"))
            return "Yaw / Pitch / Roll";
        if (key == "plugin.zoom")
            return "Plugin zoom";
        return key;
    }

    String stateName() const
    {
        return currentStateFile != File() ? currentStateFile.getFileNameWithoutExtension() : String();
    }

    void updateStateDisplay()
    {
        const bool dirty = hasUnsavedChanges();
        const auto name = stateName();
        const String tip ("The save state in use. Choose another one to load it. * = changes that are not saved yet.");
        const auto newTip = dirty ? tip + "\nNot saved yet: " + unsavedChanges().joinIntoString (", ") : tip;
        if (stateBox.getTooltip() != newTip)
            stateBox.setTooltip (newTip);
        const auto text = (name.isNotEmpty() ? name : String ("No save state")) + (dirty ? " *" : "");
        if (stateBox.getText() != text)
            stateBox.setText (text, dontSendNotification);
        stateBox.setColour (ComboBox::textColourId, name.isNotEmpty() ? ui::label : ui::secondary);
        if (auto* window = dynamic_cast<DocumentWindow*> (getTopLevelComponent()))
        {
            const auto title = String ("Virtual Surround Host - ") + (name.isNotEmpty() ? name : String ("No save state"))
                             + (dirty ? " *" : "");
            if (window->getName() != title)
                window->setName (title);
        }
    }

    void refreshStateList()
    {
        stateList = states::list();
        stateBox.clear (dontSendNotification);
        for (int i = 0; i < (int) stateList.size(); ++i)
            stateBox.addItem (stateList[(size_t) i].name + (stateList[(size_t) i].isDefault ? "  (default)" : ""), i + 1);
        if (stateList.empty())
            stateBox.addItem ("(no save states yet - click Save)", noStatesId);
        stateBox.setItemEnabled (noStatesId, false);
        stateBox.setText ({}, dontSendNotification); // forces updateStateDisplay to set the text
        updateStateDisplay();
    }

    // After a safe start, plugin and devices are missing on purpose: only "Save" itself saves that.
    bool asksToSave()   { return ! safeMode && hasUnsavedChanges(); }

    // Asks what to do with unsaved changes, then calls next (unless the user cancels).
    void confirmUnsaved (const String& action, std::function<void()> next)
    {
        if (! asksToSave())
            return next();
        const auto name = stateName();
        const auto message = name.isNotEmpty() ? "The save state \"" + name + "\" has changes that are not saved."
                                               : String ("The current settings are not saved in a save state.");
        AlertWindow::showAsync (MessageBoxOptions::makeOptionsYesNoCancel (MessageBoxIconType::QuestionIcon,
                                                                           "Save changes before " + action + "?", message,
                                                                           "Save", "Don't save", "Cancel", this),
                                [safe = Component::SafePointer<MainComponent> (this), next] (int result)
                                {
                                    if (safe == nullptr || result == 0)
                                        return;
                                    if (result == 1)
                                        safe->saveCurrentState (next);
                                    else
                                        next();
                                });
    }

    // Writes everything into the save state in use (none yet: asks for a name first).
    void saveCurrentState (std::function<void()> then = {})
    {
        if (currentStateFile == File())
            return saveAsNewState (then);
        if (writeState (currentStateFile, states::isDefault (currentStateFile)) && then)
            then();
    }

    bool writeState (const File& file, bool isDefault)
    {
        captureState();
        if (! states::write (file, *settings, isDefault))
        {
            AlertWindow::showAsync (MessageBoxOptions::makeOptionsOk (MessageBoxIconType::WarningIcon, "Could not save",
                                                                      "Could not write " + file.getFullPathName(), "OK", this),
                                    nullptr);
            return false;
        }
        currentStateFile = file;
        markStateSaved();
        refreshStateList();
        return true;
    }

    // Asks for a save state name.
    void askStateName (const String& title, const String& suggestion, std::function<void (const String&)> done)
    {
        auto* w = new AlertWindow (title, "Name of the save state, e.g. \"Bose with head tracking\":",
                                   MessageBoxIconType::NoIcon, this);
        w->addTextEditor ("name", suggestion);
        w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([w, done] (int result)
        {
            const auto name = File::createLegalFileName (w->getTextEditorContents ("name").trim());
            if (result == 1 && name.isNotEmpty())
                done (name);
        }), true);
    }

    void saveAsNewState (std::function<void()> then = {})
    {
        askStateName ("Save as new save state", stateName().isNotEmpty() ? stateName() + " copy" : String ("Default"),
                      [safe = Component::SafePointer<MainComponent> (this), then] (const String& name)
                      {
                          if (safe == nullptr)
                              return;
                          const auto file = states::fileFor (name);
                          auto write = [safe, file, then]
                          {
                              if (safe == nullptr)
                                  return;
                              // The first save state becomes the default, so the next start uses it.
                              const bool makeDefault = states::isDefault (file) || states::defaultFile() == File();
                              if (safe->writeState (file, makeDefault) && then)
                                  then();
                          };
                          if (! file.existsAsFile())
                              return write();
                          AlertWindow::showAsync (MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::QuestionIcon,
                                                      "Replace \"" + name + "\"?", "A save state with this name already exists.",
                                                      "Replace", "Cancel", safe.getComponent()),
                                                  [write] (int r) { if (r == 1) write(); });
                      });
    }

    void loadState (const File& file)
    {
        confirmUnsaved ("loading another save state", [safe = Component::SafePointer<MainComponent> (this), file]
        {
            if (safe == nullptr || safe->onLoadState == nullptr)
                return;
            if (file == File())
                return safe->onLoadState (std::make_unique<PropertySet>(), {}); // standard settings
            if (auto state = states::read (file))
                return safe->onLoadState (std::move (state), file);
            AlertWindow::showAsync (MessageBoxOptions::makeOptionsOk (MessageBoxIconType::WarningIcon, "Could not load",
                                                                      file.getFullPathName() + " is not a save state.", "OK",
                                                                      safe.getComponent()),
                                    nullptr);
            safe->refreshStateList();
        });
    }

    void stateBoxChanged()
    {
        const int index = stateBox.getSelectedId() - 1;
        if (! isPositiveAndBelow (index, (int) stateList.size()))
            return;
        const auto file = stateList[(size_t) index].file;
        stateBox.setText ({}, dontSendNotification);
        updateStateDisplay(); // shows the current one until the other one is loaded
        // After a safe start, choosing the same save state loads it normally (device and plugin).
        if (file != currentStateFile || hasUnsavedChanges() || safeMode)
            loadState (file);
    }

    void showStateMenu()
    {
        const bool hasFile = currentStateFile.existsAsFile();
        const bool isDefault = hasFile && states::isDefault (currentStateFile);
        PopupMenu menu;
        menu.addItem (1, "Save as new...");
        menu.addItem (2, "Rename...", hasFile);
        menu.addItem (3, isDefault ? "Default at start: yes (click to remove)" : "Use as default at start", hasFile);
        menu.addItem (4, "Delete...", hasFile);
        menu.addSeparator();
        menu.addItem (5, "Reload (discard changes)", hasFile);
        menu.addItem (6, "New with standard settings");
        menu.addSeparator();
        menu.addItem (7, "Open save state folder (for backups)");
        menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&stateMenuButton),
                            [safe = Component::SafePointer<MainComponent> (this), isDefault] (int result)
                            {
                                if (safe == nullptr)
                                    return;
                                auto& self = *safe;
                                switch (result)
                                {
                                    case 1: self.saveAsNewState(); break;
                                    case 2: self.renameState(); break;
                                    case 3: states::setDefault (isDefault ? File() : self.currentStateFile); self.refreshStateList(); break;
                                    case 4: self.deleteState(); break;
                                    case 5: if (self.onLoadState != nullptr)
                                                if (auto s = states::read (self.currentStateFile))
                                                    self.onLoadState (std::move (s), self.currentStateFile);
                                            break;
                                    case 6: self.loadState ({}); break;
                                    case 7: states::folder().createDirectory(); states::folder().startAsProcess(); break;
                                    default: break;
                                }
                            });
    }

    void renameState()
    {
        askStateName ("Rename save state", stateName(), [safe = Component::SafePointer<MainComponent> (this)] (const String& name)
        {
            if (safe == nullptr)
                return;
            const auto target = states::fileFor (name);
            if (target == safe->currentStateFile)
                return;
            if (target.existsAsFile())
            {
                AlertWindow::showAsync (MessageBoxOptions::makeOptionsOk (MessageBoxIconType::WarningIcon, "Name in use",
                                                                          "A save state named \"" + name + "\" already exists.",
                                                                          "OK", safe.getComponent()),
                                        nullptr);
                return;
            }
            if (safe->currentStateFile.moveFileTo (target))
                safe->currentStateFile = target;
            safe->refreshStateList();
        });
    }

    void deleteState()
    {
        const auto file = currentStateFile;
        AlertWindow::showAsync (MessageBoxOptions::makeOptionsOkCancel (MessageBoxIconType::WarningIcon,
                                    "Delete \"" + stateName() + "\"?",
                                    "The file is moved to the trash. The current settings stay as they are, but are no "
                                    "longer saved in a save state.",
                                    "Delete", "Cancel", this),
                                [safe = Component::SafePointer<MainComponent> (this), file] (int r)
                                {
                                    if (safe == nullptr || r != 1)
                                        return;
                                    if (! file.moveToTrash())
                                        file.deleteFile();
                                    safe->currentStateFile = File();
                                    safe->refreshStateList();
                                });
    }

    // Quitting: asks about unsaved changes first.
    void requestQuit (std::function<void()> quit) { confirmUnsaved ("quitting", std::move (quit)); }

    // Changes made in the plugin itself (not the head tracking axes) count as unsaved changes.
    void audioProcessorParameterChanged (AudioProcessor*, int index, float) override
    {
        for (auto& a : params)
            if (a.param != nullptr && a.param->getParameterIndex() == index)
                return;
        if (Time::getMillisecondCounter() - pluginLoadedTime > 2000 && userWorksInPlugin())
        {
            pluginTouched = true;
            ++pluginEvents;
        }
    }

    // Plugin changes only count when they come from you working in the plugin: while you move one
    // of its controls (the plugin marks that as a "gesture"), or shortly after a click into one of
    // its windows (also its own dialogs, e.g. a file chooser). Plugins also report changes they
    // make by themselves - e.g. X-MCFX reloads its filters after the audio device restarted - and
    // those are not edits, no matter where the mouse pointer rests.
    bool userWorksInPlugin()
    {
        if (MessageManager::getInstance()->isThisTheMessageThread())
            trackPluginInteraction(); // a click may be reported before the regular check saw it
        const auto now = Time::getMillisecondCounter();
        return pluginGestures.load() > 0 || now - lastPluginGestureEnd.load() < 1500
            || now - lastPluginClick.load() < 10000;
    }

    // The mouse pointer is over a window of the plugin: its editor or a window of this app that
    // is not one of the app's own (e.g. a dialog the plugin opened).
    bool pointerInPlugin() const
    {
        if (editor == nullptr || ! MessageManager::getInstance()->isThisTheMessageThread())
            return false;
        const auto mouse = Desktop::getMousePosition();
        if (auto* under = Desktop::getInstance().findComponentAt (mouse))
            return under == editor.get() || editor->isParentOf (under);
        // No component of the app there: a window the plugin opened - unless it is the main
        // window's title bar or frame.
        if (auto* peer = getTopLevelComponent()->getPeer())
            if (peer->getFrameSize().addedTo (peer->getBounds()).contains (mouse))
                return false;
        return Process::isForegroundProcess();
    }

    // A mouse button is held down in a window of the plugin right now.
    bool clickingInPlugin() const
    {
        return ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown() && pointerInPlugin();
    }

    // Checked 60 times a second: notes clicks and wheel turns in the plugin's windows (see
    // userWorksInPlugin). The clicks come from the system itself: JUCE does not see mouse events
    // in a plugin's own (native) views - on the Mac not even whether a button is down.
    void trackPluginInteraction()
    {
        bool action = false;
       #if JUCE_WINDOWS || JUCE_MAC
        const auto count = traymenu::mouseActionCount();
        action = count != lastMouseActions;
        lastMouseActions = count;
       #endif
        if ((action && pointerInPlugin()) || clickingInPlugin())
            lastPluginClick = Time::getMillisecondCounter();
    }

    void audioProcessorParameterChangeGestureBegin (AudioProcessor*, int) override { ++pluginGestures; }

    void audioProcessorParameterChangeGestureEnd (AudioProcessor*, int) override
    {
        if (pluginGestures.load() > 0)
            --pluginGestures;
        lastPluginGestureEnd = Time::getMillisecondCounter();
    }

    void audioProcessorChanged (AudioProcessor* p, const ChangeDetails& details) override
    {
        if (dynamic_cast<builtin::Surround*> (p) != nullptr)
        {
            // Another room: the * appears (or goes) at once.
            MessageManager::callAsync ([safe = Component::SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->updateStateDisplay(); });
            return;
        }
        if ((details.programChanged || details.nonParameterStateChanged)
            && Time::getMillisecondCounter() - pluginLoadedTime > 2000 && userWorksInPlugin())
        {
            pluginTouched = true;
            ++pluginEvents;
        }
    }

    void paint (Graphics& g) override
    {
        g.fillAll (ui::window);
        g.setColour (ui::group);
        g.fillRect (0, 0, sidebarWidth, getHeight());
        if (editor == nullptr)
        {
            g.setColour (ui::secondary);
            g.setFont (ui::font (17.0f));
            g.drawText ("Choose a plugin on the left.", getLocalBounds().withTrimmedLeft (sidebarWidth), Justification::centred);
        }
    }

    void paintSidebar (Graphics& g)
    {
        g.fillAll (ui::group);
        g.setColour (ui::separator);
        for (auto& r : rowSeparators)
            g.fillRect (r);

        // The signal path: a line from the sound that comes in, through the plugin, to the headphones.
        if (pathNodes.size() > 1)
        {
            for (size_t i = 0; i + 1 < pathNodes.size(); ++i)
            {
                const auto a = pathNodes[i].first, b = pathNodes[i + 1].first;
                g.setColour (ui::accent.withAlpha (0.55f));
                g.fillRect (Rectangle<float> (a.x - 1.0f, a.y + 8.0f, 2.0f, b.y - a.y - 16.0f));
            }
            for (auto& [p, on] : pathNodes)
            {
                g.setColour (on ? ui::accent : ui::secondary);
                if (on)
                    g.fillEllipse (Rectangle<float> (11.0f, 11.0f).withCentre (p));
                else
                    g.drawEllipse (Rectangle<float> (10.0f, 10.0f).withCentre (p), 2.0f);
            }
        }
        for (auto& t : sidebarTexts)
        {
            g.setColour (t.note ? ui::secondary : ui::label);
            g.setFont (t.header ? ui::font (17.0f, 2) : t.note ? ui::font (13.0f) : ui::font (14.5f));
            g.drawFittedText (t.text, t.area, Justification::centredLeft, 1, 0.8f);
        }
    }

    String noDeviceText()   { return savedDevicesNotOpened() ? "Not opened (safe start)" : "No device chosen"; }

    // Lays out the sidebar: save state and status, then the signal path, then what is needed rarely.
    int layoutSidebar (int width)
    {
        sidebarTexts.clear();
        rowSeparators.clear();
        pathNodes.clear();
        const int pad = 20, rowH = 32, indent = 26;
        int y = 16;

        {
            auto r = Rectangle<int> (pad, y, width - 2 * pad, 30);
            stateMenuButton.setBounds (r.removeFromRight (34));
            r.removeFromRight (6);
            stateSaveButton.setBounds (r.removeFromRight (58));
            r.removeFromRight (6);
            stateBox.setBounds (r);
            y += 44;
        }
        auto placeStatus = [&] (Dot& dot, Label& title, Label& detail)
        {
            auto r = Rectangle<int> (pad, y, width - 2 * pad, 22);
            dot.setBounds (r.removeFromLeft (14));
            title.setBounds (r.withTrimmedLeft (4));
            detail.setBounds (pad + 18, y + 21, width - 2 * pad - 18, 36);
            y += 60;
        };
        placeStatus (statusDot, statusLabel, detailLabel);
        if (waitingShown)
            placeStatus (waitingDot, waitingLabel, waitingDetail);
        if (secondStatusShown)
            placeStatus (statusDot2, statusLabel2, detailLabel2);
        for (auto* l : { &inputLine, &outputLine })
            if (l->isVisible())
            {
                l->setBounds (pad + 18, y, width - 2 * pad - 18, 22);
                y += 26;
            }
        if (inputLine.isVisible() || outputLine.isVisible())
            y += 10;

        const auto rule = [&] { rowSeparators.push_back ({ pad, y, width - 2 * pad, 1 }); y += 16; };
        const auto text = [&] (Rectangle<int> area, const String& t, bool header, bool note = false) { sidebarTexts.push_back ({ area, t, header, note }); };
        rule();

        // ----- the signal path
        const auto node = [&] (const String& title, bool on)
        {
            pathNodes.push_back ({ { (float) pad + 6.0f, (float) y + 14.0f }, on });
            auto r = Rectangle<int> (pad + indent, y, width - 2 * pad - indent, 28);
            y += 30;
            text (r, title, true);
            return r;
        };
        const auto line = [&] (int h) { auto r = Rectangle<int> (pad + indent, y, width - 2 * pad - indent, h); y += h; return r; };

        {
            auto r = node ("Sound in", shownInput.isNotEmpty());
            audioButton.setBounds (r.removeFromRight (130));
            text (line (20), shownInput.isNotEmpty() ? shownInput : noDeviceText(), false, true);
            y += 8;
            layoutBox.setBounds (line (30));
            layoutBox.setSelectedId (3 - activeInputLayout(), dontSendNotification);
            if (const auto hint = mixHint(); hint.isNotEmpty())
                text (line (24), hint, false, true);
            channelsButton.setBounds (line (30));
            y += 6;
            meters.names = pluginChannelNames();
            for (auto& n : meters.names) // JUCE's abbreviations in plain words
                n = n == "Lfe" ? "Sub" : n == "Lss" || n == "Ls" ? "SL" : n == "Rss" || n == "Rs" ? "SR" : n == "Lrs" ? "RL" : n == "Rrs" ? "RR" : n;
            meters.setBounds (line (82));
            y += 22;
        }
        {
            auto r = node ("Plugin", speakerSimButton.getToggleState() && plugin != nullptr);
            speakerSimButton.setBounds (r.removeFromRight (44));
            y += 4;
            pluginBox.setBounds (line (30));
            browseButton.setBounds (line (30));
            y += 14;
        }
        {
            node ("Headphones", shownOutput.isNotEmpty());
            text (line (20), shownOutput.isNotEmpty() ? shownOutput + (vsh::DirectAudioType::isStopped (shownOutput) ? " (STOPPED)" : "") : noDeviceText(), false, true);
            y += 6;
            auto r = line (rowH);
            autoEqButton.setBounds (r.removeFromRight (44));
            text (r, "Headphone correction", false);
            r = line (24);
            autoEqSearchButton.setBounds (r.removeFromRight (76));
            autoEqNameLabel.setBounds (r.withTrimmedLeft (-4));
            y += 16;
        }
        rule();

        // ----- rows: label left, control right
        const auto row = [&] (const String& title) { auto r = Rectangle<int> (pad, y, width - 2 * pad, rowH); y += rowH + 2; text (r.withTrimmedRight (50), title, false); return r; };
        const auto toggle = [&] (const String& title, ToggleButton& b) { b.setBounds (row (title).removeFromRight (44)); };

        toggle ("Head tracking", trackingButton);
        const bool tracking = trackingButton.getToggleState();
        portEditor.setVisible (tracking);
        indicatorButton.setVisible (tracking);
        headIndicator.setVisible (tracking && indicatorButton.getToggleState());
        for (size_t i = 0; i < 3; ++i)
        {
            axisBoxes[i].setVisible (tracking);
            invertButtons[i].setVisible (tracking);
        }
        if (tracking)
        {
            portEditor.setBounds (row ("OSC port").removeFromRight (80).reduced (0, 2));
            for (size_t i = 0; i < 3; ++i)
            {
                auto r = row (axisNames[i]);
                sidebarTexts.back().area.setWidth (46);
                r.removeFromLeft (48);
                invertButtons[i].setBounds (r.removeFromRight (76));
                r.removeFromRight (6);
                axisBoxes[i].setBounds (r.reduced (0, 1));
            }
            toggle ("Show head position", indicatorButton);
            if (indicatorButton.getToggleState())
            {
                headIndicator.setBounds (pad, y, width - 2 * pad, 92);
                y += 98;
            }
        }
        y += 4;
        rule();

        y -= 6;
        moreButton.setBounds (pad, y, width - 2 * pad, rowH);
        y += rowH + 4;
        const bool more = moreButton.getToggleState();
        for (auto* c : std::initializer_list<Component*> { &volumeFollowButton, &reconnectButton, &zoomBox, &startSoundButton, &trayButton, &autostartButton })
            c->setVisible (more);
        if (more)
        {
            toggle ("Volume keys control output", volumeFollowButton);
            toggle ("Auto-reconnect audio device", reconnectButton);
           #if JUCE_WINDOWS
            toggle ("FlexASIO start sound", startSoundButton);
           #endif
            toggle ("Minimize to " + trayName, trayButton);
           #if JUCE_WINDOWS
            toggle ("Start with Windows in tray", autostartButton);
           #elif JUCE_MAC
            toggle ("Start at login in menu bar", autostartButton);
           #endif
            zoomBox.setBounds (row ("Plugin zoom").removeFromRight (100).reduced (0, 1));
            y += 6;
        }
        {
            auto r = Rectangle<int> (pad, y, width - 2 * pad, 28);
            exitButton.setBounds (r.removeFromRight (60));
            aboutButton.setBounds (r.removeFromLeft (150));
            y += 40;
        }
        return y;
    }

    void layoutPluginArea()
    {
        const int w = jmax (viewport.getMaximumVisibleWidth(), editor != nullptr ? editor->getWidth() : 0);
        const int h = jmax (viewport.getMaximumVisibleHeight(), editor != nullptr ? editor->getHeight() : 0);
        scrollSpace.setSize (w, h);
        pluginHolder.setSize (w, h);
        if (editor != nullptr)
            editor->setTopLeftPosition ((w - editor->getWidth()) / 2, (h - editor->getHeight()) / 2);
        placePluginClip();
    }

    // The plugin is shown over the viewport's visible area (without its scrollbars), moved by the
    // scroll position.
    void placePluginClip()
    {
        pluginClip.setBounds (viewport.getX(), viewport.getY(), viewport.getViewWidth(), viewport.getViewHeight());
        pluginHolder.setTopLeftPosition (-viewport.getViewPositionX(), -viewport.getViewPositionY());
    }

    void resized() override
    {
        auto area = getLocalBounds();
        sidebarViewport.setBounds (area.removeFromLeft (sidebarWidth));
        const int contentWidth = sidebarWidth - (sidebarViewport.isVerticalScrollBarShown() ? sidebarViewport.getScrollBarThickness() : 0);
        sidebar.setSize (contentWidth, layoutSidebar (contentWidth));
        sidebar.repaint();
        viewport.setBounds (area);
        layoutPluginArea();
    }

private:
    //==============================================================================
    // Window size follows the plugin editor, limited to the screen.
    void updateSize()
    {
        const int wantW = sidebarWidth + 1 + (editor != nullptr ? editor->getWidth() : 600);
        const int wantH = jmax (820, editor != nullptr ? editor->getHeight() : 0);

        auto screen = Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea;
        if (auto* top = getTopLevelComponent(); top != nullptr && top->isOnDesktop())
            if (auto* d = Desktop::getInstance().getDisplays().getDisplayForRect (top->getScreenBounds()))
                screen = d->userArea;

        // Grow to show the whole plugin, but automatically only up to 85 % of the screen (the user
        // can enlarge or maximise it); never shrink a window the user sized.
        const int capW = (int) (screen.getWidth() * 0.85), capH = (int) (screen.getHeight() * 0.85);
        setSize (jlimit (getWidth(), jmax (getWidth(), capW), wantW),
                 jlimit (getHeight(), jmax (getHeight(), capH), wantH));
        if (auto* top = getTopLevelComponent())
            fitWindowToScreen (*top);   // whole window incl. title bar stays on screen; content scrolls
        layoutPluginArea();
    }

    void componentMovedOrResized (Component& c, bool, bool wasResized) override
    {
        if (&c == editor.get() && wasResized)
        {
            updateSize();
            layoutPluginArea();
        }
    }

    //==============================================================================
    // Plugin selection
    // Settings that belong to the loaded plugin (its state, yaw/pitch/roll parameters, zoom). A save
    // state holds them for its one plugin; choosing another plugin starts it with its defaults.
    static String pluginKey (const String& name) { return "plugin." + name; }

    void forgetPluginSettings()
    {
        for (auto& key : StringArray (settings->getAllProperties().getAllKeys()))   // a copy: the loop removes some
            if (key.startsWith ("plugin."))
                settings->removeValue (key);
    }

    // The user picks another plugin: ask about unsaved changes, then load it with its defaults.
    void switchPlugin (const File& file, const String& name)
    {
        confirmUnsaved ("changing the plugin", [safe = Component::SafePointer<MainComponent> (this), file, name]
        {
            if (safe == nullptr)
                return;
            safe->forgetPluginSettings();
            safe->settings->setValue ("pluginPath", String());   // set again as soon as the new one is loaded
            safe->settings->setValue ("pluginName", String());
            if (file == File())
            {
                safe->unloadPlugin();
                safe->refreshPluginList();
                safe->lastError = {};
                safe->deviceManager.addAudioCallback (&safe->engine);
                safe->engine.setMuted (safe->feedbackRisk);
                safe->updateSize();
                return;
            }
            safe->loadPlugin (file, name);
            if (safe->plugin == nullptr)
                safe->refreshPluginList();      // it did not load: none is shown, so every one can be chosen again
        });
        refreshPluginList(); // shows the current plugin until the new one is loaded
    }

    // The user picks the built-in Headphone Surround: like any other plugin, with its defaults.
    void switchToBuiltin()
    {
        confirmUnsaved ("changing the plugin", [safe = Component::SafePointer<MainComponent> (this)]
        {
            if (safe == nullptr)
                return;
            safe->forgetPluginSettings();
            safe->loadBuiltin();
        });
        refreshPluginList();
    }

    // One entry of the plugin list. A file can hold several plugins (a "shell", e.g. Waves'
    // WaveShell): each plugin inside it gets its own entry (name not empty).
    struct PluginEntry
    {
        File file; String name;
        bool operator== (const PluginEntry& o) const { return file == o.file && name == o.name; }
    };

    static constexpr int rescanItemId = 100000;
    static constexpr int builtinItemId = 100001;

    // Plugins found by the last scan inside this file (empty if it was not scanned).
    Array<PluginDescription> typesInFile (const File& file) const
    {
        Array<PluginDescription> result;
        for (auto& t : knownPlugins.getTypes())
            if (File (t.fileOrIdentifier) == file)
                result.add (t);
        return result;
    }

    void loadPluginCache()
    {
        if (auto xml = cache.getXmlValue ("knownPlugins"))
            knownPlugins.recreateFromXml (*xml);
    }

    void savePluginCache()
    {
        if (auto xml = knownPlugins.createXml())
            cache.setValue ("knownPlugins", xml.get());
        cache.saveIfNeeded();
    }

    // Scans the plugin folders like a DAW: every new or changed file is opened once (in its own
    // process, see PluginScanThread) and the plugins inside it are remembered. A plugin that
    // crashes or hangs is marked "skipped by scan" and the scan goes on with the next file.
    void startPluginScan (bool full)
    {
        AudioPluginFormat* vst3 = nullptr;
        for (auto* f : formatManager.getFormats())
            if (f->getName() == "VST3")
                vst3 = f;
        if (vst3 == nullptr || pluginScan != nullptr)
            return;
        if (full)
        {
            knownPlugins.clear();
            knownPlugins.clearBlacklistedFiles();
        }
        FileSearchPath path;
        for (auto& root : pluginFolders())
            if (root.isDirectory())
                path.add (root);
        StringArray toScan;
        for (auto& f : vst3->searchPathsForPlugins (path, true, false))
            if (! knownPlugins.isListingUpToDate (f, *vst3) && ! knownPlugins.getBlacklistedFiles().contains (f))
                toScan.add (f);

        pluginScan = std::make_unique<PluginScanThread> (toScan);
        pluginScan->onProgress = [this] (const String& file, int index, int total)
        {
            scanningPluginName = File (file).getFileNameWithoutExtension();
            scanProgress = total > 0 ? (float) index / (float) total : 0.0f;
        };
        pluginScan->onResult = [this] (const String& file, std::shared_ptr<XmlElement> xml)
        {
            if (xml == nullptr)
                knownPlugins.addToBlacklist (file);
            else
            {
                KnownPluginList found;
                found.recreateFromXml (*xml);
                for (auto& t : found.getTypes())
                    knownPlugins.addType (t);
            }
            savePluginCache();
        };
        Component::SafePointer<MainComponent> safeThis (this);
        pluginScan->onFinished = [this, safeThis]
        {
            scanningPluginName = {};
            cache.setValue ("pluginsScanned", true);
            savePluginCache();
            refreshPluginList (true);
            MessageManager::callAsync ([safeThis] { if (safeThis != nullptr) safeThis->pluginScan.reset(); });
        };
        pluginScan->startThread();
    }

    // onlyIfChanged: keep the list untouched when nothing changed, so an open drop-down is not
    // rebuilt under the mouse (e.g. when the background scan finishes).
    void refreshPluginList (bool onlyIfChanged = false)
    {
        std::vector<PluginEntry> fresh;
        for (auto& f : findInstalledPlugins())
        {
            StringArray inside;
            for (auto& t : typesInFile (f))
                inside.addIfNotAlreadyThere (t.name);
            if (inside.size() <= 1)
                fresh.push_back ({ f, {} });
            else
                for (auto& n : inside)
                    fresh.push_back ({ f, n });
        }
        std::stable_sort (fresh.begin(), fresh.end(), [] (const PluginEntry& a, const PluginEntry& b)
        {
            auto label = [] (const PluginEntry& e) { return e.name.isNotEmpty() ? e.name : e.file.getFileNameWithoutExtension(); };
            return label (a).compareIgnoreCase (label (b)) < 0;
        });
        if (onlyIfChanged && fresh == installedPlugins)
            return;
        installedPlugins = std::move (fresh);

        pluginBox.clear (dontSendNotification);
        pluginBox.addItem ("(none - headphone correction only)", 1);
        pluginBox.addItem (builtin::displayName, builtinItemId); // always there, cannot be removed
        pluginBox.addSeparator();
        int id = 2;
        // Plugins that crashed during a scan stay in the list and can still be loaded by hand.
        const auto& skipped = knownPlugins.getBlacklistedFiles();
        for (auto& e : installedPlugins)
            pluginBox.addItem ((e.name.isNotEmpty() ? e.name : e.file.getFileNameWithoutExtension())
                                   + (skipped.contains (e.file.getFullPathName()) ? " (skipped by scan)" : ""),
                               id++);
        pluginBox.addSeparator();
        pluginBox.addItem ("Rescan plugins", rescanItemId);

        const auto path = settings->getValue ("pluginPath");
        const auto name = settings->getValue ("pluginName");
        const File current (File::isAbsolutePath (path) ? File (path) : File());
        int index = -1;
        for (int i = 0; i < (int) installedPlugins.size(); ++i)
            if (installedPlugins[(size_t) i].file == current && installedPlugins[(size_t) i].name == name)
                index = i;
        if (path.isEmpty())
            pluginBox.setSelectedId (1, dontSendNotification);
        else if (path == builtin::path)
            pluginBox.setSelectedId (builtinItemId, dontSendNotification);
        else if (index >= 0)
            pluginBox.setSelectedId (index + 2, dontSendNotification);
        else if (current.exists())
            pluginBox.setText (name.isNotEmpty() ? name : current.getFileNameWithoutExtension(), dontSendNotification);
    }

    void pluginBoxChanged()
    {
        const int id = pluginBox.getSelectedId();
        if (id == rescanItemId)
        {
            refreshPluginList(); // shows the current plugin again
            startPluginScan (true);
            return;
        }
        if (id == 1)
            return switchPlugin ({}, {}); // no plugin: dry signal, e.g. headphone correction only
        if (id == builtinItemId)
            return switchToBuiltin();
        const int index = id - 2;
        if (isPositiveAndBelow (index, (int) installedPlugins.size()))
        {
            // Copy: loading rebuilds the list.
            const auto entry = installedPlugins[(size_t) index];
            switchPlugin (entry.file, entry.name);
        }
    }

    // Shows the plugins inside a shell file and loads the chosen one.
    void askWhichShellPlugin (const File& file)
    {
        settings->setValue ("pluginPath", String());
        settings->setValue ("pluginName", String());
        refreshPluginList(); // now lists every plugin of the shell
        deviceManager.addAudioCallback (&engine);
        checkFeedback(); // dry signal keeps playing
        updateSize();

        StringArray names;
        for (auto& t : typesInFile (file))
            names.addIfNotAlreadyThere (t.name);
        names.sortNatural();
        PopupMenu menu;
        menu.addSectionHeader (file.getFileNameWithoutExtension() + " contains several plugins:");
        for (int i = 0; i < names.size(); ++i)
            menu.addItem (i + 1, names[i]);
        menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&pluginBox),
                            [safeThis = Component::SafePointer<Component> (this), this, file, names] (int result)
                            {
                                if (safeThis != nullptr && result > 0)
                                    loadPlugin (file, names[result - 1]);
                            });
    }

    void browseForPlugin()
    {
        chooser = std::make_unique<FileChooser> ("Choose a VST3 plugin", pluginFolders()[0], "*.vst3");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles
                                  | FileBrowserComponent::canSelectDirectories,
                              [this] (const FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f.exists())
                                      switchPlugin (f, {});
                              });
    }

    void unloadPlugin()
    {
        engine.setMuted (true);
        deviceManager.removeAudioCallback (&engine);
        engine.setPlugin (nullptr);
        pluginGestures = 0;
        playedChannels = inputLayouts()[(size_t) activeInputLayout()].set.size();
        activeLayoutBase = {};
        applyFold();
        if (editor != nullptr)
        {
            editor->removeComponentListener (this);
            pluginHolder.removeChildComponent (editor.get());
            editor.reset();
        }
        if (plugin != nullptr)
            plugin->removeListener (this);
        if (dynamic_cast<builtin::Surround*> (plugin.get()) != nullptr)
            pluginTouched = false;
        plugin.reset();
        params = {};
        for (auto& box : axisBoxes)
            box.clear (dontSendNotification);
        updateDownmix();
    }

    // Loads a plugin file. For a shell file with several plugins, "name" picks one of them;
    // without a name the user is asked which one to load.
    void loadPlugin (const File file, const String name = {})
    {
        unloadPlugin();
        pluginLoadedTime = Time::getMillisecondCounter(); // changes while loading don't count as edits

        // Use the scan results if the file was scanned, otherwise open it now and remember it.
        OwnedArray<PluginDescription> types;
        for (auto& t : typesInFile (file))
            types.add (new PluginDescription (t));
        if (types.isEmpty())
        {
            for (auto* format : formatManager.getFormats())
                if (format->fileMightContainThisPluginType (file.getFullPathName()))
                    format->findAllTypesForFile (types, file.getFullPathName());
            for (auto* t : types)
                knownPlugins.addType (*t);
            if (! types.isEmpty())
            {
                // It loads fine now: no longer skipped by the scan.
                knownPlugins.removeFromBlacklist (file.getFullPathName());
                savePluginCache();
            }
        }

        if (types.isEmpty())
        {
            settings->setValue ("pluginPath", String());
            settings->setValue ("pluginName", String());
            lastError = "Not a usable VST3 plugin: " + file.getFileName();
            deviceManager.addAudioCallback (&engine);
            checkFeedback(); // unmute again (dry signal keeps playing)
            updateSize();
            return;
        }

        auto* device = deviceManager.getCurrentAudioDevice();
        const double sr = device != nullptr ? device->getCurrentSampleRate() : 48000.0;
        const int bs    = device != nullptr ? device->getCurrentBufferSizeSamples() : 512;

        // A shell file (e.g. Waves' WaveShell) holds many plugins: pick the requested one.
        const PluginDescription* type = types[0];
        String chosenName;
        if (types.size() > 1)
        {
            type = nullptr;
            for (auto* t : types)
                if (name.isNotEmpty() && t->name == name && type == nullptr)
                    type = t;
            if (type == nullptr)
            {
                askWhichShellPlugin (file);
                return;
            }
            chosenName = type->name;
        }

        String error;
        plugin = formatManager.createPluginInstance (*type, sr, bs, error);

        if (plugin != nullptr)
        {
            pluginDefaultLayout = plugin->getBusesLayout();
            plugin->addListener (this);
        }
        if (plugin == nullptr)
        {
            lastError = "Could not load " + file.getFileName() + ": " + error;
            deviceManager.addAudioCallback (&engine);
            checkFeedback(); // unmute again (dry signal keeps playing)
            updateSize();
            return;
        }

        finishLoading (file.getFullPathName(), chosenName);
    }

    // The built-in Headphone Surround, loaded like a plugin.
    void loadBuiltin()
    {
        unloadPlugin();
        pluginLoadedTime = Time::getMillisecondCounter();
        plugin = std::make_unique<builtin::Surround>();
        pluginDefaultLayout = plugin->getBusesLayout();
        plugin->addListener (this);
        finishLoading (builtin::path, {});
    }

    // The common part of loading: settings, saved state, channel layout, head tracking axes, editor.
    void finishLoading (const String& path, const String& chosenName)
    {
        settings->setValue ("pluginPath", path);
        settings->setValue ("pluginName", chosenName);
        refreshPluginList();

        MemoryBlock state;
        if (state.fromBase64Encoding (settings->getValue (pluginKey ("state"))) && state.getSize() > 0)
            plugin->setStateInformation (state.getData(), (int) state.getSize());

        setPluginLayout();
        setupAxisSelection();
        // The saved plugin state may hold old head tracking angles. Again a moment later for plugins
        // that apply their restored state with a delay.
        centreAxesIfTrackingOff();
        Timer::callAfterDelay (500, [safe = Component::SafePointer<MainComponent> (this)]
                               { if (safe != nullptr) safe->centreAxesIfTrackingOff(); });

        engine.setPlugin (plugin.get());
        deviceManager.addAudioCallback (&engine);
        checkFeedback();

        if (plugin->hasEditor())
        {
            editor.reset (plugin->createEditorIfNeeded());
            if (editor != nullptr)
            {
                pluginHolder.addAndMakeVisible (*editor);
                editorBaseSize = { editor->getWidth(), editor->getHeight() };
               #if JUCE_MAC
                const bool canZoom = editor->isResizable();
                zoomBox.setEnabled (canZoom);
                zoomBox.setTooltip (canZoom ? "Plugin zoom (resizes the plugin window)."
                                            : "This plugin has a fixed size - macOS can't zoom it from the host.");
                if (! canZoom)
                    zoomBox.setSelectedId (100, dontSendNotification);
                else
               #endif
                zoomBox.setSelectedId (settings->getIntValue (pluginKey ("zoom"), 100), dontSendNotification);
                applyZoom();
                editor->addComponentListener (this);
            }
        }
        lastError = {};
        pluginLoadedTime = Time::getMillisecondCounter();
        updateSize();
    }

    // Tries one input arrangement, keeping the plugin's other buses (e.g. a side chain) as they are.
    bool tryInputLayout (const AudioChannelSet& in)
    {
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            auto l = pluginDefaultLayout;
            if (l.inputBuses.isEmpty())
                l.inputBuses.add (in);
            else
                l.inputBuses.getReference (0) = in;
            if (attempt == 0) // stereo output first, then the plugin's own main output
            {
                if (l.outputBuses.isEmpty())
                    l.outputBuses.add (AudioChannelSet::stereo());
                else
                    l.outputBuses.getReference (0) = AudioChannelSet::stereo();
            }
            if (plugin->setBusesLayout (l))
                return true;
        }
        return false;
    }

    void setPluginLayout()
    {
        auto layouts = inputLayouts();
        const int wanted = activeInputLayout();
        const int wantedChannels = layouts[(size_t) wanted].set.size();
        playedChannels = 0;

        auto accept = [&] (int i)
        {
            playedChannels = layouts[(size_t) i].set.size();
            activeLayoutBase = layouts[(size_t) i].name;
            applyFold();
            updateDownmix();
        };

        // 1. The chosen layout.
        if (tryInputLayout (layouts[(size_t) wanted].set))
            return accept (wanted);

        // 2. The plugin's own arrangement, if it has the same number of channels.
        if (! pluginDefaultLayout.inputBuses.isEmpty()
            && pluginDefaultLayout.inputBuses[0].size() == wantedChannels)
            if (plugin->setBusesLayout (pluginDefaultLayout))
                return accept (wanted);

        // 3. Other layouts: the closest smaller one first, then larger ones.
        std::vector<int> order;
        for (int i = 0; i < (int) layouts.size(); ++i)
            if (i != wanted)
                order.push_back (i);
        std::stable_sort (order.begin(), order.end(), [&] (int a, int b)
        {
            const int ca = layouts[(size_t) a].set.size(), cb = layouts[(size_t) b].set.size();
            const bool sa = ca < wantedChannels, sb = cb < wantedChannels;
            if (sa != sb) return sa;
            return sa ? ca > cb : ca < cb;
        });
        for (int i : order)
            if (tryInputLayout (layouts[(size_t) i].set))
                return accept (i);

        activeLayoutBase = {};
        activeLayout = "plugin default (" + String (plugin->getTotalNumInputChannels()) + " in)";
        applyFold();
        updateDownmix();
    }

    // Which of inputLayouts() (7.1, 5.1, stereo) was chosen for VSH alone; -1: the cable decides. The choice
    // only counts if the cable does not tell its setup, or the system refused to change it.
    int chosenLayout() const
    {
        const int choice = settings->getIntValue ("formatChoice", 0);       // 1 = stereo, 2 = 5.1, 3 = 7.1
        return (detectedSpeakers > 0 && ! formatRefused) || choice < 1 || choice > 3 ? -1 : 3 - choice;
    }
    // "layout" of save states up to 3.2: 0 = 7.1, 1 = 7.1.4 (gone, now 7.1), 2 = 5.1, 3 = stereo.
    int olderLayout() const
    {
        const int old = settings->getIntValue ("layout", 0);
        return old == 2 ? 1 : old == 3 ? 2 : 0;
    }
    static int layoutForSpeakers (int n) { return n == 8 ? 0 : n == 6 ? 1 : n == 2 ? 2 : -1; }

    // The layout that is played: the chosen one, but never more than what comes in. If the device does
    // not tell what it is set up for, the choice says it (Auto: the format of older save states, or 7.1).
    int activeInputLayout() const
    {
        const int chosen = chosenLayout(), detected = layoutForSpeakers (detectedSpeakers);
        const auto layouts = inputLayouts();
        if (detected < 0)
            return chosen >= 0 ? chosen : olderLayout();
        return chosen >= 0 && layouts[(size_t) chosen].set.size() < detectedSpeakers ? chosen : detected;
    }

    // Channels that come in: as the device says, else as chosen.
    int incomingChannels() const { return detectedSpeakers > 0 ? detectedSpeakers : inputLayouts()[(size_t) activeInputLayout()].set.size(); }

    String mixHint() const
    {
        const int in = incomingChannels();
        if (playedChannels == 0 || playedChannels >= in || (playedChannels != 6 && playedChannels != 2))
            return {};
        return String (in == 6 ? "5.1" : "7.1") + " comes in, mixed into " + (playedChannels == 6 ? "5.1" : "stereo");
    }

    // Fewer channels are played than come in (chosen, or the plugin takes no more): the others are mixed
    // in, so nothing gets lost.
    void applyFold()
    {
        for (int ch = 0; ch < HostEngine::maxChannels; ++ch)
            engine.setFoldSources (ch, { -1, -1, -1 });
        const int in = incomingChannels();
        const auto from = [this, in] (int ch) { return ch < in ? effectiveSource (ch) : -1; };
        const bool toStereo = playedChannels == 2 && in >= 6;
        if (toStereo)
        {
            engine.setFoldSources (0, { from (2), from (4), from (6) });
            engine.setFoldSources (1, { from (2), from (5), from (7) });
        }
        else if (playedChannels == 6 && in >= 8)
        {
            engine.setFoldSources (4, { from (6), -1, -1 });
            engine.setFoldSources (5, { from (7), -1, -1 });
        }
        engine.setFoldGain (toStereo ? 0.5f : 1.0f);
        if (activeLayoutBase.isNotEmpty())
        {
            const auto hint = mixHint();
            activeLayout = hint.isNotEmpty() ? (playedChannels == 6 ? String ("5.1") : String ("Stereo")) + " (mixed)" : activeLayoutBase;
        }
    }

    // Common stereo downmix: front L/R at 0 dB, centre and all other channels at -3 dB to their
    // side, LFE left out; scaled down so typical material does not clip.
    void updateDownmix()
    {
        std::vector<std::pair<float, float>> gains;
        const auto names = pluginChannelNames();
        engine.setDryChannels (jmax (2, names.size()));
        const float m3 = 0.7071f, scale = names.size() > 2 ? 0.5f : 1.0f;
        for (auto& n : names)
        {
            std::pair<float, float> g { 0.0f, 0.0f };
            if (n.equalsIgnoreCase ("Lfe") || n.startsWithIgnoreCase ("Lfe"))
                g = { 0.0f, 0.0f };
            else if (n == "L")                g = { 1.0f, 0.0f };
            else if (n == "R")                g = { 0.0f, 1.0f };
            else if (n.startsWith ("C"))      g = { m3, m3 };
            else if (n.containsIgnoreCase ("l")) g = { m3, 0.0f };
            else if (n.containsIgnoreCase ("r")) g = { 0.0f, m3 };
            else                              g = { m3, m3 };
            gains.push_back ({ g.first * scale, g.second * scale });
        }
        if (gains.empty())
            gains = { { 1.0f, 0.0f }, { 0.0f, 1.0f } };
        engine.setDownmixGains (gains);
        meters.names = names;
        meters.repaint();
    }

    void applyZoom()
    {
        const int z = zoomBox.getSelectedId() > 0 ? zoomBox.getSelectedId() : 100;
        if (plugin != nullptr)
            settings->setValue (pluginKey ("zoom"), z);
        if (editor != nullptr)
        {
           #if JUCE_MAC
            // macOS: VST3 plugins ignore host scale requests (content scaling is Windows/Linux only).
            // Resizable editors are zoomed via their size instead; fixed-size ones can't be zoomed.
            if (editor->isResizable())
            {
                editor->setSize (roundToInt (editorBaseSize.x * z / 100.0f), roundToInt (editorBaseSize.y * z / 100.0f));
            }
           #else
            editor->setScaleFactor ((float) z / 100.0f);
           #endif
        }
        layoutPluginArea();
    }

    void applyLayout()
    {
        deviceManager.removeAudioCallback (&engine);
        for (int ch = 0; ch < HostEngine::maxChannels; ++ch)
            engine.setInputSource (ch, effectiveSource (ch));
        if (plugin != nullptr)
            setPluginLayout();
        else
        {
            playedChannels = inputLayouts()[(size_t) activeInputLayout()].set.size();
            applyFold();
            updateDownmix();
        }
        deviceManager.addAudioCallback (&engine);
    }

    //==============================================================================
    // Yaw / pitch / roll parameter selection (saved per plugin)
    struct AxisParam
    {
        AudioProcessorParameter* param = nullptr;
        float low = 0.0f, high = 0.0f; // degrees at normalised 0 and 1
    };

    static constexpr int noneId = 100000;

    void setupAxisSelection()
    {
        const auto& all = plugin->getParameters();
        for (size_t i = 0; i < 3; ++i)
        {
            auto& box = axisBoxes[i];
            box.clear (dontSendNotification);
            box.addItem ("- none -", noneId);
            box.addSeparator();
            for (int p = 0; p < all.size(); ++p)
                box.addItem (String (p) + " - " + all[p]->getName (64), p + 1);

            // The saved choice; "- none -" until the user picks a parameter for this plugin.
            const auto saved = settings->getValue (pluginKey (String ("param") + axisNames[i]));
            int chosen = -1;
            for (int p = 0; p < all.size() && chosen < 0; ++p)
                if (saved.isNotEmpty() && all[p]->getName (64) == saved)
                    chosen = p;
            box.setSelectedId (chosen >= 0 ? chosen + 1 : noneId, dontSendNotification);
            selectAxisParam (i, chosen);

            const auto invertKey = pluginKey (String ("invert") + axisNames[i]);
            invertButtons[i].setToggleState (settings->getBoolValue (invertKey, defaultInvert[i]), dontSendNotification);
        }
    }

    void axisBoxChanged (size_t axis)
    {
        if (plugin == nullptr)
            return;
        const int id = axisBoxes[axis].getSelectedId();
        const int p = id == noneId ? -1 : id - 1;
        selectAxisParam (axis, p);
        const auto& all = plugin->getParameters();
        // "<none>" is remembered so the axis is not guessed again on the next start.
        settings->setValue (pluginKey (String ("param") + axisNames[axis]),
                            isPositiveAndBelow (p, all.size()) ? all[p]->getName (64) : String ("<none>"));
    }

    void selectAxisParam (size_t axis, int index)
    {
        auto& a = params[axis];
        a = {};
        const auto& all = plugin->getParameters();
        if (! isPositiveAndBelow (index, all.size()))
            return;

        a.param = all[index];
        a.low  = parseDegrees (a.param->getText (0.0f, 32));
        a.high = parseDegrees (a.param->getText (1.0f, 32));
        if (std::abs (a.high - a.low) < 1.0f)
        {
            a.low  = -fallbackRange[axis];
            a.high = fallbackRange[axis];
        }
        axisBoxes[axis].setTooltip ("Range: " + String (a.low, 0) + " to " + String (a.high, 0) + " degrees");
    }

    int mappedAxes() const
    {
        return (params[0].param != nullptr) + (params[1].param != nullptr) + (params[2].param != nullptr);
    }

    //==============================================================================
    // Audio safety: a loopback device (e.g. BlackHole) as input AND output would feed back.
    // The devices the user chose last (save state or Audio settings), even if they are not open.
    std::unique_ptr<XmlElement> wantedDeviceXml()
    {
        if (auto xml = deviceManager.createStateXml())
            return xml;
        return safeMode ? nullptr : settings->getXmlValue ("audioDevice");
    }

    // Names of the wanted devices that are not connected right now (empty: all there).
    StringArray missingWantedDevices (StringArray* outputs = nullptr, StringArray* inputs = nullptr)
    {
        StringArray missing;
        auto xml = wantedDeviceXml();
        if (xml == nullptr)
            return missing;
        const auto typeName = xml->getStringAttribute ("deviceType");
        const auto out = xml->getStringAttribute ("audioOutputDeviceName");
        const auto in  = xml->getStringAttribute ("audioInputDeviceName");
        for (auto* type : deviceManager.getAvailableDeviceTypes())
            if (type->getTypeName() == typeName)
            {
                auto present = [type] (const String& name, bool forInput)
                {
                    if (auto* direct = dynamic_cast<vsh::DirectAudioType*> (type))
                        return direct->isConnected (name, forInput); // its lists keep missing devices
                    return type->getDeviceNames (forInput).contains (name);
                };
                if (out.isNotEmpty() && ! present (out, false))
                {
                    missing.add (out);
                    if (outputs != nullptr) outputs->add (out);
                }
                if (in.isNotEmpty() && ! present (in, true))
                {
                    missing.addIfNotAlreadyThere (in);
                    if (inputs != nullptr) inputs->add (in);
                }
            }
        return missing;
    }

    // While a wanted device is missing, no other device is used: the app waits for it and opens
    // it as soon as it is connected. The missing devices stay in VSH Direct's lists, marked.
    void updateWaitingForDevice()
    {
        if (updatingDevice)
            return;
        const ScopedValueSetter<bool> busy (updatingDevice, true);
        // The current choice (also after a change in Audio settings) is what stays listed when unplugged.
        if (auto xml = wantedDeviceXml())
            setWantedFormat (xml.get());
        deviceMemory.learn();
        StringArray outs, ins;
        auto missing = missingWantedDevices (&outs, &ins);
        if (! missing.isEmpty() && followRenames())
        {
            outs.clear();
            ins.clear();
            missing = missingWantedDevices (&outs, &ins);
        }
        for (auto* type : deviceManager.getAvailableDeviceTypes())
            if (auto* direct = dynamic_cast<vsh::DirectAudioType*> (type))
                direct->setMissingDevices (outs, ins);

        auto* current = deviceManager.getCurrentAudioDevice();
        const bool placeholder = dynamic_cast<vsh::PlaceholderDevice*> (current) != nullptr;
        if (! missing.isEmpty())
        {
            // JUCE switches to the system's devices when the open device disappears: undo that and
            // open the wanted devices again - with VSH Direct that gives a placeholder that keeps
            // them selected in Audio settings (other types simply stay closed).
            if (! placeholder)
                openPlaceholder (outs, ins);
            waitingForDevice = missing.joinIntoString (", ");
            return;
        }
        if (waitingForDevice.isNotEmpty() || placeholder)
        {
            // Connected again: open the wanted devices (unless JUCE has done it already).
            waitingForDevice = {};
            if (current == nullptr || placeholder)
            {
                if (current != nullptr)
                    deviceManager.closeAudioDevice();
                if (auto xml = wantedDeviceXml())
                {
                    setWantedFormat (xml.get());
                    deviceManager.initialise (microphoneDenied ? 0 : 16, 16, xml.get(), false);
                }
                if (deviceManager.getCurrentAudioDevice() == nullptr)
                    recovering = true;      // there, but it did not start: tried again (see audioWatchdog)
            }
            audioStartTime = lastCallbackTime = Time::getMillisecondCounter();
            deviceStoppedUnexpectedly = false;
        }
    }

    // A wanted device was renamed in the system settings: it is opened under its new name.
    bool followRenames()
    {
        auto xml = wantedDeviceXml();
        if (xml == nullptr)
            return false;
        bool changed = false;
        for (auto* attribute : { "audioInputDeviceName", "audioOutputDeviceName" })
        {
            const auto name = xml->getStringAttribute (attribute);
           #if JUCE_WINDOWS
            const String suffix = name.endsWith (vsh::LoopbackDevice::suffix) ? vsh::LoopbackDevice::suffix : "";
           #else
            const String suffix;
           #endif
            if (const auto now = deviceMemory.renamed (name.dropLastCharacters (suffix.length())); now.isNotEmpty())
            {
                xml->setAttribute (attribute, now + suffix);
                changed = true;
            }
        }
        if (! changed)
            return false;
        settings->setValue ("audioDevice", xml.get());
        setWantedFormat (xml.get());
        deviceManager.closeAudioDevice();
        deviceManager.initialise (microphoneDenied ? 0 : 16, 16, xml.get(), false);
        return true;
    }

    // VSH Direct: opens the wanted devices even though one is missing - that gives a placeholder
    // that keeps them selected in Audio settings. Nothing else is opened meanwhile.
    void openPlaceholder (const StringArray&, const StringArray&)
    {
        auto xml = wantedDeviceXml();
        if (deviceManager.getCurrentAudioDevice() != nullptr)
            deviceManager.closeAudioDevice(); // e.g. the system's devices JUCE switched to
        if (xml != nullptr && xml->getStringAttribute ("deviceType") == vsh::DirectAudioType::name)
        {
            setWantedFormat (xml.get());
            deviceManager.initialise (microphoneDenied ? 0 : 16, 16, xml.get(), false);
        }
    }

    // Tells VSH Direct the chosen devices with their sample rate and buffer size: they stay in its
    // lists while unplugged (so JUCE never switches to other devices meanwhile), and a placeholder
    // keeps rate and buffer size (see vsh::DirectAudioType::setWantedSetup).
    void setWantedFormat (const XmlElement* xml)
    {
        if (xml == nullptr)
            return;
        const bool direct = xml->getStringAttribute ("deviceType") == vsh::DirectAudioType::name;
        for (auto* type : deviceManager.getAvailableDeviceTypes())
            if (auto* directType = dynamic_cast<vsh::DirectAudioType*> (type))
                if (! direct)
                    directType->setWantedSetup ({}, {}, 0, 0); // another driver type is in use
                else
                    directType->setWantedSetup (xml->getStringAttribute ("audioOutputDeviceName"),
                                        xml->getStringAttribute ("audioInputDeviceName"),
                                        xml->getDoubleAttribute ("audioDeviceRate"),
                                        xml->getIntAttribute ("audioDeviceBufferSize"));
    }

    void changeListenerCallback (ChangeBroadcaster*) override
    {
        if (audioInitialised)
            updateWaitingForDevice();
        // Any device change (by the user or the watchdog) starts a new grace period.
        audioStartTime = lastCallbackTime = Time::getMillisecondCounter();
        streamWasRunning = false;
        if (auto* d = deviceManager.getCurrentAudioDevice(); d != nullptr && d->isPlaying())
            deviceStoppedUnexpectedly = false; // a device was (re)opened
        checkFeedback();
    }

    void checkFeedback()
    {
        const auto setup = deviceManager.getAudioDeviceSetup();
        String input = setup.inputDeviceName, output = setup.outputDeviceName;

        if (deviceManager.getCurrentAudioDeviceType() == "ASIO")
        {
            // ASIO only reports the driver name; FlexASIO's real devices are in its config file.
            if (output.containsIgnoreCase ("FlexASIO"))
                std::tie (input, output) = readFlexAsioDevices();
            else
                input = output = {};
        }

        feedbackRisk = sameLoopback (input, output);
        engine.setMuted (feedbackRisk);
        updateVolumeDevices();
        checkInputMute();
    }

    // Feedback protection (like JUCE standalone plugins): with other audio devices than the save
    // state's (standard settings, a device that is missing, or another device chosen), the input
    // is muted - e.g. a microphone with speakers would feed back. Only a change of the devices
    // decides; unmuting by hand holds until the devices change again.
    static String deviceKey (const String& type, const String& in, const String& out)
    {
        return type + "|" + in + "|" + out;
    }

    void checkInputMute()
    {
        if (deviceManager.getCurrentAudioDevice() == nullptr)
            return;
        const auto setup = deviceManager.getAudioDeviceSetup();
        const auto key = deviceKey (deviceManager.getCurrentAudioDeviceType(), setup.inputDeviceName, setup.outputDeviceName);
        if (key == lastDeviceKey)
            return;
        lastDeviceKey = key;

        String saved;
        if (std::unique_ptr<XmlElement> xml (settings->getXmlValue ("audioDevice")); xml != nullptr && ! safeMode)
            saved = deviceKey (xml->getStringAttribute ("deviceType"), xml->getStringAttribute ("audioInputDeviceName"),
                               xml->getStringAttribute ("audioOutputDeviceName"));
        setInputMuted (key != saved);
    }

    void setInputMuted (bool m)
    {
        inputMuted = m;
        engine.setInputMuted (m);
        audioButton.setButtonText (m ? "Audio settings (muted)" : "Audio settings...");
        if (m) audioButton.getProperties().set ("linkColour", (int) red.getARGB());
        else   audioButton.getProperties().remove ("linkColour");
        audioButton.repaint();
        if (onInputMuteChanged)
            onInputMuteChanged();
    }

    //==============================================================================
    // Volume keys -> headphones. The keys change the volume of the virtual device the system plays
    // into; it is copied to the output device. If the virtual device already turned its own audio
    // down by that volume (BlackHole does, Windows does for devices without their own control),
    // that is undone here, so the volume is applied once - by the headphones.
    void updateVolumeDevices()
    {
        String source, target;
        AudioDeviceManager::AudioDeviceSetup setup;
        deviceManager.getAudioDeviceSetup (setup);
        if (volumeFollowButton.getToggleState() && audioInitialised)
        {
            source = setup.inputDeviceName;
            target = setup.outputDeviceName;
           #if JUCE_WINDOWS
            if (deviceManager.getCurrentAudioDeviceType() == "ASIO")
            {
                if (target.containsIgnoreCase ("FlexASIO"))
                    std::tie (source, target) = readFlexAsioDevices();
                else
                    source = target = {};
            }
            // The keys act on the playback side of the cable that is recorded here.
            if (wasapiNames == nullptr)
                wasapiNames.reset (AudioIODeviceType::createAudioIODeviceType_WASAPI (WASAPIDeviceMode::shared));
            if (wasapiNames != nullptr && source.isNotEmpty())
            {
                wasapiNames->scanForDevices();
                source = playbackSideOf (source, wasapiNames->getDeviceNames (false));
            }
           #endif
            if (source == target)
                source = target = {};
        }
        // Recording a playback device (loopback) catches its audio before its volume is applied.
        volumeSourceIsLoopback = setup.inputDeviceName.endsWith ("[Loopback]");

        if (source != volumeSource || target != volumeTarget)
        {
            storeVolume();
            volumeSource = source;
            volumeTarget = target;
            volumeControl.setDevices (source.toStdString(), target.toStdString());
            volumeNeedsSync = true;
            volumeSyncTries = 0;
            volumeMakeUp = 1.0f;
            volumeHoldTicks = 0;
            if (source.isNotEmpty() && target.isNotEmpty())
                engine.setVolumeGains (1.0f, 0.0f);     // silent until the volume of this output is known
        }
        if (source.isEmpty() || target.isEmpty())
            engine.setVolumeGains (1.0f, 1.0f);
    }

    void storeVolume()
    {
        if (volumeToKeepKey.isNotEmpty())
            cache.setValue (volumeToKeepKey, volumeToKeep);
        volumeToKeepKey.clear();
    }

    void followSystemVolume()
    {
        if (volumeSource.isEmpty() || volumeTarget.isEmpty())
            return;

        sysvol::Volume src;
        if (! volumeControl.readSource (src))
        {
            // The cable tells no volume: an ASIO output stays quiet rather than at full volume.
            engine.setVolumeGains (1.0f, vsh::DirectAudioType::isAsioName (volumeTarget) ? 0.1f : 1.0f);
            volumeNeedsSync = true;
            return;
        }
        if (volumeSourceIsLoopback)
            src.appliedToSignal = false;

        if (volumeNeedsSync)
        {
            // Every output has its own volume, see OutputVolume.h: the cable takes it over before anything is passed
            // on, so another output (or switching this on) never makes anything loud. The system may report the new
            // volume a moment later, so nothing is passed on for a moment.
            sysvol::Volume dst;
            const bool own = ! vsh::DirectAudioType::isAsioName (volumeTarget) && volumeControl.readTarget (dst);
            if (! own && ! vsh::DirectAudioType::isAsioName (volumeTarget) && ++volumeSyncTries < 10)
                return;     // not ready yet right after it was opened
            volumeNeedsSync = false;
            if (! own)      // no volume of its own: never at full volume while that turns out
                volumeTargetFailingSince = jmax ((uint32) 1, Time::getMillisecondCounter() - 3000);
            const auto kept = (float) cache.getDoubleValue ("outputVolume " + volumeTarget, -1.0);
            const float start = startedVolume = vsh::startVolume (src.scalar, own ? dst.scalar : -1.0f, kept);
            if (std::abs (start - src.scalar) > 0.005f && volumeControl.writeSource (start, own ? dst.muted : src.muted))
            {
                volumeHoldTicks = 5;
                return;
            }
        }
        if (volumeHoldTicks > 0)
        {
            --volumeHoldTicks;
            return;
        }

        // Not in the save state: turning the volume is no change to save. The cache file is written at once, so only
        // when the volume has been left alone for half a second (or the output changes, or VSH quits).
        if (const auto key = "outputVolume " + volumeTarget; vsh::worthKeeping (src.scalar, startedVolume, (float) cache.getDoubleValue (key, -1.0)))
        {
            if (volumeToKeepKey != key || std::abs (volumeToKeep - src.scalar) > 0.0005f)
                volumeToKeepTicks = 0;
            volumeToKeepKey = key;
            volumeToKeep = src.scalar;
            if (++volumeToKeepTicks >= 5)
                storeVolume();
        }
        else
            volumeToKeepKey.clear();

        // BlackHole turns its own sound down, VSH makes up for that. The volume was raised: VSH's part goes down first and
        // the headphones follow at the next check, so nothing is loud for a moment in between.
        const float makeUp = src.appliedToSignal && ! src.muted ? Decibels::decibelsToGain (-jmax (src.decibels, -60.0f)) : 1.0f;
        if (volumeTargetWritable && makeUp < volumeMakeUp * 0.99f)
        {
            volumeMakeUp = makeUp;
            engine.setVolumeGains (makeUp, 1.0f);
            return;
        }

        // At every check (10 times a second) the headphones are set to the system volume - writing
        // only changes something if it differs. So the volume is right from the start even if the
        // headphones did not accept it at the first attempt (e.g. not ready yet right after the
        // device was opened); before, a failed first attempt was only repeated at the next volume
        // key, and until then the volume was turned down twice (software fallback + headphones).
        volumeTargetWritable = volumeControl.writeTarget (src.scalar, src.muted);

        // A single refusal (the system briefly refusing while another program opens the device) is no
        // reason for VSH's own gain: that turned the sound down twice for a moment. The headphones are
        // opened again at the next check; only headphones that keep refusing for 3 s count as ones
        // without a volume control of their own.
        const auto now = Time::getMillisecondCounter();
        if (volumeTargetWritable)
            volumeTargetFailingSince = 0;
        else if (volumeTargetFailingSince == 0)
            volumeTargetFailingSince = jmax ((uint32) 1, now);
        // (an ASIO driver never has one: there VSH turns the sound down itself right away)
        const bool noVolumeControl = ! volumeTargetWritable
                                     && (vsh::DirectAudioType::isAsioName (volumeTarget) || now - volumeTargetFailingSince >= 3000);

        float inputGain = 1.0f, outputGain = 1.0f;
        if (volumeTargetWritable)
            inputGain = makeUp;
        else if (noVolumeControl && ! src.appliedToSignal)
        {
            outputGain = src.muted ? 0.0f : Decibels::decibelsToGain (src.decibels, -100.0f);
        }
        volumeMakeUp = inputGain;
        engine.setVolumeGains (inputGain, outputGain);
    }

    //==============================================================================
    // OSC head tracking (IEM SceneRotator format)
    void applyPort()
    {
        const int port = jlimit (1, 65535, portEditor.getText().getIntValue());
        portEditor.setText (String (port), dontSendNotification);
        settings->setValue ("oscPort", port);
        if (! trackingButton.getToggleState())
        {
            receiver.disconnect();   // head tracking off: don't occupy the port
            oscConnected = false;
            currentPort = port;
            return;
        }
        if (port == currentPort && oscConnected)
            return;
        receiver.disconnect();
        currentPort = port;
        oscConnected = receiver.connect (port);
    }

    void setHeadTracking (bool on)
    {
        settings->setValue ("headTracking", on);
        applyPort();
        centreAxesIfTrackingOff();
    }

    // Head tracking off: every axis looks straight ahead (0 degrees) - also after loading a plugin,
    // whose saved state still holds the angles from the last time head tracking was on.
    void centreAxesIfTrackingOff()
    {
        if (trackingButton.getToggleState())
            return;
        for (size_t i = 0; i < 3; ++i)
            applyAxisDegrees (i, 0.0f, true);
        lastAngles = {};          // head indicator shows straight ahead too
        headIndicator.repaint();
    }

    static bool numberAt (const OSCMessage& m, int index, float& out)
    {
        if (m[index].isFloat32())     { out = m[index].getFloat32(); return true; }
        if (m[index].isInt32())       { out = (float) m[index].getInt32(); return true; }
        return false;
    }

    // IEM SceneRotator OSC format (IEM Plug-in Suite, open source), yaw/pitch/roll in degrees:
    //   /SceneRotator/yaw, /pitch, /roll   one angle per message, degrees
    //                                      (e.g. Bridgehead profile "IEM Scene Rotator YPR")
    //   /SceneRotator/ypr                  yaw, pitch, roll in one message, degrees
    void oscMessageReceived (const OSCMessage& m) override
    {
        ++messagesReceived;
        const auto address = m.getAddressPattern().toString();
        lastAddress = address;

        if (! trackingButton.getToggleState())
            return;

        std::array<float, 4> v {};
        for (int n = 0; n < jmin (4, (int) m.size()); ++n)
            if (! numberAt (m, n, v[(size_t) n]))
                return;

        const auto lower = address.toLowerCase();
        for (size_t i = 0; i < 3; ++i)
            if (m.size() == 1 && lower == "/scenerotator/" + String (axisNames[i]).toLowerCase())
                setTrackedAngle (i, v[0]);

        if (m.size() == 3 && lower == "/scenerotator/ypr")
            for (size_t i = 0; i < 3; ++i)
                setTrackedAngle (i, v[i]);
    }

    // Normal orientation = IEM SceneRotator / Virtuoso convention. The roll sent this way (e.g. by
    // Bridgehead's IEM profile) is flipped relative to that convention; pitch already matches.
    void setTrackedAngle (size_t axis, float degrees)
    {
        const float value = axis == 2 ? -degrees : degrees;
        noteAngles();
        applyAxis (axis, value);
        lastAngles[axis] = value;
    }

    void noteAngles()
    {
        ++angleMessages;
        lastAngleTime = Time::getMillisecondCounter();
    }

    void applyAxis (size_t i, float rawDegrees)
    {
        applyAxisDegrees (i, invertButtons[i].getToggleState() ? -rawDegrees : rawDegrees);
    }

    // force: set the value even if the cached parameter value already matches. After a plugin state
    // is loaded, the host's cached value can be out of date (the plugin may not report the restored
    // value), so the check would skip the reset and leave the old angle in the plugin.
    void applyAxisDegrees (size_t i, float degrees, bool force = false)
    {
        {
            auto& a = params[i];
            if (a.param == nullptr)
                return;
            float d = degrees;
            const float span = a.high - a.low;
            if (std::abs (span) >= 359.0f)
            {
                // Full-circle parameter (e.g. 0..360 degrees): wrap the angle into its range.
                const float lo = jmin (a.low, a.high);
                d = lo + std::fmod (std::fmod (d - lo, 360.0f) + 360.0f, 360.0f);
            }
            const float norm = jlimit (0.0f, 1.0f, (d - a.low) / span);
            if (force || std::abs (norm - a.param->getValue()) > 1.0e-6f)
                a.param->setValueNotifyingHost (norm);
        }
    }

    void oscBundleReceived (const OSCBundle& bundle) override
    {
        for (auto& element : bundle)
        {
            if (element.isMessage())       oscMessageReceived (element.getMessage());
            else if (element.isBundle())   oscBundleReceived (element.getBundle());
        }
    }

    //==============================================================================
    // Status
    // Reopens the audio device if its stream stopped (power saving, sample rate change by another
    // app, device sleeping or briefly removed). Checked twice per second.
    void audioWatchdog()
    {
        if (! audioInitialised)
            return;

        const auto now = Time::getMillisecondCounter();
        const auto count = engine.getCallbackCount();
        auto* device = deviceManager.getCurrentAudioDevice();

        if (count != lastCallbackCount)
        {
            lastCallbackCount = count;
            lastCallbackTime = now;
            deviceStoppedUnexpectedly = false;
            if (now - audioStartTime > 1000)
                streamWasRunning = true;   // ran on its own for a moment - a real, started stream
            if (recovering && now - lastRestartAttempt > 10000)
            {
                recovering = false;        // stable again after a reconnect
                restartAttempts = 0;
            }
        }

        // Clear the startup crash flag once the app has been running for a while.
        if (! startupCleared && now - startupTime > 8000)
        {
            startupCleared = true;
            cache.setValue ("startupPending", 0);
            cache.saveIfNeeded();
        }

        // A device that is not connected is not retried: it is opened when it appears.
        if (waitingForDevice.isNotEmpty() || settingUpCable)
            return;

        // An ASIO interface that was unplugged: the same, VSH waits until it is back.
        if (auto* direct = dynamic_cast<vsh::DirectDevice*> (device); direct != nullptr && direct->asioStalled() && now - audioStartTime >= 5000)
        {
            const auto name = deviceManager.getAudioDeviceSetup().outputDeviceName;
            deviceManager.closeAudioDevice();
            for (auto* type : deviceManager.getAvailableDeviceTypes())
                if (auto* directType = dynamic_cast<vsh::DirectAudioType*> (type))
                    directType->asioUnplugged (name);
            return;
        }

        const bool error   = engine.takeDeviceError();
        const bool inGrace = now - audioStartTime < 5000;          // device may still be starting
        // A running device that simply delivers nothing (e.g. FlexASIO while no audio is playing) is
        // never touched - it continues by itself when audio starts. Only a device that really stopped
        // (closed by the system, stopped, or reported an error) is reopened.
        const bool deviceStopped = device != nullptr && ! device->isPlaying();
        const bool stalled = streamWasRunning && deviceStopped;
        const bool lost    = device == nullptr && streamWasRunning;
        const bool stillDown = recovering && (device == nullptr || deviceStopped) && now - lastCallbackTime > 4000;

        // Never give up: FlexASIO (and other drivers) deliver nothing while no audio is playing and can
        // only restart once something plays again. Keep retrying quietly; the grace period after each
        // attempt spaces the retries ~5 s apart.
        // Without "Auto-reconnect" nothing is reopened automatically: an unexpected stop is only shown.
        if (! reconnectButton.getToggleState())
        {
            if (! inGrace && (stalled || lost))
            {
                deviceStoppedUnexpectedly = true;
                streamWasRunning = false; // shown once; cleared when audio runs or the device is changed
            }
            return;
        }

        if (inGrace)
            return;
        if (! (stalled || lost || stillDown || (error && streamWasRunning)))
            return;

        lastRestartAttempt = lastReconnectShown = now;
        ++restartAttempts;
        recovering = true;
        streamWasRunning = false;

       #if JUCE_WINDOWS
        deviceManager.flexAsioStart->suppressed = true; // automatic reopen: no start sound
       #endif
        deviceManager.closeAudioDevice();
        deviceManager.restartLastAudioDevice();
        if (deviceManager.getCurrentAudioDevice() == nullptr)
        {
            // Once more from the chosen setup (also one that is not saved yet) - never another device.
            if (auto wanted = wantedDeviceXml())
            {
                setWantedFormat (wanted.get());
                deviceManager.initialise (microphoneDenied ? 0 : 16, 16, wanted.get(), false);
            }
        }
       #if JUCE_WINDOWS
        deviceManager.flexAsioStart->suppressed = false;
       #endif
        audioStartTime = lastCallbackTime = Time::getMillisecondCounter();
        checkFeedback();
    }

    // VSH Direct records a device; if the system plays to another one, nothing arrives. Checked
    // every two seconds: routingRecorded is set (with the system's output) only on a mismatch.
    void updateRouting()
    {
        routingSystemOutput = {};
        routingRecorded = {};
        auto xml = savedDevicesNotOpened() ? settings->getXmlValue ("audioDevice") : wantedDeviceXml();
        if (xml == nullptr || xml->getStringAttribute ("deviceType") != vsh::DirectAudioType::name)
            return;
        auto recorded = xml->getStringAttribute ("audioInputDeviceName");
       #if JUCE_WINDOWS
        if (! recorded.endsWith (vsh::LoopbackDevice::suffix))
            return; // a real input (microphone, interface): not about the system's output
        recorded = recorded.dropLastCharacters ((int) strlen (vsh::LoopbackDevice::suffix));
       #endif
        if (recorded.isEmpty() || sysvol::hearsDefaultOutput (recorded.toStdString()))
            return;
        routingSystemOutput = String::fromUTF8 (sysvol::defaultOutputName().c_str());
        routingRecorded = recorded;
    }

    String routingHint() const
    {
        if (routingRecorded.isEmpty())
            return {};
       #if JUCE_MAC
        const String system ("macOS");
       #else
        const String system ("Windows");
       #endif
        return system + " plays to " + (routingSystemOutput.isNotEmpty() ? routingSystemOutput : String ("another device"))
             + ", not to " + routingRecorded + ".";
    }

    void timerCallback() override
    {
        audioWatchdog();
        // A plugin may still adjust its state in the first moments after loading (changes in that
        // time don't count, see audioProcessorParameterChanged): then take its state as the
        // saved one, unless something was changed since.
        if (plugin != nullptr && ! pluginBaselineSettled && Time::getMillisecondCounter() - pluginLoadedTime > 2500)
        {
            pluginBaselineSettled = true;
            if (! pluginTouched && dynamic_cast<builtin::Surround*> (plugin.get()) == nullptr)
                pluginBaseline = pluginStateNow();
        }
        updateStateDisplay();
        const auto now = Time::getMillisecondCounter();
        if (now - lastRoutingCheck > 2000)
        {
            lastRoutingCheck = now;
            updateRouting();
            updateInputFormat();
            publishStatus();
            if (trackingButton.getToggleState() && ! oscConnected)
                oscConnected = receiver.connect (currentPort);      // the program that used the port may be gone
            // Are stopped ASIO interfaces back? (While one is wanted, or a list of them may be open.)
            for (int i = dialogs.size(); --i >= 0;)
                if (dialogs.getReference (i) == nullptr)
                    dialogs.remove (i);             // closed meanwhile
            if (waitingForDevice.isNotEmpty() || ! dialogs.isEmpty())
                for (auto* type : deviceManager.getAvailableDeviceTypes())
                    if (auto* direct = dynamic_cast<vsh::DirectAudioType*> (type))
                        direct->checkAsio (true);
        }
        const int rate = (int) (angleMessages - lastCountedAngles) * 2;
        lastCountedAngles = angleMessages;
        const bool receivingAngles = now - lastAngleTime < 1000;
        const bool receivingAnything = messagesReceived != lastCountedMessages;
        lastCountedMessages = messagesReceived;
        const bool trackingNeeded = trackingButton.getToggleState() && plugin != nullptr
                                    && speakerSimButton.getToggleState();

        Colour c = green;
        String status, detail;

        if (safeMode && (plugin == nullptr || savedDevicesNotOpened()))
        {
            c = amber; status = "Safe start - the last start did not complete";
            detail = "The saved audio device and plugin were not opened. Choose the save state again to load them - your settings are kept.";
        }
        else if (recovering && restartAttempts >= 2 && now - lastCallbackTime > 4000)
        {
            c = amber; status = "Waiting for the audio device...";
            detail = "The audio device stopped. Retrying automatically - for FlexASIO, start playing something.";
        }
        else if (recovering && now - lastCallbackTime > 1000)
        {
            c = amber; status = "Reconnecting audio device...";
            detail = "The audio stream stopped (e.g. power saving or a sample rate change). Retrying automatically.";
        }
        else if (lastReconnectShown != 0 && now - lastReconnectShown < 10000)
        {
            c = amber; status = "Audio device reconnected";
            detail = "The audio device had stopped and was reopened automatically.";
        }
        else if (microphoneDenied)
        {
            c = red; status = "No access to audio input";
            detail = "Allow it in System Settings > Privacy & Security > Microphone > Virtual Surround Host, then restart.";
        }
        else if (waitingForDevice.isNotEmpty())
        {
            c = amber; status = vsh::DirectAudioType::isStopped (waitingForDevice) ? waitingForDevice + " (STOPPED)" : "Waiting for: " + waitingForDevice;
            detail = vsh::DirectAudioType::isStopped (waitingForDevice)
                       ? "The interface is not connected, or another program uses it. It is opened automatically as soon as it is back."
                       : "Connect the device - it is opened automatically. No other device is used meanwhile.";
        }
        else if (formatRefused)
        {
            // What was chosen did not happen, and how to do it by hand (see chooseFormat).
            c = amber; status = "The system did not set the cable to " + String (formatNames[jlimit (0, 2, settings->getIntValue ("formatChoice", 3) - 1)]);
           #if JUCE_MAC
            detail = "Please do it in Audio MIDI Setup > Configure Speakers. Until then extra channels are mixed in.";
           #else
            detail = "Please do it in the Windows sound settings > Configure. Until then extra channels are mixed in.";
           #endif
        }
        else if (deviceStoppedUnexpectedly)
        {
            c = red; status = "Audio device stopped";
            detail = "Click \"Audio settings...\" to reconnect, or turn on \"Auto-reconnect audio device\".";
        }
        else if (deviceManager.getCurrentAudioDevice() == nullptr)
        {
            c = red; status = "No audio device"; detail = "Click \"Audio settings...\" and choose your input and output.";
        }
        else if (feedbackRisk)
        {
            c = red; status = "Output muted: input and output are the same loopback device";
            detail = "In \"Audio settings...\" choose your headphones or interface as output.";
        }
        else if (inputMuted)
        {
            c = red; status = "Input muted (feedback protection)";
            detail = "The audio devices differ from the save state. Check them in \"Audio settings\" and untick \"Mute audio input\".";
        }
        else if (routingRecorded.isNotEmpty())
        {
            c = amber; status = routingTitle();
            detail = routingDetail();
        }
        else if (plugin == nullptr && lastError.isNotEmpty())
        {
            c = amber; status = "Plugin not loaded";
            detail = lastError;
        }
        else if (trackingNeeded && ! oscConnected)
        {
            c = red; status = "Port " + String (currentPort) + " is in use";
            detail = "Close other programs listening on this port (e.g. a standalone renderer with OSC head tracking).";
        }
        else if (trackingNeeded && mappedAxes() == 0)
        {
            c = amber; status = "Choose the plugin parameters for Yaw, Pitch and Roll";
        }
        else if (trackingNeeded && ! receivingAngles && receivingAnything)
        {
            c = amber; status = "Receiving " + lastAddress + " - but no yaw/pitch/roll";
            detail = "Send the IEM SceneRotator yaw/pitch/roll format (e.g. Bridgehead profile \"IEM Scene Rotator YPR\").";
        }
        else if (trackingNeeded && ! receivingAngles)
        {
            c = amber; status = "No head tracking data on port " + String (currentPort);
            detail = "Start your head tracker app (e.g. Bridgehead, profile \"IEM Scene Rotator YPR\"), or turn head tracking off.";
        }
        else if (pluginScan != nullptr && scanningPluginName.isNotEmpty())
        {
            status = "Scanning plugins... " + String (roundToInt (scanProgress * 100.0f)) + " %";
            detail = scanningPluginName;
        }
        else
        {
            // All good: show what cannot be read anywhere else.
            const String sep = String::fromUTF8 ("  \xc2\xb7  "), arrow = String::fromUTF8 ("  \xe2\x86\x92  ");
            auto* device = deviceManager.getCurrentAudioDevice();
            const double sr = device->getCurrentSampleRate();
            const int block = device->getCurrentBufferSizeSamples();
            int latency = block + device->getInputLatencyInSamples() + device->getOutputLatencyInSamples();
            if (plugin != nullptr && speakerSimButton.getToggleState())
                latency += plugin->getLatencySamples();
            status = (std::fmod (sr, 1000.0) == 0.0 ? String ((int) (sr / 1000.0)) : String (sr / 1000.0, 1)) + " kHz" + sep
                   + (plugin != nullptr ? activeLayout : String (device->getActiveInputChannels().countNumberOfSetBits()) + " ch")
                   + sep + String (sr > 0 ? 1000.0 * latency / sr : 0.0, 1) + " ms";

            AudioDeviceManager::AudioDeviceSetup setup;
            deviceManager.getAudioDeviceSetup (setup);
            String route = setup.inputDeviceName == setup.outputDeviceName || setup.inputDeviceName.isEmpty()
                         ? device->getName() : setup.inputDeviceName + arrow + setup.outputDeviceName;
            ignoreUnused (route);
            detail = (trackingNeeded ? "Head tracker " + String (rate) + "/s, " : String()) + "buffer " + String (block);
            statusLabel.setTooltip ("Sample rate, input format and delay from the input to your headphones");
            if (trackingNeeded && now - pluginLoadedTime < 20000)
                detail = "Turn off the plugin's own head tracking input (e.g. Virtuoso: Manual).";
        }

        {
            AudioDeviceManager::AudioDeviceSetup shown;
            deviceManager.getAudioDeviceSetup (shown);
            const bool open = deviceManager.getCurrentAudioDevice() != nullptr && ! savedDevicesNotOpened();
            const String in = open ? (shown.inputDeviceName.isNotEmpty() ? shown.inputDeviceName : String()).replace (" [Loopback]", "") : String();
            const String out = open ? shown.outputDeviceName : String();
            if (in != shownInput || out != shownOutput)
            {
                shownInput = in;
                shownOutput = out;
                resized();
            }
        }

        updateDeviceLines();
        statusDot.colour = c;
        statusDot.repaint();
        statusLabel.setText (status, dontSendNotification);
        detailLabel.setText (detail, dontSendNotification);

        // So does a missing device, e.g. after a safe start.
        const bool safeDevices = savedDevicesNotOpened();
        const auto waitingFor = safeDevices ? savedDevicesMissing().joinIntoString (", ") : waitingForDevice;
        const bool waiting = waitingFor.isNotEmpty() && (safeDevices || ! status.contains (waitingFor));
        if (waiting)
        {
            waitingDot.colour = amber;
            waitingDot.repaint();
            waitingLabel.setText ("Waiting for: " + waitingFor, dontSendNotification);
            waitingLabel.setTooltip (waitingFor);
            waitingDetail.setText (safeDevices ? "Connect the device and choose the save state again."
                                               : "Connect the device - it is opened automatically.", dontSendNotification);
        }
        if (waiting != waitingShown)
        {
            waitingShown = waiting;
            waitingDot.setVisible (waiting);
            waitingLabel.setVisible (waiting);
            waitingDetail.setVisible (waiting);
            resized();
        }

        // The system output hint gets its own line (own dot) when another message is shown above.
        const bool second = routingRecorded.isNotEmpty() && status != routingTitle();
        if (second)
        {
            statusDot2.colour = amber;
            statusDot2.repaint();
            statusLabel2.setText (routingTitle(), dontSendNotification);
            detailLabel2.setText (routingDetail(), dontSendNotification);
        }
        if (second != secondStatusShown)
        {
            secondStatusShown = second;
            statusDot2.setVisible (second);
            statusLabel2.setVisible (second);
            detailLabel2.setVisible (second);
            resized();
        }
    }

    // Safe start: the system's devices are open, not those of the save state (until others are chosen).
    bool savedDevicesNotOpened()
    {
        return safeMode && settings->containsKey ("audioDevice") && deviceManager.createStateXml() == nullptr;
    }

    // Safe start: the devices of the save state that are not there. (Whether an ASIO interface is
    // connected is not known here: that would mean opening its driver.)
    StringArray savedDevicesMissing()
    {
        StringArray missing;
        auto xml = settings->getXmlValue ("audioDevice");
        if (xml == nullptr)
            return missing;
        for (auto* type : deviceManager.getAvailableDeviceTypes())
            if (type->getTypeName() == xml->getStringAttribute ("deviceType"))
                for (const bool isInput : { true, false })
                {
                    const auto name = xml->getStringAttribute (isInput ? "audioInputDeviceName" : "audioOutputDeviceName");
                    if (name.isNotEmpty() && ! type->getDeviceNames (isInput).contains (name))
                        missing.addIfNotAlreadyThere (name.replace (" [Loopback]", ""));
                }
        return missing;
    }

    // "Input: ..." and "Output: ..." below the status, as plain information. Each only while its own
    // device is set up right: what is missing or wrong is said by the status above, and nothing here contradicts it.
    void updateDeviceLines()
    {
        if (savedDevicesNotOpened())
        {
            // The devices of the save state, looked at without opening them.
            auto xml = settings->getXmlValue ("audioDevice");
            const auto in  = xml != nullptr ? xml->getStringAttribute ("audioInputDeviceName") : String();
            const auto out = xml != nullptr ? xml->getStringAttribute ("audioOutputDeviceName") : String();
            const auto connected = [&] (const String& name, bool isInput)
            {
                if (name.isNotEmpty())
                    for (auto* type : deviceManager.getAvailableDeviceTypes())
                        if (type->getTypeName() == xml->getStringAttribute ("deviceType"))
                        {
                            if (auto* direct = dynamic_cast<vsh::DirectAudioType*> (type))
                                return direct->isConnected (name, isInput);
                            return type->getDeviceNames (isInput).contains (name);
                        }
                return false;
            };
            showDeviceLines (in, connected (in, true) && ! microphoneDenied && routingRecorded.isEmpty(),
                             out, connected (out, false) && ! sameLoopback (in, out));
            return;
        }

        // Only devices that were chosen (save state or Audio settings). With standard settings, the system's devices are open: nobody chose them, so they are not shown as if they were right.
        String in, out;
        const bool chosen = audioSettingsOpened || (! safeMode && settings->containsKey ("audioDevice"));
        if (auto xml = wantedDeviceXml(); xml != nullptr && chosen)
        {
            in  = xml->getStringAttribute ("audioInputDeviceName");
            out = xml->getStringAttribute ("audioOutputDeviceName");
        }
        StringArray missingOuts, missingIns;
        missingWantedDevices (&missingOuts, &missingIns);
        // While one device is missing, neither is open: that says nothing about the other one.
        // A device that is just being reopened, or stopped, is still the right one.
        auto* device = deviceManager.getCurrentAudioDevice();
        const auto setup = deviceManager.getAudioDeviceSetup();
        const bool others = device != nullptr && dynamic_cast<vsh::PlaceholderDevice*> (device) == nullptr
                            && (setup.inputDeviceName != in || setup.outputDeviceName != out);  // the system switched
        const bool usable = ! others && (! missingOuts.isEmpty() || ! missingIns.isEmpty() || device != nullptr
                                         || recovering || deviceStoppedUnexpectedly);
        const bool inputRight = usable && in.isNotEmpty() && ! missingIns.contains (in)
                                && ! microphoneDenied && ! inputMuted && routingRecorded.isEmpty();
        const bool outputRight = usable && out.isNotEmpty() && ! missingOuts.contains (out) && ! feedbackRisk;

        showDeviceLines (in, inputRight, out, outputRight);
    }

    void showDeviceLines (const String& in, bool inputRight, const String& out, bool outputRight)
    {
        bool changed = false;
        const auto show = [&changed] (Label& label, bool right, const String& text)
        {
            label.setText (text, dontSendNotification);
            label.setTooltip (text);    // long names are cut off
            changed = changed || label.isVisible() != right;
            label.setVisible (right);
        };
        show (inputLine, inputRight, "Input: " + in.replace (" [Loopback]", ""));
        show (outputLine, outputRight, "Output: " + out);
        if (changed)
            resized();
    }

    String routingTitle() const   { return "No sound from " + routingRecorded; }
    String routingDetail() const  { return routingHint() + " Choose it as output in the system sound settings."; }

    //==============================================================================
    //==============================================================================
    // Input channel routing: which device input feeds each plugin input channel.
    void loadInputMap()
    {
        inputMap.clear();
        auto tokens = StringArray::fromTokens (settings->getValue ("inputMap"), ",", {});
        if (tokens.isEmpty() && settings->getBoolValue ("swapSurrounds", false))
            tokens = StringArray::fromTokens (swapSideRear, ",", {}); // from the old swap option
       #if JUCE_WINDOWS
        // Standard settings on Windows: it sends 7.1 as L R C LFE back back side side, most plugins
        // want side before back. A stored routing (also 1:1, stored as "") is kept as it is.
        if (! settings->containsKey ("inputMap") && ! settings->containsKey ("swapSurrounds"))
            tokens = StringArray::fromTokens (swapSideRear, ",", {});
       #endif
        for (auto& t : tokens)
            inputMap.push_back (t.trim().getIntValue());
        applyInputMap();
    }

    int sourceFor (int pluginChannel) const
    {
        return pluginChannel < (int) inputMap.size() ? inputMap[(size_t) pluginChannel] : pluginChannel;
    }

    // The standard and the swapped routing sort the four surround channels of 7.1. A cable set up for
    // 5.1 or stereo has no such channels: there everything goes straight through.
    int effectiveSource (int pluginChannel) const
    {
        const bool noRearPair = detectedSpeakers == 2 || detectedSpeakers == 6;
        if (! noRearPair)
            return sourceFor (pluginChannel);
        if (routingMode != "custom")
            return pluginChannel;
        // The shown number counts: with 5.1, channel 5 is the fifth one that arrives.
        const int shown = shownChannel (sourceFor (pluginChannel));
        return shown < detectedSpeakers ? shown : sourceFor (pluginChannel);
    }

    // The format chosen in the list (1 = stereo, 2 = 5.1, 3 = 7.1): the cable is set up for it in the system,
    // so there is only one format and nothing has to be mixed. If the system refuses, VSH mixes down itself.
    void chooseFormat (int choice)
    {
        settings->setValue ("formatChoice", choice);
        const int want = choice == 1 ? 2 : choice == 2 ? 6 : 8;
        formatRefused = false;
        if (detectedSpeakers <= 0 || want == detectedSpeakers)
        {
            applyLayout();
            resized();
            return;
        }
        auto name = deviceManager.getAudioDeviceSetup().inputDeviceName;
       #if JUCE_WINDOWS
        if (name.endsWith (vsh::LoopbackDevice::suffix))
            name = name.dropLastCharacters ((int) strlen (vsh::LoopbackDevice::suffix));
       #endif
        settingUpCable = true;
        deviceManager.closeAudioDevice();       // nothing of the old format is left
        const bool ok = cablesetup::set (name.toStdString(), want);
        Timer::callAfterDelay (600, [safe = SafePointer<MainComponent> (this), ok, want]
        {
            if (safe == nullptr)
                return;
            safe->settingUpCable = false;
            safe->deviceManager.restartLastAudioDevice();
            safe->detectedSpeakers = -1;
            safe->updateInputFormat();
            // (not open yet, an ASIO interface is looked for first: see updateInputFormat)
            safe->formatRefused = ! ok || (safe->detectedSpeakers > 0 && safe->detectedSpeakers != want);
            safe->applyLayout();
            safe->resized();
        });
    }

    // The input format follows the speaker setup of the recorded device (e.g. Hi-Fi Cable, BlackHole).
    // The list in VSH decides how much of it is played.
    void updateInputFormat()
    {
        if (settingUpCable)
            return;
        auto* device = deviceManager.getCurrentAudioDevice();
        if (device == nullptr || dynamic_cast<vsh::PlaceholderDevice*> (device) != nullptr)
            return; // not connected: keep what it was
        // The recorded device was switched to another format (by Sidebar or in the sound settings): opened
        // again from scratch, so nothing of the old format is left.
        if (auto* direct = dynamic_cast<vsh::DirectDevice*> (device); direct != nullptr && direct->sourceChanged())
        {
            deviceManager.closeAudioDevice();
            deviceManager.restartLastAudioDevice();
            device = deviceManager.getCurrentAudioDevice();
            detectedSpeakers = -1;      // sets up the channels again as well
            if (device == nullptr || dynamic_cast<vsh::PlaceholderDevice*> (device) != nullptr)
                return;
        }
        AudioDeviceManager::AudioDeviceSetup setup;
        deviceManager.getAudioDeviceSetup (setup);
       #if JUCE_WINDOWS
        // The headphones play in stereo: a device that is set up for 5.1 or 7.1 (by Sidebar, for example) is set back
        // to two channels. Once for each choice; not if another pair of outputs is used.
        if (deviceManager.getCurrentAudioDeviceType() == vsh::DirectAudioType::name && ! vsh::DirectAudioType::isAsioName (setup.outputDeviceName)
            && setup.outputDeviceName != stereoSetFor)
        {
            stereoSetFor = setup.outputDeviceName;
            const int speakers = speakersetup::of (setup.outputDeviceName.toStdString());
            if ((speakers == 6 || speakers == 8) && setup.outputChannels.getHighestBit() < 2)
            {
                settingUpCable = true;
                deviceManager.closeAudioDevice();
                cablesetup::set (setup.outputDeviceName.toStdString(), 2);
                Timer::callAfterDelay (600, [safe = SafePointer<MainComponent> (this)]
                {
                    if (safe == nullptr)
                        return;
                    safe->settingUpCable = false;
                    safe->deviceManager.restartLastAudioDevice();
                    safe->detectedSpeakers = -1;
                    safe->updateInputFormat();
                });
                return;
            }
        }
       #endif
        int found = 0;
        if (deviceManager.getCurrentAudioDeviceType() == vsh::DirectAudioType::name)
        {
            auto name = setup.inputDeviceName;
           #if JUCE_WINDOWS
            const bool playback = name.endsWith (vsh::LoopbackDevice::suffix);
            name = playback ? name.dropLastCharacters ((int) strlen (vsh::LoopbackDevice::suffix)) : String();
           #endif
            if (name.isNotEmpty())
                found = speakersetup::of (name.toStdString());
        }
        if (layoutForSpeakers (found) < 0)
            found = 0;
        if (found == detectedSpeakers)
            return;
        if (detectedSpeakers >= 0)
            formatRefused = false;      // changed in the system: that counts
        detectedSpeakers = found;
        if (const int choice = settings->getIntValue ("formatChoice", 0); found == (choice == 1 ? 2 : choice == 2 ? 6 : choice == 3 ? 8 : -1))
            formatRefused = false;

        // All channels of the format have to be recorded (after 5.1, the last two of 7.1 were off).
        if (found > 0 && setup.inputChannels.countNumberOfSetBits() < found && device->getInputChannelNames().size() >= found)
        {
            setup.useDefaultInputChannels = false;
            setup.inputChannels.setRange (0, found, true);
            // The system's devices of a safe start stay "not chosen".
            deviceManager.setAudioDeviceSetup (setup, ! savedDevicesNotOpened());
        }
        applyLayout();
        resized();
    }

    void setSource (int pluginChannel, int deviceChannel)
    {
        while ((int) inputMap.size() <= pluginChannel)
            inputMap.push_back ((int) inputMap.size());
        inputMap[(size_t) pluginChannel] = deviceChannel;
        applyInputMap();
    }

    void applyInputMap()
    {
        // Drop trailing identity entries so a plain 1:1 routing is stored as "".
        while (! inputMap.empty() && inputMap.back() == (int) inputMap.size() - 1)
            inputMap.pop_back();

        StringArray tokens;
        for (auto v : inputMap)
            tokens.add (String (v));
        settings->setValue ("inputMap", tokens.joinIntoString (","));
        settings->removeValue ("swapSurrounds");

        for (int ch = 0; ch < HostEngine::maxChannels; ++ch)
            engine.setInputSource (ch, effectiveSource (ch));

        const auto stored = tokens.joinIntoString (",");
        routingMode = stored == standardRouting ? "standard" : stored == swappedRouting ? "swapped" : "custom";
        channelsButton.setButtonText (routingMode == "standard" ? "Channels: Standard"
                                      : routingMode == "swapped" ? "Channels: Side/Rear swapped"
                                                                 : "Channels: Custom");
        applyFold();
        publishStatus();
    }

    // See writeStatus: the routing and the device whose audio VSH records (for VSH Direct's
    // loopback the playback device, as Live Meter names it).
    void publishStatus()
    {
        String recorded;
        if (deviceManager.getCurrentAudioDevice() != nullptr)
            recorded = deviceManager.getAudioDeviceSetup().inputDeviceName;
        if (recorded.isEmpty())
            if (auto xml = wantedDeviceXml())
                recorded = xml->getStringAttribute ("audioInputDeviceName");
       #if JUCE_WINDOWS
        if (recorded.endsWith (vsh::LoopbackDevice::suffix))
            recorded = recorded.dropLastCharacters ((int) strlen (vsh::LoopbackDevice::suffix));
       #endif
        // Where it plays to (nothing while the device is missing).
        String output;
        if (auto* device = deviceManager.getCurrentAudioDevice(); device != nullptr && dynamic_cast<vsh::PlaceholderDevice*> (device) == nullptr)
            output = deviceManager.getAudioDeviceSetup().outputDeviceName.trim();
        writeStatus (routingMode, recorded.trim(), output);
    }

    // Input channels of the plugin, or of the chosen input layout when no plugin is loaded.
    StringArray pluginChannelNames() const
    {
        StringArray names;
        AudioChannelSet layout;
        if (plugin != nullptr && plugin->getBusCount (true) > 0)
            layout = plugin->getBus (true, 0)->getCurrentLayout();
        else
            layout = inputLayouts()[(size_t) activeInputLayout()].set;
        for (int i = 0; i < layout.size(); ++i)
            names.add (AudioChannelSet::getAbbreviatedChannelTypeName (layout.getTypeOfChannel (i)));
        return names;
    }

    StringArray deviceInputNames() const
    {
        StringArray names;
        if (auto* device = deviceManager.getCurrentAudioDevice())
        {
            const auto all = device->getInputChannelNames();
            const auto active = device->getActiveInputChannels();
            for (int i = 0; i < all.size(); ++i)
                if (active[i])
                    names.add (all[i]);
        }
        return names;
    }

    class RoutingComponent : public Component
    {
    public:
        explicit RoutingComponent (MainComponent& o) : owner (o)
        {
            const auto channels = owner.pluginChannelNames();
            const auto inputs = owner.deviceInputNames();

            addAndMakeVisible (title);
            title.setText (channels.isEmpty() ? "Load a plugin first." : "Plugin input  <-  audio device input",
                           dontSendNotification);

            for (int ch = 0; ch < channels.size(); ++ch)
            {
                auto* label = rows.add (new Label ({}, channels[ch]));
                addAndMakeVisible (label);
                auto* box = boxes.add (new ComboBox());
                box->addItem ("Off", 1);
                const int count = jmax (inputs.size(), channels.size(), 8);
                const bool straight = owner.detectedSpeakers == 2 || owner.detectedSpeakers == 6; // see effectiveSource
                for (int number = 0; number < count; ++number)
                {
                    const int i = shownChannel (number), device = straight ? number : i;
                    // A cable's own names ("IN 4") only repeat the number, in the order of the system.
                    const auto name = device < inputs.size() && ! inputs[device].startsWith ("IN ") ? " - " + inputs[device] : String();
                    box->addItem (String (number + 1) + name + (device < inputs.size() ? "" : " (not active)"), i + 2);
                }
                box->setSelectedId (owner.sourceFor (ch) + 2, dontSendNotification);
                box->onChange = [this, ch, box] { owner.setSource (ch, box->getSelectedId() - 2); };
                addAndMakeVisible (box);
            }

            for (auto* b : { &resetButton, &swapButton })
                addAndMakeVisible (b);
            resetButton.onClick = [this] { applyPreset (preset (standardRouting)); };
            swapButton.onClick  = [this] { applyPreset (preset (swappedRouting)); };

            setSize (460, 70 + channels.size() * 30 + 50);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (14);
            title.setBounds (r.removeFromTop (28));
            for (int i = 0; i < rows.size(); ++i)
            {
                auto row = r.removeFromTop (30).reduced (0, 2);
                rows[i]->setBounds (row.removeFromLeft (70));
                boxes[i]->setBounds (row);
            }
            r.removeFromTop (12);
            auto buttons = r.removeFromTop (28);
            resetButton.setBounds (buttons.removeFromLeft (120));
            buttons.removeFromLeft (10);
            swapButton.setBounds (buttons.removeFromLeft (160));
        }

    private:
        static std::vector<int> preset (const char* routing)
        {
            std::vector<int> map;
            for (auto& t : StringArray::fromTokens (routing, ",", {}))
                map.push_back (t.getIntValue());
            return map;
        }

        void applyPreset (std::vector<int> map)
        {
            // All eight, also those a 5.1 plugin or cable has no row for.
            owner.inputMap = std::move (map);
            owner.applyInputMap();
            for (int ch = 0; ch < boxes.size(); ++ch)
                boxes[ch]->setSelectedId (owner.sourceFor (ch) + 2, dontSendNotification);
        }

        MainComponent& owner;
        Label title;
        OwnedArray<Label> rows;
        OwnedArray<ComboBox> boxes;
        TextButton resetButton { "Standard" }, swapButton { "Side/Rear swapped" };
    };

    void showChannelRouting()
    {
        DialogWindow::LaunchOptions o;
        o.content.setOwned (new RoutingComponent (*this));
        o.dialogTitle = "Input channels";
        o.dialogBackgroundColour = panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;
        dialogs.add (o.launchAsync());
    }

    //==============================================================================
    // AutoEQ: one headphone correction per save state, filled from the AutoEq database (needs
    // internet only to search) or from a file.
    String eqName() const        { return settings->getValue ("eq.name"); }
    EqProfile eqProfile() const  { return parseAutoEq (settings->getValue ("eq.text")); }

    void applyAutoEq()
    {
        const auto profile = eqProfile();
        // Without a profile there is nothing to switch on: the switch is off and greyed out.
        autoEqButton.setEnabled (! profile.isEmpty());
        if (profile.isEmpty() && autoEqButton.getToggleState())
        {
            autoEqButton.setToggleState (false, dontSendNotification);
            settings->setValue ("autoeqEnabled", false);
        }
        engine.getHeadphoneEq().setProfile (profile, autoEqButton.getToggleState());
        autoEqNameLabel.setText (profile.isEmpty() ? String ("No headphones chosen") : eqName(), dontSendNotification);
        autoEqNameLabel.setColour (Label::textColourId, profile.isEmpty() ? ui::secondary : ui::label);
        autoEqNameLabel.setTooltip (profile.isEmpty() ? "No headphone correction chosen - click \"Choose...\"."
                                                      : eqName() + ": " + String ((int) profile.bands.size())
                                                            + " filters, preamp " + String (profile.preampDb, 1) + " dB");
    }

    void storeEq (const String& name, const String& text)
    {
        settings->setValue ("eq.name", name);
        settings->setValue ("eq.text", text);
        applyAutoEq();
        notifyHeadphoneWindow();
    }

    void clearEq()
    {
        settings->removeValue ("eq.name");
        settings->removeValue ("eq.text");
        applyAutoEq();
        notifyHeadphoneWindow();
    }

    // Window with the correction's name, the curve, database search and file import.
    class HeadphoneWindow : public Component
    {
    public:
        explicit HeadphoneWindow (MainComponent& o) : owner (o)
        {
            addAndMakeVisible (nameLabel);
            nameLabel.setFont (FontOptions (15.0f, Font::bold));
            addAndMakeVisible (curve);
            addAndMakeVisible (info);
            info.setColour (Label::textColourId, Colours::lightgrey);
            for (auto* b : { &findButton, &importButton, &clearButton })
                addAndMakeVisible (b);
            findButton.onClick   = [this] { owner.showAutoEqSearch(); };
            importButton.onClick = [this] { importFile(); };
            clearButton.onClick  = [this] { owner.clearEq(); };
            addAndMakeVisible (hint);
            hint.setColour (Label::textColourId, Colours::grey);
            hint.setText ("Import: AutoEq \"ParametricEQ.txt\" (from autoeq.app or GitHub, same format as Equalizer APO).",
                          dontSendNotification);
            setSize (640, 460);
            refresh();
        }

        void refresh()
        {
            const auto profile = owner.eqProfile();
            nameLabel.setText (profile.isEmpty() ? String ("No headphone correction chosen") : owner.eqName(),
                               dontSendNotification);
            curve.setProfile (profile);
            info.setText (profile.bands.empty() ? String ("Find your headphones in the database or import a file. "
                                                          "Saved with the save state.")
                                                : String ((int) profile.bands.size()) + " filters, preamp "
                                                      + String (profile.preampDb, 1) + " dB (keeps the level safe)",
                          dontSendNotification);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            nameLabel.setBounds (r.removeFromTop (28));
            r.removeFromTop (10);
            auto buttons = r.removeFromBottom (28);
            findButton.setBounds (buttons.removeFromLeft (200));
            buttons.removeFromLeft (8);
            importButton.setBounds (buttons.removeFromLeft (150));
            clearButton.setBounds (buttons.removeFromRight (110));
            r.removeFromBottom (6);
            hint.setBounds (r.removeFromBottom (20));
            info.setBounds (r.removeFromBottom (22));
            r.removeFromBottom (6);
            curve.setBounds (r);
        }

    private:
        void importFile()
        {
            chooser = std::make_unique<FileChooser> ("Import an AutoEq ParametricEQ.txt",
                                                     File::getSpecialLocation (File::userHomeDirectory), "*.txt");
            Component::SafePointer<HeadphoneWindow> safe (this);
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                  [safe] (const FileChooser& fc)
                                  {
                                      const auto file = fc.getResult();
                                      if (safe == nullptr || ! file.existsAsFile())
                                          return;
                                      const auto text = file.loadFileAsString();
                                      if (parseAutoEq (text).bands.empty())
                                      {
                                          safe->info.setText ("No EQ filters found in " + file.getFileName()
                                                                  + " - expected an AutoEq ParametricEQ.txt.", dontSendNotification);
                                          return;
                                      }
                                      auto name = file.getFileNameWithoutExtension();
                                      name = name.endsWithIgnoreCase (" ParametricEQ") ? name.dropLastCharacters (13) : name;
                                      safe->owner.storeEq (name + " (imported)", text);
                                  });
        }

        MainComponent& owner;
        Label nameLabel;
        EqCurve curve;
        Label info, hint;
        TextButton findButton { "Find in database..." }, importButton { "Import file..." }, clearButton { "Remove" };
        std::unique_ptr<FileChooser> chooser;
    };

    Component::SafePointer<HeadphoneWindow> headphoneWindow;

    void notifyHeadphoneWindow()
    {
        if (headphoneWindow != nullptr)
            headphoneWindow->refresh();
    }

    void showHeadphoneWindow()
    {
        auto* content = new HeadphoneWindow (*this);
        headphoneWindow = content;
        DialogWindow::LaunchOptions o;
        o.content.setOwned (content);
        o.dialogTitle = "Headphone correction";
        o.dialogBackgroundColour = panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;
        dialogs.add (o.launchAsync());
    }

    // The headphone lists downloaded in this session (they are also saved on disk, see AutoEqData.h).
    static String& autoEqIndexCache (bool all)
    {
        static String recommended, index;
        return all ? index : recommended;
    }

    struct AutoEqEntry { String name, source, path; };

    // Recommended list (results/README.md): "- [Name](./source/rig/Name%20Encoded)"
    // Full index (results/INDEX.md):        "- [Name](./source/rig/Name%20Encoded) by Source on Rig"
    static std::vector<AutoEqEntry> parseAutoEqIndex (const String& text)
    {
        std::vector<AutoEqEntry> entries;
        for (auto line : StringArray::fromLines (text))
        {
            line = line.trimEnd();
            if (! line.startsWith ("- [") || ! line.contains ("](./"))
                continue;
            AutoEqEntry e;
            e.name = line.fromFirstOccurrenceOf ("- [", false, false).upToFirstOccurrenceOf ("](./", false, false);
            const auto rest = line.fromFirstOccurrenceOf ("](./", false, false);
            if (rest.contains (") by "))
            {
                e.path   = rest.upToLastOccurrenceOf (") by ", false, false);
                e.source = rest.fromLastOccurrenceOf (") by ", false, false).trim();
            }
            else
            {
                if (! rest.endsWith (")"))
                    continue;
                e.path   = rest.dropLastCharacters (1);
                e.source = URL::removeEscapeChars (e.path.upToFirstOccurrenceOf ("/", false, false));
            }
            if (e.name.isNotEmpty() && e.path.isNotEmpty())
                entries.push_back (e);
        }
        return entries;
    }

    static String downloadText (const String& url)
    {
        auto options = URL::InputStreamOptions (URL::ParameterHandling::inAddress).withConnectionTimeoutMs (15000);
        if (auto stream = URL (url).createInputStream (options))
            return stream->readEntireStreamAsString();
        return {};
    }

    class AutoEqSearch : public Component, private ListBoxModel
    {
    public:
        explicit AutoEqSearch (MainComponent& o) : owner (o)
        {
            addAndMakeVisible (searchBox);
            searchBox.setTextToShowWhenEmpty ("Search headphones, e.g. ATH-M50x", Colours::grey);
            searchBox.onTextChange = [this] { filter(); };
            addAndMakeVisible (list);
            list.setModel (this);
            list.setRowHeight (24);
            addAndMakeVisible (status);
            status.setColour (Label::textColourId, Colours::lightgrey);
            addAndMakeVisible (useButton);
            useButton.setTooltip ("Use the selected headphone's correction (saved with the save state).");
            useButton.onClick = [this] { useSelected(); };
            addAndMakeVisible (refreshButton);
            refreshButton.onClick = [this] { loadIndex (true); };
            addAndMakeVisible (showAllButton);
            showAllButton.setButtonText ("Show all measurements");
            showAllButton.setTooltip ("Off: one recommended measurement per headphone. On: every source (oratory1990, crinacle, Rtings ...).");
            showAllButton.onClick = [this] { loadIndex (false); };
            setSize (620, 540);
            loadIndex (false);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            searchBox.setBounds (r.removeFromTop (28));
            r.removeFromTop (6);
            showAllButton.setBounds (r.removeFromTop (24).withWidth (240));
            r.removeFromTop (4);
            auto bottom = r.removeFromBottom (28);
            useButton.setBounds (bottom.removeFromLeft (220));
            refreshButton.setBounds (bottom.removeFromRight (110));
            r.removeFromBottom (6);
            status.setBounds (r.removeFromBottom (22));
            list.setBounds (r);
        }

    private:
        int getNumRows() override { return (int) shown.size(); }

        void paintListBoxItem (int row, Graphics& g, int width, int height, bool selected) override
        {
            if (! isPositiveAndBelow (row, (int) shown.size()))
                return;
            if (selected)
                g.fillAll (Colour (0xff1f6aa5));
            const auto& e = entries[(size_t) shown[(size_t) row]];
            g.setColour (Colours::white);
            g.setFont (FontOptions (14.0f));
            g.drawText (e.name, 6, 0, width - 230, height, Justification::centredLeft);
            g.setColour (Colours::lightgrey);
            g.drawText (e.source, width - 224, 0, 220, height, Justification::centredRight);
        }

        // Shows the newest list VSH has at once (downloaded before, or the one that came with the program),
        // then looks for the current one online; offline, the list it has stays.
        void loadIndex (bool forceDownload)
        {
            const bool all = showAllButton.getToggleState();
            const bool downloadedNow = autoEqIndexCache (all).isNotEmpty();
            const auto have = downloadedNow ? autoEqIndexCache (all) : autoeq::storedIndex (all);
            if (have.isNotEmpty())
                setEntries (withBundled (parseAutoEqIndex (have), all), downloadedNow ? "List loaded." : "Saved list.");
            if (! forceDownload && downloadedNow)
                return;
            status.setText (have.isNotEmpty() ? "Looking for a newer list..." : "Downloading headphone list...", dontSendNotification);
            Component::SafePointer<AutoEqSearch> safe (this);
            const auto file = String (all ? "INDEX.md" : "README.md");
            const bool hadList = have.isNotEmpty();
            Thread::launch ([safe, all, file, hadList]
            {
                const auto text = downloadText (autoEqBase + file);
                MessageManager::callAsync ([safe, all, text, hadList]
                {
                    if (safe == nullptr)
                        return;
                    auto parsed = parseAutoEqIndex (text);
                    if (parsed.empty())
                    {
                        safe->status.setText (hadList ? "Offline: " + String ((int) safe->entries.size()) + " profiles from the saved list."
                                                      : "Could not download the list - check your internet connection.",
                                              dontSendNotification);
                        return;
                    }
                    autoEqIndexCache (all) = text;
                    autoeq::save (autoeq::indexFile (all), text);
                    safe->setEntries (withBundled (std::move (parsed), all), "List downloaded.");
                });
            });
        }

        // The recommended list also keeps every headphone that came with the program (offline use).
        static std::vector<AutoEqEntry> withBundled (std::vector<AutoEqEntry> e, bool all)
        {
            if (all)
                return e;
            static const auto bundledEntries = parseAutoEqIndex (autoeq::bundled().index);
            std::set<String> known;
            for (auto& x : e)
                known.insert (x.path);
            for (auto& x : bundledEntries)
                if (known.insert (x.path).second)
                    e.push_back (x);
            std::stable_sort (e.begin(), e.end(), [] (const AutoEqEntry& a, const AutoEqEntry& b)
                              { return a.name.compareNatural (b.name) < 0; });
            return e;
        }

        void setEntries (std::vector<AutoEqEntry> e, const String& message)
        {
            // The selected headphone stays selected when the list is replaced by a newer one.
            const int row = list.getSelectedRow();
            const auto selected = isPositiveAndBelow (row, (int) shown.size()) ? entries[(size_t) shown[(size_t) row]].path : String();
            entries = std::move (e);
            filter();
            for (int i = 0; i < (int) shown.size(); ++i)
                if (selected.isNotEmpty() && entries[(size_t) shown[(size_t) i]].path == selected)
                    list.selectRow (i);
            status.setText (message + " " + String ((int) entries.size()) + " profiles.", dontSendNotification);
        }

        void filter()
        {
            shown.clear();
            const auto words = StringArray::fromTokens (searchBox.getText(), " ", {});
            for (size_t i = 0; i < entries.size(); ++i)
            {
                const auto haystack = entries[i].name + " " + entries[i].source;
                bool match = true;
                for (auto& w : words)
                    if (w.isNotEmpty() && ! haystack.containsIgnoreCase (w))
                        match = false;
                if (match)
                    shown.push_back ((int) i);
            }
            list.updateContent();
            list.deselectAllRows();
            list.repaint();
        }

        void useSelected()
        {
            const int row = list.getSelectedRow();
            if (! isPositiveAndBelow (row, (int) shown.size()))
            {
                status.setText ("Select a headphone in the list first.", dontSendNotification);
                return;
            }
            const auto e = entries[(size_t) shown[(size_t) row]];
            const auto url = autoEqBase + e.path + "/" + e.path.fromLastOccurrenceOf ("/", false, false)
                             + "%20ParametricEQ.txt";
            const auto name = e.name + " (" + e.source.upToFirstOccurrenceOf (" on ", false, false) + ")";
            const auto path = e.path;
            status.setText ("Downloading " + e.name + "...", dontSendNotification);
            Component::SafePointer<AutoEqSearch> safe (this);
            Thread::launch ([safe, url, name, path]
            {
                // Online: the current profile (kept on disk); offline: the saved or built-in one.
                auto text = downloadText (url);
                bool saved = false;
                if (! parseAutoEq (text).isEmpty())
                    autoeq::save (autoeq::profileFile (path), text);
                else
                {
                    text = autoeq::storedProfile (path);
                    saved = true;
                }
                MessageManager::callAsync ([safe, text, name, saved]
                {
                    if (safe == nullptr)
                        return;
                    if (parseAutoEq (text).isEmpty())
                    {
                        safe->status.setText ("Could not download this profile.", dontSendNotification);
                        return;
                    }
                    safe->owner.storeEq (name, text);
                    safe->status.setText ("In use: " + name + (saved ? " (saved copy - offline)" : ""), dontSendNotification);
                });
            });
        }

        MainComponent& owner;
        TextEditor searchBox;
        ListBox list;
        Label status;
        TextButton useButton { "Use selected headphone" };
        TextButton refreshButton { "Refresh list" };
        ToggleButton showAllButton;
        std::vector<AutoEqEntry> entries;
        std::vector<int> shown;
    };

    void showAutoEqSearch()
    {
        DialogWindow::LaunchOptions o;
        o.content.setOwned (new AutoEqSearch (*this));
        o.dialogTitle = "AutoEQ - find your headphones";
        o.dialogBackgroundColour = panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;
        dialogs.add (o.launchAsync());
    }

    // Version, license, source link and the license texts of the third-party code in the program.
    void showAbout()
    {
        auto resource = [] (const char* fileName)
        {
            for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
                if (String (BinaryData::originalFilenames[i]) == fileName)
                {
                    int size = 0;
                    if (auto* data = BinaryData::getNamedResource (BinaryData::namedResourceList[i], size))
                        return String::fromUTF8 (data, size);
                }
            return String();
        };

        const String sourceUrl ("https://github.com/lumen-tools/Virtual-Surround-Host");
        String text;
        text << JUCE_APPLICATION_NAME_STRING << " " << JUCE_APPLICATION_VERSION_STRING << "\n"
             << "Copyright (C) 2026 lumen-tools and contributors\n\n"
             << "This program is free software: you can redistribute it and/or modify it under the terms of the "
                "GNU Affero General Public License as published by the Free Software Foundation, either version 3 "
                "of the License, or (at your option) any later version.\n\n"
             << "This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without "
                "even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU "
                "Affero General Public License below for more details.\n\n"
             << "Source code: " << sourceUrl << "\n\n"
             << "Third-party software in this program\n"
             << "  - JUCE 8 (AGPLv3), modified at build time: VST3 shell plugins (e.g. Waves WaveShell) are\n"
                "    looked up by class ID (see cmake/PatchJuceVst3ShellIndex.cmake, marked VSH_SHELL_INDEX_FIX)\n"
             << "  - VST3 SDK (MIT), ASIO SDK (GPLv3), FLAC and Ogg Vorbis (BSD), HarfBuzz (Old MIT),\n"
                "    SheenBidi (Apache 2.0), libpng and zlib (zlib licences), jpeglib (IJG licence)\n"
             << "  - This software is based in part on the work of the Independent JPEG Group.\n\n"
             << "Headphone correction profiles are downloaded at run time from AutoEq by Jaakko Pasanen\n"
                "(https://github.com/jaakkopasanen/AutoEq, MIT licence).\n\n"
             << "VST and ASIO are trademarks of Steinberg Media Technologies GmbH. Other product names belong to\n"
                "their owners and are used only to describe compatibility; this project is not affiliated with them.\n"
             << "\n##############################################################################\n"
             << "Third-party license texts\n"
             << "##############################################################################\n"
             << resource ("ThirdPartyNotices.txt") << "\n"
             << "\n##############################################################################\n"
             << "GNU Affero General Public License v3\n"
             << "##############################################################################\n\n"
             << resource ("LICENSE");

        struct AboutContent : public Component
        {
            AboutContent (const String& t, const String& url)
            {
                addAndMakeVisible (editor);
                editor.setMultiLine (true);
                editor.setReadOnly (true);
                editor.setScrollbarsShown (true);
                editor.setCaretVisible (false);
                editor.setFont (FontOptions (13.0f));
                editor.setText (t, false);
                editor.moveCaretToTop (false);
                addAndMakeVisible (link);
                link.setButtonText ("Open the source code on GitHub");
                link.setURL (URL (url));
                setSize (640, 560);
            }
            void resized() override
            {
                auto r = getLocalBounds().reduced (12);
                link.setBounds (r.removeFromBottom (28));
                r.removeFromBottom (8);
                editor.setBounds (r);
            }
            TextEditor editor;
            HyperlinkButton link;
        };

        DialogWindow::LaunchOptions o;
        o.content.setOwned (new AboutContent (text, sourceUrl));
        o.dialogTitle = "About Virtual Surround Host";
        o.dialogBackgroundColour = panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;
        dialogs.add (o.launchAsync());
    }

    void showAudioSettings()
    {
        audioSettingsOpened = true;
        auto* content = new AudioSettingsContent (*this);
        content->setSize (540, 520);
        DialogWindow::LaunchOptions o;
        o.content.setOwned (content);
        o.dialogTitle = "Audio settings";
        o.dialogBackgroundColour = panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = true;
        dialogs.add (o.launchAsync());
    }

    // Audio settings: "Feedback loop: Mute audio input" above JUCE's device selector.
    struct AudioSettingsContent : public Component
    {
        explicit AudioSettingsContent (MainComponent& o)
            : owner (o), selector (o.deviceManager, 0, 16, 2, 16, false, false, true, false)
        {
            addAndMakeVisible (label);
            label.setText ("Feedback loop:", dontSendNotification);
            label.setJustificationType (Justification::centredRight);
            addAndMakeVisible (muteButton);
            muteButton.setTooltip ("Muted automatically when the audio devices differ from the save state "
                                   "(e.g. microphone and speakers would feed back).");
            muteButton.onClick = [this] { owner.setInputMuted (muteButton.getToggleState()); };
            addAndMakeVisible (selector);
            owner.onInputMuteChanged = [this] { refresh(); };
            refresh();
        }

        ~AudioSettingsContent() override { owner.onInputMuteChanged = nullptr; }

        void refresh() { muteButton.setToggleState (owner.inputMuted, dontSendNotification); }

        void resized() override
        {
            auto r = getLocalBounds();
            auto top = r.removeFromTop (40).reduced (0, 8);
            // Line up with the selector's labels (they take about 35 % of the width).
            label.setBounds (top.removeFromLeft (proportionOfWidth (0.35f)));
            muteButton.setBounds (top.withTrimmedLeft (10));
            selector.setBounds (r);
        }

        MainComponent& owner;
        Label label;
        ToggleButton muteButton { "Mute audio input" };
        AudioDeviceSelectorComponent selector;
    };

    //==============================================================================
    struct Dot : public Component
    {
        Colour colour { grey };
        void paint (Graphics& g) override
        {
            g.setColour (colour);
            g.fillEllipse (getLocalBounds().toFloat().withSizeKeepingCentre (10.0f, 10.0f));
        }
    };

    Array<Component::SafePointer<DialogWindow>> dialogs;
    PropertiesFile& cache;                    // plugin list and crash guard, no settings
    devicenames::Memory deviceMemory { cache };
    std::unique_ptr<PropertySet> settings;    // everything a save state holds
    File currentStateFile;                    // none: not saved in a save state
    std::vector<states::Info> stateList;
    StringPairArray savedSettings;            // as last saved/loaded (effective values), for the * marker
    String audioBaseline;      // as last saved/loaded, for the * marker
    std::atomic<bool> pluginTouched { false };
    std::atomic<uint32> lastPluginClick { 0 }, lastPluginGestureEnd { 0 }; // see userWorksInPlugin
    std::atomic<int> pluginGestures { 0 };
    unsigned int lastMouseActions = 0;
    std::atomic<uint32> pluginEvents { 0 };     // plugin change reports (see hasUnsavedChanges)
    uint32 checkedPluginEvents = 0;
    bool pluginDiffers = false;
    MemoryBlock pluginBaseline;                 // the plugin's state at the last save/load
    bool pluginBaselineSettled = false;
    static constexpr int noStatesId = 9999;
    ComboBox stateBox;
    TextButton stateSaveButton { "Save" }, stateMenuButton { "..." };
    HostDeviceManager deviceManager;
    AudioPluginFormatManager formatManager;
    HostEngine engine;
    std::unique_ptr<AudioPluginInstance> plugin;
    std::unique_ptr<AudioProcessorEditor> editor;
    std::unique_ptr<FileChooser> chooser;
    std::vector<PluginEntry> installedPlugins;
    AudioProcessor::BusesLayout pluginDefaultLayout;
    int playedChannels = 0;            // channels the plugin (or the downmix) gets; fewer than come in: mixed (applyFold)
    String activeLayoutBase;
    ToggleButton reconnectButton, startSoundButton, volumeFollowButton;
    bool deviceStoppedUnexpectedly = false;
    String waitingForDevice;      // wanted devices that are not connected (see updateWaitingForDevice)
    String routingSystemOutput, routingRecorded; // see updateRouting
    uint32 lastRoutingCheck = 0;
    bool updatingDevice = false;

    struct CallbackTimer : public Timer
    {
        std::function<void()> callback;
        void timerCallback() override { if (callback) callback(); }
    };
    CallbackTimer volumeTimer, clickTimer;
    sysvol::Control volumeControl;
    String volumeSource, volumeTarget;
    bool volumeNeedsSync = true, volumeTargetWritable = true, volumeSourceIsLoopback = false;
    uint32 volumeTargetFailingSince = 0; // when setting the headphones' volume began to fail (0: it works)
    int volumeSyncTries = 0;
    String stereoSetFor;         // see updateInputFormat
    float startedVolume = -1.0f; // see vsh::worthKeeping
    String volumeToKeepKey;      // a volume just set, see storeVolume()
    float volumeToKeep = 0.0f;
    int volumeToKeepTicks = 0;
    float volumeMakeUp = 1.0f;   // the gain that undoes the cable's own volume, as it was set last
    int volumeHoldTicks = 0;
    bool formatRefused = false, settingUpCable = false;     // see chooseFormat
    int detectedSpeakers = 0; // the input format read from the recorded device, 0: chosen by hand
   #if JUCE_WINDOWS
    std::unique_ptr<AudioIODeviceType> wasapiNames; // render device names, for the virtual cable's playback side
   #endif

    KnownPluginList knownPlugins;
    String scanningPluginName;
    float scanProgress = 0.0f;
    std::unique_ptr<PluginScanThread> pluginScan;
    std::array<AxisParam, 3> params;
    String activeLayout, lastError, lastAddress;
    bool feedbackRisk = false, microphoneDenied = false, audioInitialised = false;
    bool safeMode = false, startupCleared = false, audioSettingsOpened = false, inputMuted = false;
    String lastDeviceKey;                     // devices the feedback protection last looked at
    std::function<void()> onInputMuteChanged; // the open audio settings window, if any
    bool streamWasRunning = false, recovering = false;
    int restartAttempts = 0;
    uint32 lastCallbackCount = 0, lastCallbackTime = 0, lastRestartAttempt = 0, audioStartTime = 0, lastReconnectShown = 0, startupTime = 0;

    OSCReceiver receiver;
    int currentPort = 0;
    bool oscConnected = false;
    uint64 messagesReceived = 0, lastCountedMessages = 0, angleMessages = 0, lastCountedAngles = 0;
    uint32 lastAngleTime = 0;
    std::atomic<uint32> pluginLoadedTime { 0 };  // also read by the plugin listener (any thread)

    Dot statusDot, statusDot2;
    Label statusLabel, detailLabel, statusLabel2, detailLabel2;
    Label inputLine, outputLine;                       // see updateDeviceLines
    bool secondStatusShown = false;
    Dot waitingDot;                                    // a missing device, while the status above says something else
    Label waitingLabel, waitingDetail;
    bool waitingShown = false;
    Label pluginLabel { {}, "Plugin" }, portLabel { {}, "OSC port" }, layoutLabel { {}, "Input" };
    ComboBox pluginBox, layoutBox;
    TextButton channelsButton { "Channels..." };
    ToggleButton speakerSimButton;
    Label routingLabel;
    ToggleButton trackingButton, autoEqButton;
    Label autoEqNameLabel;
    TextButton autoEqSearchButton { "Choose..." };
    SidebarContent sidebar;
    Viewport sidebarViewport;
    Component pluginHolder, scrollSpace;
    ComboBox zoomBox;
    Point<int> editorBaseSize;
    ToggleButton indicatorButton;
    HeadIndicator headIndicator;
    LevelMeters meters;
    std::array<float, 3> lastAngles {};
    struct SidebarText { Rectangle<int> area; String text; bool header; bool note = false; };
    std::vector<SidebarText> sidebarTexts;
    std::vector<Rectangle<int>> rowSeparators;
    static constexpr int sidebarWidth = 340;
    std::vector<int> inputMap; // device input channel for each plugin input channel, -1 = off
    String routingMode { "standard" }; // standard, swapped or custom (see applyInputMap)
    TextButton browseButton { "Open a plugin file..." }, audioButton { "Audio settings..." }, aboutButton { "About & licenses" };
    ToggleButton trayButton, autostartButton;
    TextButton exitButton { "Exit" }, moreButton { "More settings" };
    String shownInput, shownOutput;                    // device names in the signal path
    std::vector<std::pair<Point<float>, bool>> pathNodes; // the dots of the signal path; true: on
    TextEditor portEditor;
    std::array<Label, 3> axisLabels;
    std::array<ComboBox, 3> axisBoxes;
    std::array<ToggleButton, 3> invertButtons;
    PluginViewport viewport;
    ClippedHost pluginClip; // after pluginHolder: deleted first, so the holder is never left inside
    // A window of its own: inside this one, tooltips would lie behind the plugin (a native view).
    TooltipWindow tooltips { nullptr };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

//==============================================================================
class VirtualSurroundHostApp : public JUCEApplication
{
public:
    const String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    // The plugin scan starts this program a second time (see PluginScanThread).
    static bool isScanProcess() { return getCommandLineParameterArray()[0] == scanPluginArg; }
    bool moreThanOneInstanceAllowed() override    { return isScanProcess() || getCommandLineParameterArray().contains (vsh::AsioCheck::argument); }

    void initialise (const String&) override
    {
        if (vsh::AsioCheck::runIfCopy (getCommandLineParameterArray())) // looks for an ASIO interface (see AsioCheck.h)
            return;
        if (isScanProcess())
        {
            const auto args = getCommandLineParameterArray();
            scanPluginFileToXml (args[1], File (args[2]));
            quit();
            return;
        }
       #if VSH_ASAN
        setAsanReportFolder (File::getSpecialLocation (File::userDesktopDirectory).getFullPathName().toStdString());
       #endif
        lookAndFeel.suffixFor = [] (const String& name) { return vsh::DirectAudioType::isStopped (name) ? String (" (STOPPED)") : String(); };
        LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);
        states::migrateFromHeadTrackingHost(); // files of version 2.x (Head Tracking Host) -> new names
        cache = states::openCache();
        states::migrateOldSettings (*cache);   // settings of version 2.1 and older -> save state "Default"

        // Start with the default save state; without one, with the standard settings.
        auto stateFile = states::defaultFile();
        auto state = stateFile != File() ? states::read (stateFile) : nullptr;
        if (state == nullptr)
            stateFile = File(); // unreadable: standard settings, not saved in a save state
       #if JUCE_WINDOWS || JUCE_MAC
        if (removeOldAutostart())               // autostart of version 2.x: carried over to this program
            cache->setValue ("startWithWindows", true);
        if (cache->getBoolValue ("startWithWindows", false))
            setStartWithWindows (true); // keeps the autostart entry pointing at this program
       #endif
        // Started with Windows ("--tray"): only the tray icon, no window.
        const bool startInTray = getCommandLineParameterArray().contains ("--tray");
        mainWindow = std::make_unique<MainWindow> (getApplicationName(), *cache, std::move (state), stateFile, startInTray);
    }

    // Started again while running (e.g. from the start menu while it is in the tray): show it.
    void anotherInstanceStarted (const String&) override
    {
        if (mainWindow != nullptr)
            mainWindow->showFromTray();
    }

    void shutdown() override
    {
        mainWindow.reset();
        statusFile().deleteFile(); // VSH no longer runs (see writeStatus)
        cache.reset();
        LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    // Asks about unsaved changes first (window close button, Cmd+Q, Alt+F4).
    void systemRequestedQuit() override
    {
        if (mainWindow == nullptr)
            return quit();
        mainWindow->requestQuit ([]
        {
            JUCEApplication::getInstance()->quit();
           #if JUCE_MAC
            // The Mac ends the app only at its next event; an app in the menu bar may get none for
            // a long time (it froze until clicked). Send one right away.
            traymenu::wakeEventLoop();
           #endif
        });
    }

    class MainWindow : public DocumentWindow
    {
    public:
        MainWindow (const String& name, PropertiesFile& cacheFile, std::unique_ptr<PropertySet> state, const File& stateFile,
                    bool startInTray)
            : DocumentWindow (name, Colours::black, DocumentWindow::allButtons), // minimise, maximise/zoom, close
              cache (cacheFile)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (createContent (std::move (state), stateFile, true), true); // grows to fit the plugin
            setResizable (true, false);
            setResizeLimits (720, 480, 20000, 20000);
            centreWithSize (getWidth(), getHeight());
            if (startInTray)
                hideToTray();
            else
                showAndFit();
            updateTrayIcon();
        }

        // With "Minimize to tray" on, the close button hides the window; "Exit" quits.
        void closeButtonPressed() override
        {
            if (cache.getBoolValue ("minimizeToTray", false))
                hideToTray();
            else
                JUCEApplication::getInstance()->systemRequestedQuit();
        }

        void hideToTray()
        {
            createTrayIcon();
            setVisible (false);
           #if JUCE_MAC
            // Like other menu bar tools: while the window is closed, VSH is only in the menu bar.
            traymenu::setDockIconVisible (false);
           #endif
        }

        void showFromTray()
        {
           #if JUCE_MAC
            traymenu::setDockIconVisible (true); // back in the Dock first, so it can come to the front
           #endif
            // First to the front, then remove the icon: right after a click on the icon the app may
            // take the foreground; once the icon is gone, Windows may no longer allow it.
            if (! isVisible())
                showAndFit();
            setMinimised (false);
            Process::makeForegroundProcess(); // Mac: bring the app to the front, not only the window
            toFront (true);
           #if JUCE_WINDOWS
            traymenu::bringToFront (getWindowHandle());
            tray.reset();
           #elif JUCE_MAC
            updateTrayIcon(); // stays while "Minimize to menu bar" is on
           #else
            removeTrayLater();
           #endif
        }

        // Mac: the menu bar icon is there all the time while "Minimize to menu bar" is on (as
        // usual for menu bar tools), not only while the window is closed. Windows: the tray icon
        // only while the window is hidden, as usual there.
        void updateTrayIcon()
        {
           #if JUCE_MAC
            if (cache.getBoolValue ("minimizeToTray", false) || ! isVisible())
                createTrayIcon();
            else
                removeTrayLater();
           #endif
        }

        void requestQuit (std::function<void()> quit)
        {
            if (auto* content = dynamic_cast<MainComponent*> (getContentComponent()))
                content->requestQuit (std::move (quit));
            else
                quit();
        }

    private:
        // macOS menu bar icons are templates: only their shape (alpha) counts, macOS colours them
        // like the other icons. The app icon would be a plain disc there, so the template is the
        // disc with the white line cut out, a little smaller than the menu bar is high.
        static Image menuBarTemplate (const Image& icon)
        {
            constexpr int size = 64, inner = 52;
            Image shape (Image::ARGB, inner, inner, true);
            {
                Graphics g (shape);
                g.setImageResamplingQuality (Graphics::highResamplingQuality);
                g.drawImage (icon, shape.getBounds().toFloat(), RectanglePlacement::centred);
            }
            Image result (Image::ARGB, size, size, true);
            const auto base = Colour (0xff1f6aa5).getFloatRed(); // the disc's blue
            for (int y = 0; y < inner; ++y)
                for (int x = 0; x < inner; ++x)
                {
                    const auto c = shape.getPixelAt (x, y);
                    const auto white = jlimit (0.0f, 1.0f, (c.getFloatRed() - base) / (1.0f - base));
                    result.setPixelAt (x + (size - inner) / 2, y + (size - inner) / 2,
                                       Colours::black.withAlpha (c.getFloatAlpha() * (1.0f - white)));
                }
            return result;
        }

       #if JUCE_MAC
        // Normal macOS menu for the menu bar icon, shown once the mouse button is released. Shown
        // while it is still down, the menu takes the release away from the menu bar button, which
        // then keeps waiting for one - and the app could not quit until the icon was clicked again.
        // The choice is carried out afterwards: "Open" removes the icon.
        static void showMacMenuWhenReleased (std::function<void()> open, std::function<void()> exit, int waited = 0)
        {
            if (traymenu::mouseButtonDown() && waited < 200) // at most about 4 seconds
            {
                Timer::callAfterDelay (20, [open, exit, waited] { showMacMenuWhenReleased (open, exit, waited + 1); });
                return;
            }
            // Shown from a message of its own, never from inside the timer callback above: the menu
            // runs its own event loop until it is closed, and in it the still-running one-shot
            // timer of Timer::callAfterDelay fired again and deleted itself - then it was deleted a
            // second time when the menu closed. That corrupted memory and crashed VSH later, at
            // some random place (opening the window, Audio settings, the next menu ...).
            MessageManager::callAsync ([open, exit]
            {
                const int result = traymenu::show (nullptr, { L"Open", L"Exit" });
                if (result == 1 && open) MessageManager::callAsync (open);
                if (result == 2 && exit) MessageManager::callAsync (exit);
            });
        }
       #endif

        // The icon in the system tray (Windows) or menu bar (Mac) while the window is hidden.
        struct TrayIcon : public SystemTrayIconComponent
        {
            std::function<void()> onOpen, onExit;

            TrayIcon()
            {
                const auto icon = ImageCache::getFromMemory (BinaryData::icon_png, BinaryData::icon_pngSize);
                setIconImage (icon, menuBarTemplate (icon));
                setIconTooltip ("Virtual Surround Host");
            }

            void mouseDown (const MouseEvent& e) override
            {
                if (! e.mods.isPopupMenu())
                {
                    // Later, not inside this mouse event: opening the window deletes this icon, and
                    // the Mac sends a mouse-up to it right after this (a crash if it is gone).
                    if (auto open = onOpen)
                        MessageManager::callAsync (open);
                    return;
                }
               #if JUCE_WINDOWS
                // Native Windows menu (Windows look and size, light or dark like the system).
                // Shown after this mouse event has been handled: "Open" removes the tray icon.
                MessageManager::callAsync ([safe = Component::SafePointer<TrayIcon> (this), open = onOpen, exit = onExit]
                {
                    if (safe == nullptr)
                        return;
                    const int result = traymenu::show (safe->getWindowHandle(), { L"Open", L"Exit" });
                    if (result == 1 && open) open();
                    if (result == 2 && exit) exit();
                });
               #elif JUCE_MAC
                showMacMenuWhenReleased (onOpen, onExit);
               #else
                PopupMenu menu;
                menu.addItem (1, "Open");
                menu.addItem (2, "Exit");
                Process::makeForegroundProcess();
                menu.showMenuAsync (PopupMenu::Options(), [open = onOpen, exit = onExit] (int result)
                {
                    if (result == 1 && open) open();
                    if (result == 2 && exit) exit();
                });
               #endif
            }
        };

        void showAndFit()
        {
            setVisible (true);
            if (fitted)
                return;
            fitted = true;
            fitWindowToScreen (*this);
            // The native frame size is known only after the window is on screen: fit once more.
            Component::SafePointer<MainWindow> safe (this);
            MessageManager::callAsync ([safe] { if (safe != nullptr) fitWindowToScreen (*safe); });
        }

        // Mac: the menu bar button is still tracking the click when "Open" runs (JUCE's messages
        // run during that tracking, too). Deleting the icon right then freed the button while
        // macOS still used it - a crash, at once or a little later (memory corruption). So the
        // icon is deleted only once the mouse button is up and the click is over.
        void createTrayIcon()
        {
            if (tray == nullptr && retiredTray != nullptr)
                tray = std::move (retiredTray); // the icon of the last time is still there: use it again
            if (tray != nullptr)
                return;
            tray = std::make_unique<TrayIcon>();
            tray->onOpen = [this] { showFromTray(); };
            tray->onExit = [this]
            {
                // Only a question about unsaved changes needs the window; otherwise quit at once.
                auto* content = dynamic_cast<MainComponent*> (getContentComponent());
                if (content != nullptr && content->asksToSave())
                    showFromTray();
                JUCEApplication::getInstance()->systemRequestedQuit();
            };
        }

        void removeTrayLater()
        {
            if (tray == nullptr)
                return;
            retiredTray = std::move (tray);
            deleteRetiredTray (Component::SafePointer<MainWindow> (this), ++retireCount, 0, false);
        }

        // Deletes the retired icon once the mouse button has been up for a moment (two checks).
        static void deleteRetiredTray (Component::SafePointer<MainWindow> safe, int generation, int waited, bool wasUp)
        {
            Timer::callAfterDelay (250, [safe, generation, waited, wasUp]
            {
                if (safe == nullptr || safe->retireCount != generation || safe->retiredTray == nullptr)
                    return; // gone, used again (hideToTray) or retired once more
               #if JUCE_MAC
                const bool up = ! traymenu::mouseButtonDown();
               #else
                const bool up = true;
               #endif
                if (! (up && wasUp) && waited < 120) // at most about 30 seconds
                    return deleteRetiredTray (safe, generation, waited + 1, up);
                safe->retiredTray.reset();
            });
        }

        std::unique_ptr<TrayIcon> tray, retiredTray;
        int retireCount = 0;
        bool fitted = false;

        MainComponent* createContent (std::unique_ptr<PropertySet> state, const File& stateFile, bool appStart)
        {
            auto* content = new MainComponent (cache, std::move (state), stateFile, appStart);
            content->onTraySettingChanged = [this] { updateTrayIcon(); };
            content->onLoadState = [this] (std::unique_ptr<PropertySet> s, const File& f)
            {
                // Replace the content after the current call has returned: the old one (audio device,
                // plugin) is closed completely before the new one opens the save state's device.
                auto shared = std::make_shared<std::unique_ptr<PropertySet>> (std::move (s));
                Component::SafePointer<MainWindow> safe (this);
                MessageManager::callAsync ([safe, shared, f]
                {
                    if (safe == nullptr)
                        return;
                    safe->clearContentComponent();
                    safe->setContentOwned (safe->createContent (std::move (*shared), f, false), false);
                });
            };
            return content;
        }

        PropertiesFile& cache;
    };

private:
    HostLookAndFeel lookAndFeel;
    std::unique_ptr<PropertiesFile> cache;
    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION (VirtualSurroundHostApp)
