#include "../Source/CableSetup.h"
#include <CoreAudio/CoreAudio.h>
#include <cstddef>
#include <cstdio>
#include <vector>
#include <unistd.h>
static AudioObjectPropertyAddress L { kAudioDevicePropertyPreferredChannelLayout, kAudioObjectPropertyScopeOutput, 0 };
static AudioObjectID dev;
static std::vector<int> show (const char* t)
{
    usleep (300000); UInt32 size = 0; AudioObjectGetPropertyDataSize (dev, &L, 0, nullptr, &size); std::vector<char> raw (size + 64);
    OSStatus e = AudioObjectGetPropertyData (dev, &L, 0, nullptr, &size, raw.data()); auto* l = (AudioChannelLayout*) raw.data();
    printf ("%-22s err %d tag %u count %u:", t, (int) e, l->mChannelLayoutTag, l->mNumberChannelDescriptions); std::vector<int> v;
    for (UInt32 i = 0; i < l->mNumberChannelDescriptions; ++i) { v.push_back ((int) l->mChannelDescriptions[i].mChannelLabel); printf (" %d", v.back()); } puts (""); return v;
}
int main()
{
    AudioObjectPropertyAddress list { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 }; UInt32 size = 0;
    AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &list, 0, nullptr, &size); std::vector<AudioObjectID> ids (size / 4);
    AudioObjectGetPropertyData (kAudioObjectSystemObject, &list, 0, nullptr, &size, ids.data()); std::string name;
    for (auto id : ids) { AudioObjectPropertyAddress w { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, 0 }; CFStringRef s = nullptr; size = sizeof (s);
        AudioObjectGetPropertyData (id, &w, 0, nullptr, &size, &s); char b[256] = {}; if (s) CFStringGetCString (s, b, 256, kCFStringEncodingUTF8); printf ("device: %s\n", b); if (std::string (b).find ("BlackHole") == 0) { dev = id; name = b; } }
    if (name.empty()) { puts ("no BlackHole"); return 2; }
    int bad = 0; auto expect = [&] (const std::vector<int>& got, std::vector<int> want) { bool ok = got == want; puts (ok ? "   ok" : "   WRONG"); bad += ! ok; };
    show ("fresh");
    // As 3.5.x wrote it: 16 entries, 8 of them nameless.
    { std::vector<char> raw (offsetof (AudioChannelLayout, mChannelDescriptions) + 16 * sizeof (AudioChannelDescription), 0); auto* l = (AudioChannelLayout*) raw.data(); l->mNumberChannelDescriptions = 16;
      const UInt32 o[] { 1, 2, 3, 4, 5, 6, 33, 34 }; for (int i = 0; i < 16; ++i) l->mChannelDescriptions[i].mChannelLabel = i < 8 ? o[i] : kAudioChannelLabel_Unknown;
      printf ("old write: %d\n", (int) AudioObjectSetPropertyData (dev, &L, 0, nullptr, (UInt32) raw.size(), raw.data())); }
    show ("as 3.5.x");
    printf ("repair: %d\n", cablesetup::repair (name)); expect (show ("repaired"), { 1, 2, 3, 4, 5, 6, 33, 34 });
    printf ("again: %d\n", cablesetup::repair (name));
    printf ("set 2: %d\n", cablesetup::set (name, 2)); expect (show ("stereo"), { 1, 2 });
    printf ("set 6: %d\n", cablesetup::set (name, 6)); expect (show ("5.1"), { 1, 2, 3, 4, 5, 6 });
    printf ("set 8: %d\n", cablesetup::set (name, 8)); expect (show ("7.1"), { 1, 2, 3, 4, 5, 6, 33, 34 });
    return bad;
}
