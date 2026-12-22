// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Devices are stored by name. This remembers the fixed ID the system gives every device as well, so a
// device that was renamed in the system settings is found again under its new name.
#pragma once
#include <juce_data_structures/juce_data_structures.h>
#include <string>
#include <utility>
#include <vector>

namespace devicenames
{
// Name and ID of every device that is connected (Windows: playback devices; macOS: all).
std::vector<std::pair<std::string, std::string>> connected();

class Memory
{
public:
    explicit Memory (juce::PropertiesFile& f) : file (f)
    {
        if (auto xml = file.getXmlValue (key))
            for (auto* d : xml->getChildIterator())
                ids.set (d->getStringAttribute ("name"), d->getStringAttribute ("id"));
        learn();
    }

    // Takes over what is connected now.
    void learn()
    {
        now.clear();
        bool changed = false;
        juce::StringArray seen;
        for (auto& [n, i] : connected())
        {
            const auto name = juce::String::fromUTF8 (n.c_str()), id = juce::String::fromUTF8 (i.c_str());
            if (name.isEmpty() || id.isEmpty())
                continue;
            now.set (id, name);
            if (seen.contains (name))
                continue;           // two with the same name: the first one counts, as in the device lists
            seen.add (name);
            changed = changed || ids[name] != id;
            ids.set (name, id);
        }
        if (! changed)
            return;
        juce::XmlElement xml ("DEVICES");
        for (auto& name : ids.getAllKeys())
        {
            auto* d = xml.createNewChildElement ("DEVICE");
            d->setAttribute ("name", name);
            d->setAttribute ("id", ids[name]);
        }
        file.setValue (key, &xml);
    }

    // The new name of a device that was renamed, else "".
    juce::String renamed (const juce::String& name) const
    {
        const auto id = ids[name];
        if (id.isEmpty())
            return {};
        const auto current = now[id];
        return current != name ? current : juce::String();
    }

private:
    static constexpr const char* key = "knownDevices";
    juce::PropertiesFile& file;
    juce::StringPairArray ids { false };    // name -> ID, also former names
    juce::StringPairArray now { false };    // ID -> name
};
}
