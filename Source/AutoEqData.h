// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// AutoEq headphone profiles without the internet: the "Recommended Results" of a fixed AutoEq
// commit come with the program (built by tools/make_autoeq_data.py), and every list and profile
// downloaded later is kept on disk next to the save states. Online, the search still shows the
// current list and uses the current profiles; offline, the newest copy it has.

#pragma once

#include <juce_core/juce_core.h>
#include "BinaryData.h"
#include "SaveStates.h"

#include <map>

namespace autoeq
{
using namespace juce;

// The profiles that come with the program: the README (the list) and each profile by its path.
struct Bundled
{
    String index;
    std::map<String, String> profiles;
};

inline const Bundled& bundled()
{
    static const Bundled data = []
    {
        Bundled b;
        for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
        {
            const char* resource = BinaryData::namedResourceList[i];
            if (String::fromUTF8 (BinaryData::getNamedResourceOriginalFilename (resource)) != "AutoEqProfiles.dat")
                continue;
            int size = 0;
            const char* data = BinaryData::getNamedResource (resource, size);
            if (data == nullptr || size <= 0)
                break;
            GZIPDecompressorInputStream gz (new MemoryInputStream (data, (size_t) size, false), true,
                                            GZIPDecompressorInputStream::gzipFormat);
            MemoryBlock raw;
            gz.readIntoMemoryBlock (raw);
            const auto all = String::fromUTF8 (static_cast<const char*> (raw.getData()), (int) raw.getSize());
            auto parts = StringArray::fromTokens (all, String::charToString ((juce_wchar) 0x1e), {});
            if (parts.isEmpty())
                break;
            b.index = parts[0];
            for (int p = 1; p < parts.size(); ++p)
            {
                const auto& record = parts.getReference (p);
                b.profiles[record.upToFirstOccurrenceOf ("\n", false, false)] = record.fromFirstOccurrenceOf ("\n", false, false);
            }
            break;
        }
        return b;
    }();
    return data;
}

// Downloaded lists and profiles, kept on disk (portable: next to the save states).
inline File folder() { return states::baseFolder().getChildFile ("AutoEq"); }

inline File indexFile (bool all) { return folder().getChildFile (all ? "INDEX.md" : "README.md"); }

inline File profileFile (const String& path)
{
    // The path is "source/rig/Name%20Encoded": one file name that is legal everywhere.
    return folder().getChildFile ("Profiles").getChildFile (File::createLegalFileName (path.replaceCharacter ('/', '_')) + ".txt");
}

inline void save (const File& file, const String& text)
{
    if (text.isEmpty())
        return;
    file.getParentDirectory().createDirectory();
    file.replaceWithText (text, false, false, "\n");
}

// The newest list VSH has without downloading: the one downloaded last time, else (recommended
// list only) the one that came with the program.
inline String storedIndex (bool all)
{
    const auto f = indexFile (all);
    if (f.existsAsFile())
        if (auto text = f.loadFileAsString(); text.isNotEmpty())
            return text;
    return all ? String() : bundled().index;
}

// A profile without downloading: downloaded before, else the one that came with the program.
inline String storedProfile (const String& path)
{
    const auto f = profileFile (path);
    if (f.existsAsFile())
        if (auto text = f.loadFileAsString(); text.contains ("Filter"))
            return text;
    const auto& p = bundled().profiles;
    if (auto it = p.find (path); it != p.end())
        return it->second;
    return {};
}
} // namespace autoeq
