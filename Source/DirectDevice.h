// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// "Direct" audio device type with clock drift correction.
//
// The virtual device the system plays into (e.g. VB-Audio Hi-Fi Cable, BlackHole) and the
// headphones are opened as two separate devices of the system's own audio API (WASAPI shared
// mode on Windows, Core Audio on the Mac). No ASIO driver and no aggregate device are needed.
//
// The two devices run on their own clocks, which drift apart slowly - without correction a
// buffer runs over or empty every few minutes and you hear a click. Here the host (plugin,
// headphone correction) runs on the input's clock, and its output reaches the headphones
// through a small buffer. That buffer is read with a very slightly varied speed (adaptive
// resampling, at most +/- 0.2 %, in practice a few hundredths of a percent) so that it always
// stays at its target fill level. Only the output channels (usually two) are resampled.
//
// On Windows the output can also be an ASIO driver ("<name> [ASIO]"), e.g. an audio interface with a
// headphone output: the driver then plays what the FIFO holds, the input stays the loopback.
//
// Uses JUCE only (AbstractFifo, WindowedSincInterpolator, the system device types).

#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#if JUCE_WINDOWS
 #include "LoopbackCapture.h"
#endif

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "AsioCheck.h"

namespace vsh
{
using namespace juce;

//==============================================================================
// A FIFO between two audio clocks: one thread writes, another reads with adaptive resampling.
class DriftFifo
{
public:
    // Called while no audio thread is running.
    void prepare (int numChannels, double newSampleRate, int writeBlock, int readBlock)
    {
        channels = jmax (1, numChannels);
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
        // Target fill: one block of each side plus 10 ms of reserve for irregular delivery.
        target = jmax (64, writeBlock) + jmax (64, readBlock) + (int) (0.010 * sampleRate);
        const int capacity = jmax (target * 4, (int) (sampleRate * 0.5));
        maxTarget = capacity / 3;
        buffer.setSize (channels, capacity);
        buffer.clear();
        fifo.setTotalSize (capacity);
        maxChunk = jmax (4096, readBlock * 2);
        scratch.setSize (channels, maxChunk * 2 + 16);
        dummy.setSize (1, maxChunk);
        interpolators.clear();
        interpolators.resize ((size_t) channels);
        reset();
    }

    // Called while no audio thread is running.
    void reset()
    {
        fifo.reset();
        for (auto& i : interpolators)
            i.reset();
        primed = false;
        ratio = 1.0;
        integral = 0.0;
        filteredFill = 0.0;
    }

    int getTargetFill() const noexcept     { return target.load(); }
    int getNumChannels() const noexcept    { return channels; }
    int takeDropouts() noexcept            { return dropouts.exchange (0); }

    // Writer thread.
    void write (const float* const* data, int numData, int numSamples)
    {
        int start1, size1, start2, size2;
        fifo.prepareToWrite (numSamples, start1, size1, start2, size2);
        for (int ch = 0; ch < channels; ++ch)
        {
            const float* src = ch < numData ? data[ch] : nullptr;
            auto* dest = buffer.getWritePointer (ch);
            if (src != nullptr)
            {
                FloatVectorOperations::copy (dest + start1, src, size1);
                FloatVectorOperations::copy (dest + start2, src + size1, size2);
            }
            else
            {
                FloatVectorOperations::clear (dest + start1, size1);
                FloatVectorOperations::clear (dest + start2, size2);
            }
        }
        fifo.finishedWrite (size1 + size2);
        if (size1 + size2 < numSamples)
            dropouts.fetch_add (1); // full: the reader stopped or fell far behind
    }

