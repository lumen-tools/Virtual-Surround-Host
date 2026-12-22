// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Finds out which ASIO drivers have their interface connected. A driver stays installed (and listed) while its
// interface is unplugged; only opening it tells, and that can take seconds, show a message or even crash. So it
// is never tried in the app itself: a second, invisible copy of the app opens the driver and reports the result.
#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <functional>
#include <map>
#include <string>

namespace vsh
{
// Runs this program again with the given arguments on a desktop nobody sees; returns its exit code, -1 after the
// time limit or if it could not be started.
#if JUCE_WINDOWS
int runHiddenCopy (const std::wstring& arguments, int timeLimitMs, const std::function<bool()>& cancelled);
#else
inline int runHiddenCopy (const std::wstring&, int, const std::function<bool()>&) { return -1; }
#endif

class AsioCheck : private juce::Thread, private juce::AsyncUpdater
{
public:
    enum State { unknown, ready, stopped };
    static constexpr const char* argument = "--check-asio";
    static constexpr int readyCode = 42;

    std::function<void()> onChange;     // message thread

    AsioCheck() : juce::Thread ("ASIO check") {}
    ~AsioCheck() override
    {
        cancelPendingUpdate();
        stopThread (3000);
    }

    // Drivers that only wrap other devices have no interface that could be missing. Opening them for a check could
    // even disturb the sound of the devices behind them (a virtual cable, for example): they count as ready.
    static bool isWrapper (const juce::String& driver)
    {
        for (auto* word : { "asio4all", "flexasio", "hi-fi cable", "hifi cable", "vb-audio", "vb-cable", "voicemeeter", "fl studio", "generic low latency", "virtual cable" })
            if (driver.containsIgnoreCase (word))
                return true;
        return false;
    }

    // Checks these drivers in the background, the first one first. waitedFor: before those already in the queue.
    void request (const juce::StringArray& drivers, bool waitedFor = false)
    {
        {
            const juce::ScopedLock sl (lock);
            for (auto& d : drivers)
                if (! isWrapper (d) && d != current)
                {
                    if (waitedFor)
                    {
                        queue.removeString (d);
                        queue.insert (0, d);
                    }
                    else
                        queue.addIfNotAlreadyThere (d);
                }
            if (queue.isEmpty())
                return;
        }
        if (! isThreadRunning())
            startThread();
        notify();
    }

    State stateOf (const juce::String& driver) const
    {
        const juce::ScopedLock sl (lock);
        const auto it = results.find (driver);
        return it != results.end() ? it->second.state : isWrapper (driver) ? ready : unknown;
    }
    // Checked within the last seconds?
    bool isFresh (const juce::String& driver) const
    {
        const juce::ScopedLock sl (lock);
        const auto it = results.find (driver);
        if (isWrapper (driver))
            return true;
        return it != results.end() && juce::Time::getMillisecondCounter() - it->second.time < 5000;
    }
    void set (const juce::String& driver, State s)
    {
        const juce::ScopedLock sl (lock);
        results[driver] = { s, juce::Time::getMillisecondCounter() };
    }

    // The invisible copy: true if this program was started as one (it never returns then).
    static bool runIfCopy (const juce::StringArray& args)
    {
        const int i = args.indexOf (argument);
        if (i < 0)
            return false;
       #if JUCE_WINDOWS && JUCE_ASIO
        juce::MemoryBlock bytes;
        bytes.loadFromHexString (args[i + 1]);
        const auto name = bytes.toString();
        std::unique_ptr<juce::AudioIODeviceType> type (juce::AudioIODeviceType::createAudioIODeviceType_ASIO());
        type->scanForDevices();
        std::unique_ptr<juce::AudioIODevice> device (type->createDevice (name, {}));
        const bool ok = device != nullptr && device->getLastError().isEmpty() && ! device->getOutputChannelNames().isEmpty();
        std::_Exit (ok ? readyCode : 1);    // without unloading the driver: some hang there
       #else
        std::_Exit (1);
       #endif
    }

private:
    struct Result { State state = unknown; juce::uint32 time = 0; };

    void run() override
    {
        while (! threadShouldExit())
        {
            {
                const juce::ScopedLock sl (lock);
                current = queue.isEmpty() ? juce::String() : queue[0];
                queue.remove (0);
            }
            if (current.isEmpty())
            {
                wait (-1);
                continue;
            }
            const auto utf8 = current.toRawUTF8();
            const auto hex = juce::String::toHexString (utf8, (int) current.getNumBytesAsUTF8(), 0);
            const int code = runHiddenCopy ((juce::String (argument) + " " + hex).toWideCharPointer(), 8000, [this] { return threadShouldExit(); });
            if (threadShouldExit())
                return;
            {
                const juce::ScopedLock sl (lock);
                results[current] = { code == readyCode ? ready : stopped, juce::Time::getMillisecondCounter() };
                current = {};
            }
            triggerAsyncUpdate();
        }
    }
    void handleAsyncUpdate() override { if (onChange) onChange(); }

    juce::CriticalSection lock;
    juce::StringArray queue;
    juce::String current;
    std::map<juce::String, Result> results;
};
} // namespace vsh
