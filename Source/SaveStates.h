// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Save states: each one is a single file ("<name>.vshstate", XML) in the folder "Save States"
// next to the program, holding every setting - plugin and its state, audio device, routing, head
// tracking, headphone correction, switches. One of them can be marked as the default, which is
// loaded at every start. Nothing is saved automatically.
//
// Besides the save states there is only a cache file ("Virtual Surround Host.cache") with the plugin
// list of the VST3 scan, the startup crash guard and the global options. Deleting it is harmless.
//
// Up to version 2.x the app was called "Head Tracking Host": its files ("*.hthstate",
// "Head Tracking Host.cache", the folder "Head Tracking Host" in the user folder) are renamed and
// converted at the first start of this version (see migrateFromHeadTrackingHost).

#pragma once

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include <memory>
#include <vector>

namespace states
{
using namespace juce;

inline constexpr const char* appName = "Virtual Surround Host";
inline constexpr const char* extension = ".vshstate";
inline constexpr const char* rootTag = "VirtualSurroundHostState";
inline constexpr const char* directName = "VSH Direct"; // = vsh::DirectAudioType::name

// The names of version 2.x and older (Head Tracking Host).
inline constexpr const char* oldAppName = "Head Tracking Host";
inline constexpr const char* oldExtension = ".hthstate";
inline constexpr const char* oldRootTag = "HeadTrackingHostState";
inline constexpr const char* oldDirectName = "HTH Direct";

// The fallback folder in the user folder (see baseFolder).
inline File userFolder (const char* name)
{
   #if JUCE_MAC
    return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("Application Support").getChildFile (name);
   #else
    return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile (name);
   #endif
}

// Portable: next to the program (EXE on Windows, .app on the Mac), so copying the folder takes
// everything along. Falls back to the user folder if that place is not writable (a protected
// folder, or macOS running the app from a hidden read-only "AppTranslocation" location).
inline File baseFolder()
{
    const auto app = File::getSpecialLocation (File::currentApplicationFile);
    const auto folder = app.getParentDirectory();
    const bool translocated = app.getFullPathName().contains ("/AppTranslocation/");
    if (! translocated && folder.hasWriteAccess())
        return folder;
    return userFolder (appName);
}

inline File folder() { return baseFolder().getChildFile ("Save States"); }

inline File fileFor (const String& name)
{
    return folder().getChildFile (File::createLegalFileName (name.trim()) + extension);
}

struct Info
{
    String name;
    File file;
    bool isDefault = false;
};

inline std::unique_ptr<XmlElement> readXml (const File& file)
{
    auto xml = parseXML (file);
    if (xml == nullptr || ! (xml->hasTagName (rootTag) || xml->hasTagName (oldRootTag)))
        return {};
    xml->setTagName (rootTag);
    return xml;
}

// All save states, sorted by name.
inline std::vector<Info> list()
{
    std::vector<Info> result;
    for (auto& f : folder().findChildFiles (File::findFiles, false, String ("*") + extension))
    {
        Info info { f.getFileNameWithoutExtension(), f, false };
        if (auto xml = readXml (f))
            info.isDefault = xml->getBoolAttribute ("default", false);
        result.push_back (info);
    }
    std::sort (result.begin(), result.end(),
               [] (const Info& a, const Info& b) { return a.name.compareNatural (b.name) < 0; });
    return result;
}

inline File defaultFile()
{
    for (auto& s : list())
        if (s.isDefault)
            return s.file;
    return {};
}

// The settings stored in a save state, or nullptr if the file is missing or not a save state.
inline std::unique_ptr<PropertySet> read (const File& file)
{
    auto xml = readXml (file);
    if (xml == nullptr)
        return {};
    auto set = std::make_unique<PropertySet>();
    set->restoreFromXml (*xml);
    // Audio device saved by version 2.x: the built-in driver was called "HTH Direct".
    if (auto audio = set->getXmlValue ("audioDevice"))
        if (audio->getStringAttribute ("deviceType") == oldDirectName)
        {
            audio->setAttribute ("deviceType", directName);
            set->setValue ("audioDevice", audio.get());
        }
    return set;
}

inline bool write (const File& file, const PropertySet& set, bool isDefault)
{
    auto xml = set.createXml (rootTag);
    xml->setAttribute ("version", 1);
    xml->setAttribute ("default", isDefault);
    return file.getParentDirectory().createDirectory().wasOk() && xml->writeTo (file); // writes via a temporary file
}

inline bool isDefault (const File& file)
{
    auto xml = readXml (file);
    return xml != nullptr && xml->getBoolAttribute ("default", false);
}

// Marks one save state as the default (none: an empty File) and unmarks all others.
inline void setDefault (const File& file)
{
    for (auto& s : list())
    {
        const bool wanted = s.file == file;
        if (s.isDefault == wanted)
            continue;
        if (auto xml = readXml (s.file))
        {
            xml->setAttribute ("default", wanted);
            xml->writeTo (s.file);
        }
    }
}

//==============================================================================
// The cache: plugin list of the VST3 scan and the startup crash guard.
inline std::unique_ptr<PropertiesFile> openCache()
{
    PropertiesFile::Options o;
    o.applicationName = appName;
    o.storageFormat = PropertiesFile::storeAsXML;
    o.millisecondsBeforeSaving = 0;
    const auto file = baseFolder().getChildFile (String (appName) + ".cache");
    file.getParentDirectory().createDirectory();
    return std::make_unique<PropertiesFile> (file, o);
}

//==============================================================================
// Version 2.1 and older kept everything in "Head Tracking Host.settings" (settings of every
// plugin, five headphone correction slots, the plugin list). On the first start of this version
// it becomes the save state "Default" (with the plugin that was loaded last and the headphone
// correction that was chosen); the plugin list moves to the cache. The old files are removed.
// (The user folder may already have been renamed to "Virtual Surround Host", see
// migrateFromHeadTrackingHost, so both are looked at.)
inline File oldSettingsFile()
{
    const String name = String (oldAppName) + ".settings";
    for (auto& f : { baseFolder().getChildFile (name), userFolder (appName).getChildFile (name),
                     userFolder (oldAppName).getChildFile (name) })
        if (f.existsAsFile())
            return f;
    return {};
}

inline void migrateOldSettings (PropertiesFile& cache)
{
    const auto oldFile = oldSettingsFile();
    if (! oldFile.existsAsFile() || ! list().empty())
        return;

    PropertiesFile::Options o;
    o.applicationName = oldAppName;
    PropertiesFile old (oldFile, o);

    // Conversions older versions did at startup.
    if (! old.getBoolValue ("iemDefaults", false) && old.getIntValue ("oscPort", 8000) == 8000)
        old.setValue ("oscPort", 9000);
    if (! old.getBoolValue ("pitchConvention2", false))
    {
        for (auto& key : StringArray (old.getAllProperties().getAllKeys()))   // a copy: the loop changes them
            if (key.endsWith (".invertPitch"))
                old.setValue (key, ! old.getBoolValue (key));
        for (auto& key : StringArray (old.getAllProperties().getAllKeys()))   // a copy: the loop changes them
            if (key.endsWith (".paramPitch") || key.endsWith (".state"))
            {
                const auto prefix = key.upToLastOccurrenceOf (".", false, false);
                if (! old.containsKey (prefix + ".invertPitch"))
                    old.setValue (prefix + ".invertPitch", false);
            }
    }

    // Plugin list -> cache.
    if (auto xml = old.getXmlValue ("knownPlugins"))
        cache.setValue ("knownPlugins", xml.get());
    cache.setValue ("pluginsScanned", old.getBoolValue ("pluginsScanned", false));
    cache.saveIfNeeded();

    PropertySet state;
    for (auto key : { "layout", "speakerSim", "inputMap", "swapSurrounds", "autoeqEnabled", "volumeKeysFollow",
                      "headTracking", "oscPort", "headIndicator", "autoReconnect", "flexAsioStartSound",
                      "mixRearInto51", "audioDevice", "pluginPath", "pluginName" })
        if (old.containsKey (key))
            state.setValue (key, old.getValue (key));

    // The chosen headphone correction slot.
    const auto slot = "autoeqSlot" + String (old.getIntValue ("autoeqSlot", 0) + 1) + ".";
    if (old.containsKey (slot + "text"))
    {
        state.setValue ("eq.name", old.getValue (slot + "name"));
        state.setValue ("eq.text", old.getValue (slot + "text"));
    }

    // Settings of the plugin that was loaded last ("plugin.<id>.<setting>" -> "plugin.<setting>").
    const auto sub = old.getValue ("pluginName");
    const auto id = sub.isNotEmpty() ? sub : File (old.getValue ("pluginPath")).getFileNameWithoutExtension();
    if (id.isNotEmpty())
    {
        const auto prefix = "plugin." + id.removeCharacters (" .") + ".";
        for (auto& key : StringArray (old.getAllProperties().getAllKeys()))   // a copy: the loop changes them
            if (key.startsWith (prefix))
                state.setValue ("plugin." + key.substring (prefix.length()), old.getValue (key));
    }

    const bool written = write (fileFor ("Default"), state, true);
    old.setNeedsToBeSaved (false); // never write the converted values back into the old file
    if (written)
    {
        oldFile.deleteFile();
        for (auto name : { "Head Tracking Host AutoEq index.md", "Head Tracking Host AutoEq recommended.md" })
            oldFile.getSiblingFile (name).deleteFile();
    }
}

//==============================================================================
// Version 3.0 renamed the app from "Head Tracking Host" to "Virtual Surround Host". At every
// start (before the cache is opened), files left by the old version are taken over, so updating
// is just putting the new program next to the old files:
// - the folder "Head Tracking Host" in the user folder (used when the program's folder is not
//   writable) becomes "Virtual Surround Host",
// - "Head Tracking Host.cache" becomes "Virtual Surround Host.cache" (plugin list, options),
// - every "<name>.hthstate" becomes "<name>.vshstate" (with "HTH Direct" -> "VSH Direct").
// Nothing is overwritten: if a file with the new name already exists, the old one is kept.
inline void migrateFromHeadTrackingHost()
{
    const auto oldUser = userFolder (oldAppName);
    const auto newUser = userFolder (appName);
    if (oldUser.isDirectory() && ! newUser.exists())
        oldUser.moveFileTo (newUser);

    for (auto& base : { baseFolder(), newUser })
    {
        if (! base.isDirectory())
            continue;
        const auto oldCache = base.getChildFile (String (oldAppName) + ".cache");
        const auto newCache = base.getChildFile (String (appName) + ".cache");
        if (oldCache.existsAsFile() && ! newCache.exists())
            oldCache.moveFileTo (newCache);

        const auto states = base.getChildFile ("Save States");
        for (auto& f : states.findChildFiles (File::findFiles, false, String ("*") + oldExtension))
        {
            const auto target = f.withFileExtension (extension);
            if (target.exists())
                continue;
            auto set = read (f);
            if (set == nullptr)
                continue; // not a save state - left alone
            if (write (target, *set, isDefault (f)) && readXml (target) != nullptr)
                f.deleteFile();
        }
    }
}
} // namespace states