    // Reader thread: fills numOut output channels with numSamples samples.
    void read (float* const* out, int numOut, int numSamples)
    {
        for (int done = 0; done < numSamples;)
        {
            const int n = jmin (maxChunk, numSamples - done);
            readChunk (out, numOut, done, n);
            done += n;
        }
    }

private:
    void readChunk (float* const* out, int numOut, int offset, int n)
    {
        auto silence = [&]
        {
            for (int ch = 0; ch < numOut; ++ch)
                if (out[ch] != nullptr)
                    FloatVectorOperations::clear (out[ch] + offset, n);
        };

        int ready = fifo.getNumReady();
        if (! primed)
        {
            // Start (or restart after an underrun) only once the target fill is reached.
            if (ready < target)
            {
                silence();
                return;
            }
            primed = true;
            filteredFill = ready;
            for (auto& i : interpolators)
                i.reset();
        }

        // Far too full (e.g. the output device paused): drop the excess instead of lagging behind.
        if (ready > target * 3)
        {
            fifo.finishedRead (ready - target);
            ready = target;
            filteredFill = target;
            dropouts.fetch_add (1);
        }

        const int need = (int) std::ceil (n * ratio) + 4;
        if (ready < need || need > scratch.getNumSamples())
        {
            // Ran empty (the input came late or stopped): silence, then refill - with 5 ms more
            // reserve, so a device that delivers irregularly settles at a level that suits it.
            if (primed)
                target = jmin (maxTarget, target + (int) (0.005 * sampleRate));
            primed = false;
            dropouts.fetch_add (1);
            silence();
            return;
        }

        int start1, size1, start2, size2;
        fifo.prepareToRead (need, start1, size1, start2, size2);
        int used = 0;
        for (int ch = 0; ch < channels; ++ch)
        {
            auto* src = buffer.getReadPointer (ch);
            auto* tmp = scratch.getWritePointer (ch);
            FloatVectorOperations::copy (tmp, src + start1, size1);
            FloatVectorOperations::copy (tmp + size1, src + start2, size2);
            float* dest = ch < numOut && out[ch] != nullptr ? out[ch] + offset : dummy.getWritePointer (0);
            used = interpolators[(size_t) ch].process (ratio, tmp, dest, n);
        }
        for (int ch = channels; ch < numOut; ++ch)
            if (out[ch] != nullptr)
                FloatVectorOperations::clear (out[ch] + offset, n);
        fifo.finishedRead (jlimit (0, size1 + size2, used));

        // Controller: keep the (smoothed) fill level at the target by reading slightly faster or
        // slower. PI control, time constant about 20 s; a speed change of a few hundredths of a
        // percent is far below anything audible.
        const double dt = n / sampleRate;
        filteredFill += (fifo.getNumReady() - filteredFill) * jmin (1.0, dt / smoothingSeconds);
        const double error = (filteredFill - target) / sampleRate;   // seconds of audio too many (+) or too few (-)
        integral = jlimit (-maxDeviation, maxDeviation, integral + ki * error * dt);
        ratio = 1.0 + jlimit (-maxDeviation, maxDeviation, kp * error + integral);
    }

    static constexpr double kp = 0.05, ki = kp * kp / 4.0;   // critically damped
    static constexpr double maxDeviation = 0.002;           // +/- 0.2 % (real drift: ~0.01 %)
    static constexpr double smoothingSeconds = 1.0;

    AbstractFifo fifo { 1 };
    AudioBuffer<float> buffer, scratch, dummy;
    std::vector<WindowedSincInterpolator> interpolators;
    int channels = 1, maxTarget = 8192, maxChunk = 4096;
    std::atomic<int> target { 1024 };
    double sampleRate = 48000.0, ratio = 1.0, integral = 0.0, filteredFill = 0.0;
    bool primed = false;
    std::atomic<int> dropouts { 0 };
};

//==============================================================================
// One output device (headphones) plus one input device (the virtual device), joined with
// drift correction. Without an input it simply runs on the output device.
class DirectDevice : public AudioIODevice
{
public:
    // ASIO drivers are listed among the outputs with this suffix (Windows).
    static constexpr const char* asioSuffix = " [ASIO]";

    // Named exactly as it is listed: JUCE takes a device whose name is not in the list for unplugged and opens it again
    // at every change of the list. Without the suffix that interrupted ASIO every few seconds.
    DirectDevice (const String& typeName, std::unique_ptr<AudioIODevice> outputDevice, std::unique_ptr<AudioIODevice> inputDevice)
        : AudioIODevice (outputDevice->getName() + (outputDevice->getTypeName() == "ASIO" ? asioSuffix : ""), typeName),
          output (std::move (outputDevice)), input (std::move (inputDevice)) {}

    ~DirectDevice() override { close(); }

    String getOutputName() const { return output->getName(); }
    String getInputName() const  { return input != nullptr ? input->getName() : String(); }

    StringArray getOutputChannelNames() override { return output->getOutputChannelNames(); }
    StringArray getInputChannelNames() override  { return input != nullptr ? input->getInputChannelNames() : StringArray(); }
    std::optional<BigInteger> getDefaultOutputChannels() const override
    {
        if (isAsioOutput())
        {
            // An interface can have many outputs: start with the first pair, not with all of them.
            BigInteger firstPair;
            firstPair.setRange (0, 2, true);
            return firstPair;
        }
        return output->getDefaultOutputChannels();
    }

    // Expires with the device.
    std::weak_ptr<int> getToken() const { return token; }
    bool isAsioOutput() const { return output->getTypeName() == "ASIO"; }
    bool hasControlPanel() const override { return output->hasControlPanel(); }
    bool showControlPanel() override      { return output->showControlPanel(); }

    std::optional<BigInteger> getDefaultInputChannels() const override
    {
        return input != nullptr ? input->getDefaultInputChannels() : std::optional<BigInteger>();
    }

    Array<double> getAvailableSampleRates() override
    {
        auto rates = output->getAvailableSampleRates();
        if (input != nullptr)
        {
            auto common = rates;
            common.removeValuesNotIn (input->getAvailableSampleRates());
            if (! common.isEmpty())
                return common;
        }
        return rates;
    }

    // The usual audio buffer sizes. The chosen size is the host's block size (the input is split
    // into blocks of it); the devices themselves use buffers that suit them (see deviceBufferFor) -
    // the FIFO between input and output takes up the difference.
    Array<int> getAvailableBufferSizes() override { return { 64, 128, 256, 512, 1024, 2048 }; }
    int getDefaultBufferSize() override           { return 256; }

    String open (const BigInteger& ins, const BigInteger& outs, double rate, int bufferSize) override
    {
        close();
        const int requested = bufferSize > 0 ? bufferSize : getDefaultBufferSize();
        lastError = output->open ({}, outs, rate, deviceBufferFor (*output, requested));
        if (lastError.isEmpty() && input != nullptr && ! ins.isZero())
        {
            lastError = input->open (ins, {}, rate, deviceBufferFor (*input, requested));
            if (lastError.isEmpty()
                && std::abs (input->getCurrentSampleRate() - output->getCurrentSampleRate()) > 0.5)
            {
                lastError = "Input (" + String (input->getCurrentSampleRate()) + " Hz) and output ("
                          + String (output->getCurrentSampleRate()) + " Hz) run at different sample rates. "
                            "Set both devices to the same rate in the system sound settings.";
                input->close();
            }
            inputOpen = lastError.isEmpty();
        }
        if (lastError.isNotEmpty())
        {
            output->close();
            inputOpen = false;
            return lastError;
        }

        // The host always gets blocks of exactly the chosen size - many plugins expect the block size
        // they were prepared with. The input arrives in its own packets (loopback: 10 ms) and is
        // collected until a whole block is there.
        const int numOut = output->getActiveOutputChannels().countNumberOfSetBits();
        const int inputBlock = inputOpen ? input->getCurrentBufferSizeSamples() : 0;
        hostBlock = inputOpen ? requested : jmax (16, output->getCurrentBufferSizeSamples());
        fifo.prepare (numOut, output->getCurrentSampleRate(), jmax (inputBlock, hostBlock), output->getCurrentBufferSizeSamples());
        hostOutput.setSize (fifo.getNumChannels(), hostBlock);
        hostInput.setSize (jmax (1, inputOpen ? input->getActiveInputChannels().countNumberOfSetBits() : 0), hostBlock);
        hostInput.clear();
        hostInputFill = 0;
        opened = true;
        return {};
    }

    void close() override
    {
        stop();
        if (inputOpen)
            input->close();
        output->close();
        inputOpen = opened = false;
    }

    bool isOpen() override { return opened; }

    void start (AudioIODeviceCallback* callback) override
    {
        if (! opened || callback == nullptr)
            return;
        stop();
        fifo.reset();
        hostInputFill = 0;
        callback->audioDeviceAboutToStart (this);
        host = callback;
        lastOutputCall = juce::Time::getMillisecondCounter();
        playing = true;
        output->start (&outputSide);
        if (inputOpen)
            input->start (&inputSide);
    }

    void stop() override
    {
        if (! playing)
            return;
        if (inputOpen)
            input->stop();
        output->stop();
        playing = false;
        if (auto* callback = host.exchange (nullptr))
            callback->audioDeviceStopped();
    }

    // Unplugged while it plays: many ASIO drivers report nothing, they just stop asking for sound.
    bool asioStalled() const
    {
        const auto last = lastOutputCall.load();    // read first: the audio thread may set a newer one meanwhile
        return playing && isAsioOutput() && juce::Time::getMillisecondCounter() - last > 3000;
    }

    bool isPlaying() override
    {
        if (asioStalled())
            return false;
        return playing && output->isPlaying() && (! inputOpen || input->isPlaying());
    }

    String getLastError() override
    {
        if (lastError.isNotEmpty())
            return lastError;
        if (output->getLastError().isNotEmpty())
            return output->getLastError();
        return input != nullptr ? input->getLastError() : String();
    }

    // The host runs on the input's clock (if there is an input).
    int getCurrentBufferSizeSamples() override   { return inputOpen ? hostBlock : output->getCurrentBufferSizeSamples(); }
    double getCurrentSampleRate() override       { return output->getCurrentSampleRate(); }
    int getCurrentBitDepth() override            { return output->getCurrentBitDepth(); }
    BigInteger getActiveOutputChannels() const override { return output->getActiveOutputChannels(); }
    BigInteger getActiveInputChannels() const override  { return inputOpen ? input->getActiveInputChannels() : BigInteger(); }
    int getOutputLatencyInSamples() override     { return output->getOutputLatencyInSamples() + (inputOpen ? fifo.getTargetFill() : 0); }
    int getInputLatencyInSamples() override      { return inputOpen ? input->getInputLatencyInSamples() + hostBlock : 0; }

    // The recorded device was switched to another format (e.g. from stereo to 7.1).
    bool sourceChanged() const;

    int getXRunCount() const noexcept override
    {
        return output->getXRunCount() + (inputOpen ? input->getXRunCount() : 0) + dropoutCount.load();
    }

private:
    // Input device thread: runs the host, puts its output into the FIFO.
    struct InputSide : public AudioIODeviceCallback
    {
        explicit InputSide (DirectDevice& d) : owner (d) {}
        void audioDeviceAboutToStart (AudioIODevice*) override {}
        void audioDeviceStopped() override {}
        void audioDeviceError (const String& e) override { owner.forwardError (e); }

        void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs, float* const*, int,
                                               int numSamples, const AudioIODeviceCallbackContext& context) override
        {
            auto& acc = owner.hostInput;
            auto& out = owner.hostOutput;
            const int block = acc.getNumSamples();
            for (int done = 0; done < numSamples;)
            {
                const int n = jmin (block - owner.hostInputFill, numSamples - done);
                for (int ch = 0; ch < acc.getNumChannels(); ++ch)
                {
                    auto* dest = acc.getWritePointer (ch) + owner.hostInputFill;
                    if (ch < numInputs && inputs[ch] != nullptr)
                        FloatVectorOperations::copy (dest, inputs[ch] + done, n);
                    else
                        FloatVectorOperations::clear (dest, n);
                }
                owner.hostInputFill += n;
                done += n;
                if (owner.hostInputFill < block)
                    break;

                // A whole block: run the host on it.
                owner.hostInputFill = 0;
                for (int ch = 0; ch < out.getNumChannels(); ++ch)
                    FloatVectorOperations::clear (out.getWritePointer (ch), block);
                if (auto* callback = owner.host.load())
                    callback->audioDeviceIOCallbackWithContext (acc.getArrayOfReadPointers(), jmin (numInputs, acc.getNumChannels()),
                                                                out.getArrayOfWritePointers(), out.getNumChannels(), block, context);
                owner.fifo.write (out.getArrayOfReadPointers(), out.getNumChannels(), block);
            }
        }

        DirectDevice& owner;
    };

    // Output device thread: reads the FIFO with drift correction (or runs the host directly
    // when there is no input).
    struct OutputSide : public AudioIODeviceCallback
    {
        explicit OutputSide (DirectDevice& d) : owner (d) {}
        void audioDeviceAboutToStart (AudioIODevice* device) override
        {
            // An ASIO driver restarts by itself after a change in its control panel. Another sample
            // rate than the input's would play at the wrong pitch: report it, so it is opened again.
            if (owner.playing && owner.inputOpen && device != nullptr
                && std::abs (device->getCurrentSampleRate() - owner.input->getCurrentSampleRate()) > 0.5)
                owner.forwardError ("The sample rate of the ASIO driver was changed");
        }
        void audioDeviceStopped() override {}
        void audioDeviceError (const String& e) override { owner.forwardError (e); }

        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs,
                                               int numSamples, const AudioIODeviceCallbackContext& context) override
        {
            owner.lastOutputCall = juce::Time::getMillisecondCounter();
            if (! owner.inputOpen)
            {
                if (auto* callback = owner.host.load())
                {
                    callback->audioDeviceIOCallbackWithContext (nullptr, 0, outputs, numOutputs, numSamples, context);
                    return;
                }
                for (int ch = 0; ch < numOutputs; ++ch)
                    if (outputs[ch] != nullptr)
                        FloatVectorOperations::clear (outputs[ch], numSamples);
                return;
            }
            owner.fifo.read (outputs, numOutputs, numSamples);
            if (const int d = owner.fifo.takeDropouts(); d > 0)
                owner.dropoutCount.fetch_add (d);
        }

        DirectDevice& owner;
    };

    // Buffer for one of the two system devices. Windows (WASAPI shared): always the device's own
    // period - smaller buffers there crackle - while the host still runs in the chosen block size;
    // the FIFO takes up the difference. Mac: the smallest supported size of at least the request.
    static int deviceBufferFor (AudioIODevice& device, int requested)
    {
       #if JUCE_WINDOWS
        if (const int period = device.getDefaultBufferSize(); period > 0)
            return period;
       #endif
        auto sizes = device.getAvailableBufferSizes();
        if (sizes.isEmpty())
            return requested;
        sizes.sort();
        for (auto size : sizes)
            if (size >= requested)
                return size;
        return sizes.getLast();
    }

    void forwardError (const String& e)
    {
        if (auto* callback = host.load())
            callback->audioDeviceError (e);
    }

    std::unique_ptr<AudioIODevice> output, input;
    InputSide inputSide { *this };
    OutputSide outputSide { *this };
    DriftFifo fifo;
    AudioBuffer<float> hostInput, hostOutput;   // one host block each
    int hostBlock = 480, hostInputFill = 0;
    std::atomic<AudioIODeviceCallback*> host { nullptr };
    std::atomic<int> dropoutCount { 0 };
    std::atomic<juce::uint32> lastOutputCall { 0 };
    std::shared_ptr<int> token { std::make_shared<int> (0) };
    String lastError;
    bool opened = false, inputOpen = false, playing = false;
};

#if JUCE_WINDOWS
//==============================================================================
// Windows: a playback device used as input - records what is played into it (WASAPI loopback).
// This is how "Hi-Fi Cable Input", the device games play into, is recorded. Listed among the
// inputs as "<name> [Loopback]".
class LoopbackDevice : public AudioIODevice
{
public:
    static constexpr const char* suffix = " [Loopback]";

    LoopbackDevice (const String& playbackName, const String& typeName)
        : AudioIODevice (playbackName + suffix, typeName), playback (playbackName)
    {
        loopback::queryFormat (playback.toStdString(), format);
    }

    ~LoopbackDevice() override { close(); }

    StringArray getOutputChannelNames() override { return {}; }
    StringArray getInputChannelNames() override
    {
        // Numbered like ASIO drivers (FlexASIO): IN 0, IN 1, ... - shown in pairs ("IN 0 + 1").
        // Format unknown (device not answering yet): offer 8; opening reports the real problem.
        const int channels = format.channels > 0 ? format.channels : 8;
        StringArray names;
        for (int ch = 0; ch < channels; ++ch)
            names.add ("IN " + String (ch));
        return names;
    }

    Array<double> getAvailableSampleRates() override { return format.sampleRate > 0 ? Array<double> { format.sampleRate } : Array<double>(); }
    Array<int> getAvailableBufferSizes() override    { return { getDefaultBufferSize() }; }
    int getDefaultBufferSize() override              { return format.periodFrames > 0 ? format.periodFrames : 480; }

    String open (const BigInteger& ins, const BigInteger&, double rate, int) override
    {
        close();
        if (! loopback::queryFormat (playback.toStdString(), format))
            return lastError = "Playback device not found: " + playback;
        if (rate > 0 && std::abs (rate - format.sampleRate) > 0.5)
            return lastError = playback + " runs at " + String (format.sampleRate) + " Hz. Set it to "
                             + String (rate) + " Hz in the Windows sound settings (Properties > Advanced).";
        active = ins;
        active.setRange (format.channels, jmax (0, active.getHighestBit() + 1 - format.channels), false);
        activeList.clear();
        for (int ch = 0; ch < format.channels; ++ch)
            if (active[ch])
                activeList.push_back (ch);
        lastError = {};
        opened = true;
        return {};
    }

    void close() override
    {
        stop();
        opened = false;
    }

    bool isOpen() override { return opened; }

    void start (AudioIODeviceCallback* callback) override
    {
        if (! opened || callback == nullptr)
            return;
        stop();
        callback->audioDeviceAboutToStart (this);
        host = callback;
        lastError = capture.start (playback.toStdString(),
                                   [this] (const float* const* data, int numChannels, int numFrames)
                                   {
                                       std::array<const float*, 64> in {};
                                       int n = 0;
                                       for (auto ch : activeList)
                                           if (ch < numChannels && n < (int) in.size())
                                               in[(size_t) n++] = data[ch];
                                       if (auto* cb = host.load())
                                           cb->audioDeviceIOCallbackWithContext (in.data(), n, nullptr, 0, numFrames, {});
                                   });
        if (lastError.isNotEmpty())
        {
            host = nullptr;
            callback->audioDeviceStopped();
        }
    }

    void stop() override
    {
        capture.stop();
        if (auto* callback = host.exchange (nullptr))
            callback->audioDeviceStopped();
    }

    bool isPlaying() override                            { return capture.isRunning(); }
    // The device was switched to another format since it was opened: it has to be opened again.
    bool sourceChanged() const
    {
        loopback::Format now;
        return opened && loopback::queryFormat (playback.toStdString(), now) && now.differsFrom (format);
    }
    String getLastError() override                       { return lastError; }
    int getCurrentBufferSizeSamples() override           { return getDefaultBufferSize(); }
    double getCurrentSampleRate() override               { return format.sampleRate; }
    int getCurrentBitDepth() override                    { return 32; }
    BigInteger getActiveOutputChannels() const override  { return {}; }
    BigInteger getActiveInputChannels() const override   { return active; }
    int getOutputLatencyInSamples() override             { return 0; }
    int getInputLatencyInSamples() override              { return getDefaultBufferSize(); }

private:
    String playback, lastError;
    loopback::Format format;
    loopback::Capture capture;
    BigInteger active;
    std::vector<int> activeList;
    std::atomic<AudioIODeviceCallback*> host { nullptr };
    bool opened = false;
};
#endif

inline bool DirectDevice::sourceChanged() const
{
   #if JUCE_WINDOWS
    if (auto* loop = dynamic_cast<LoopbackDevice*> (input.get()); loop != nullptr && inputOpen)
        return loop->sourceChanged();
   #endif
    return false;
}

//==============================================================================
// Stands in for the save state's devices while they are not connected: it shows them in Audio
// settings ("<name> (not connected)") and opens without any audio. As soon as the devices are
// connected again, the real ones are opened instead (see MainComponent::updateWaitingForDevice).
class PlaceholderDevice : public AudioIODevice
{
public:
    // rate / bufferSize: those of the save state. The placeholder offers only these, so the audio
    // setup keeps them (with its own fixed values, the setup would come back with e.g. 256
    // samples instead of the chosen buffer size once the devices are connected again).
    PlaceholderDevice (const String& outputName, const String& inputName, const String& typeName,
                       double rate, int bufferSize)
        : AudioIODevice (outputName, typeName), output (outputName), input (inputName),
          wantedRate (rate > 0 ? rate : 48000.0), wantedBufferSize (bufferSize > 0 ? bufferSize : 256) {}

    String getOutputName() const { return output; }
    String getInputName() const  { return input; }

    StringArray getOutputChannelNames() override { return {}; }
    StringArray getInputChannelNames() override  { return {}; }
    Array<double> getAvailableSampleRates() override { return { wantedRate }; }
    Array<int> getAvailableBufferSizes() override    { return { wantedBufferSize }; }
    int getDefaultBufferSize() override              { return wantedBufferSize; }
    String open (const BigInteger& ins, const BigInteger& outs, double, int) override
    {
        // The chosen channels are kept as well, so they are the same once the devices are back.
        activeInputs = ins;
        activeOutputs = outs;
        opened = true;
        return {};
    }
    void close() override                            { stop(); opened = false; }
    bool isOpen() override                           { return opened; }
    void start (AudioIODeviceCallback*) override     {}
    void stop() override                             {}
    bool isPlaying() override                        { return false; }
    String getLastError() override                   { return {}; }
    int getCurrentBufferSizeSamples() override       { return wantedBufferSize; }
    double getCurrentSampleRate() override           { return wantedRate; }
    int getCurrentBitDepth() override                { return 32; }
    BigInteger getActiveOutputChannels() const override { return activeOutputs; }
    BigInteger getActiveInputChannels() const override  { return activeInputs; }
    int getOutputLatencyInSamples() override         { return 0; }
    int getInputLatencyInSamples() override          { return 0; }

private:
    String output, input;
    double wantedRate;
    int wantedBufferSize;
    BigInteger activeInputs, activeOutputs;
    bool opened = false;
};

//==============================================================================
// Lists the devices of the system's own audio API (WASAPI shared / Core Audio) and creates a
// DirectDevice for the chosen output and input. On Windows, playback devices are listed among the
// inputs too (as "<name> [Loopback]"), so the device games play into can be recorded directly.
class DirectAudioType : public AudioIODeviceType, private AudioIODeviceType::Listener
{
public:
    static constexpr const char* name = "VSH Direct";

    static std::unique_ptr<AudioIODeviceType> createSystemType()
    {
       #if JUCE_WINDOWS
        return std::unique_ptr<AudioIODeviceType> (createAudioIODeviceType_WASAPI (WASAPIDeviceMode::shared));
       #elif JUCE_MAC
        return std::unique_ptr<AudioIODeviceType> (createAudioIODeviceType_CoreAudio());
       #else
        return {};
       #endif
    }

    static constexpr const char* asioSuffix = DirectDevice::asioSuffix;
    static bool isAsioName (const String& deviceName) { return deviceName.endsWith (asioSuffix); }

    explicit DirectAudioType (std::unique_ptr<AudioIODeviceType> systemType)
        : AudioIODeviceType (name), inner (std::move (systemType))
    {
       #if JUCE_WINDOWS && JUCE_ASIO
        asio.reset (AudioIODeviceType::createAudioIODeviceType_ASIO());
       #endif
        // Told on only if it matters: a list looks different, or the wanted driver is waited for.
        check.onChange = [this]
        {
            const auto before = stoppedNames();
            updateStopped();
            if (stoppedNames() != before || (isAsioName (wantedOutput) && ! asioInUse (wantedOutput)))
                callDeviceChangeListeners();
        };
        inner->addListener (this);
    }

    ~DirectAudioType() override { inner->removeListener (this); }

    void scanForDevices() override
    {
        inner->scanForDevices();
       #if JUCE_WINDOWS
        // Every playback device of the output list can be recorded as an input, too.
        loopbackInputs.clear();
        for (auto& n : inner->getDeviceNames (false))
            loopbackInputs.add (n + LoopbackDevice::suffix);
        // ASIO drivers as outputs. FlexASIO is left out: it only wraps the devices listed here anyway.
        asioOutputs.clear();
        if (asio != nullptr)
        {
            asio->scanForDevices();
            for (auto& n : asio->getDeviceNames (false))
                if (! n.containsIgnoreCase ("FlexASIO"))
                    asioOutputs.add (n + asioSuffix);
            checkAsio (false);
        }
       #endif
    }

    StringArray getDeviceNames (bool forInput) const override
    {
        auto names = inner->getDeviceNames (forInput);
       #if JUCE_WINDOWS
        // (after the system's own outputs, so getDefaultDeviceIndex stays right)
        names.addArray (forInput ? loopbackInputs : asioOutputs);
       #endif
        // The save state's devices that are not connected right now stay in the list, so the
        // chosen devices never change by themselves (the status line tells that one is missing).
        for (auto& n : forInput ? missingInputs : missingOutputs)
            if (! names.contains (n))
                names.add (n);
        if (const auto& wanted = forInput ? wantedInput : wantedOutput; wanted.isNotEmpty() && ! names.contains (wanted))
            names.add (wanted);
        return names;
    }

    // True if the device is really there (the lists also keep the save state's missing devices).
    bool isConnected (const String& name, bool isInput) const
    {
       #if JUCE_WINDOWS
        if (isInput && loopbackInputs.contains (name))
            return true;
        // A driver stays installed while its interface is unplugged: see AsioCheck.
        if (! isInput && asioOutputs.contains (name))
            return asioInUse (name) || check.stateOf (driverOf (name)) == AsioCheck::ready;
       #endif
        return inner->getDeviceNames (isInput).contains (name);
    }

    // True if the driver is installed, but its interface is not there or used by another program.
    static bool isStopped (const String& name)
    {
        const ScopedLock sl (stoppedLock());
        return stoppedNames().contains (name);
    }

    // Looks which ASIO drivers have their interface connected (in the background, never the one in use).
    // onlyStopped: only those that were not there the last time.
    void checkAsio (bool onlyStopped)
    {
       #if JUCE_WINDOWS
        // Opening other drivers can disturb the one that is playing (and the check of it would have to wait for them).
        if (! asioToken.expired())
        {
            updateStopped();
            return;
        }
        StringArray drivers;
        for (auto& n : asioOutputs)
            if (! asioInUse (n) && ! check.isFresh (driverOf (n))
                && (! onlyStopped || (check.stateOf (driverOf (n)) == AsioCheck::stopped && Time::getMillisecondCounter() - refusedAt > 60000)))
                drivers.add (driverOf (n));
        if (const int i = drivers.indexOf (driverOf (wantedOutput)); i > 0)
            drivers.move (i, 0);
        check.request (drivers);
        updateStopped();
       #else
        ignoreUnused (onlyStopped);
       #endif
    }

    // Its driver did not open.
    void asioFailed (const String& name)
    {
        check.set (driverOf (name), AsioCheck::stopped);
        refusedAt = Time::getMillisecondCounter();
        updateStopped();
        MessageManager::callAsync ([this, alive = std::weak_ptr<int> (aliveToken)] { if (! alive.expired()) callDeviceChangeListeners(); });
    }

    // The interface was unplugged while it played (its device is closed already): shown as stopped and looked for.
    void asioUnplugged (const String& name)
    {
        check.set (driverOf (name), AsioCheck::stopped);
        updateStopped();
        MessageManager::callAsync ([this, alive = std::weak_ptr<int> (aliveToken)] { if (! alive.expired()) callDeviceChangeListeners(); });
    }

    // The devices the user chose (save state or Audio settings) with their sample rate and buffer
    // size. They always stay in the device lists, even when they are unplugged: otherwise JUCE
    // opens the system's default devices for a moment when the device disappears (or at start
    // without it) - the plugin then got their buffer size (e.g. 256) and kept it. A placeholder
    // keeps rate and buffer size too (see PlaceholderDevice).
    void setWantedSetup (const String& output, const String& input, double rate, int bufferSize)
    {
        wantedOutput = output;
        wantedInput = input;
        wantedRate = rate;
        wantedBufferSize = bufferSize;
    }

    // Devices of the save state that are missing right now (kept in the lists).
    void setMissingDevices (const StringArray& outputs, const StringArray& inputs)
    {
        missingOutputs = outputs;
        missingInputs = inputs;
    }

    int getDefaultDeviceIndex (bool forInput) const override     { return inner->getDefaultDeviceIndex (forInput); }
    bool hasSeparateInputsAndOutputs() const override            { return true; }

    int getIndexOfDevice (AudioIODevice* d, bool asInput) const override
    {
        if (auto* direct = dynamic_cast<DirectDevice*> (d))
            return getDeviceNames (asInput).indexOf (asInput ? direct->getInputName()
                                                             : direct->getOutputName() + (direct->isAsioOutput() ? asioSuffix : ""));
        if (auto* placeholder = dynamic_cast<PlaceholderDevice*> (d))
            return getDeviceNames (asInput).indexOf (asInput ? placeholder->getInputName() : placeholder->getOutputName());
        return -1;
    }

    AudioIODevice* createDevice (const String& outputName, const String& inputName) override
    {
        if (outputName.isEmpty())
            return nullptr;
        // Not connected: a placeholder keeps the chosen devices selected in Audio settings until
        // they are there again.
        if (! isConnected (outputName, false) || (inputName.isNotEmpty() && ! isConnected (inputName, true)))
            return new PlaceholderDevice (outputName, inputName, getTypeName(), wantedRate, wantedBufferSize);
        std::unique_ptr<AudioIODevice> out;
        if (isAsioName (outputName))
        {
            // Only opened right after the check found the interface: opening a driver without it blocks the
            // window for seconds. Until then the placeholder stands in; the check opens it (updateWaitingForDevice).
            if (! asioInUse (outputName) && ! check.isFresh (driverOf (outputName)))
            {
                check.set (driverOf (outputName), AsioCheck::unknown);
                check.request ({ driverOf (outputName) }, true);
                return new PlaceholderDevice (outputName, inputName, getTypeName(), wantedRate, wantedBufferSize);
            }
            if (asio != nullptr)
                out.reset (asio->createDevice (driverOf (outputName), {}));
            if (out != nullptr && out->getLastError().isNotEmpty())
            {
                out.reset();
                asioFailed (outputName);
                return new PlaceholderDevice (outputName, inputName, getTypeName(), wantedRate, wantedBufferSize);
            }
        }
        else
            out.reset (inner->createDevice (outputName, {}));
        if (out == nullptr)
            return nullptr;
        std::unique_ptr<AudioIODevice> in;
       #if JUCE_WINDOWS
        if (inputName.endsWith (LoopbackDevice::suffix))
            in = std::make_unique<LoopbackDevice> (inputName.dropLastCharacters ((int) strlen (LoopbackDevice::suffix)), getTypeName());
        else
       #endif
        if (inputName.isNotEmpty())
            in.reset (inner->createDevice ({}, inputName));
        auto* device = new DirectDevice (getTypeName(), std::move (out), std::move (in));
        if (isAsioName (outputName))
        {
            asioName = outputName;
            asioToken = device->getToken();
        }
        return device;
    }

private:
    static String driverOf (const String& name) { return name.dropLastCharacters ((int) strlen (asioSuffix)); }
    bool asioInUse (const String& name) const   { return name == asioName && ! asioToken.expired(); }

    // For the lists: drawn with "(STOPPED)" behind the name (see HostLookAndFeel).
    static StringArray& stoppedNames()     { static StringArray names; return names; }
    static CriticalSection& stoppedLock()  { static CriticalSection lock; return lock; }
    void updateStopped()
    {
       #if JUCE_WINDOWS
        StringArray names;
        for (auto& n : asioOutputs)
            if (! asioInUse (n) && check.stateOf (driverOf (n)) == AsioCheck::stopped)
                names.add (n);
        const ScopedLock sl (stoppedLock());
        stoppedNames() = names;
       #endif
    }

    void audioDeviceListChanged() override
    {
        scanForDevices();
        callDeviceChangeListeners();
    }

    std::unique_ptr<AudioIODeviceType> inner, asio;
    AsioCheck check;
    std::shared_ptr<int> aliveToken { std::make_shared<int> (0) };
    std::weak_ptr<int> asioToken;     // the open device on an ASIO driver
    String asioName;
    uint32 refusedAt = 0;
    StringArray missingOutputs, missingInputs;
    String wantedOutput, wantedInput;
    double wantedRate = 0;
    int wantedBufferSize = 0;
   #if JUCE_WINDOWS
    StringArray loopbackInputs, asioOutputs;
   #endif
};
} // namespace vsh
