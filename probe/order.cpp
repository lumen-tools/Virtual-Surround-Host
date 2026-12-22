// Which BlackHole channels carry sound, over time. One line per change.
#include <CoreAudio/CoreAudio.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>
static std::atomic<float> peak[16];
static OSStatus io (AudioObjectID, const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp*, AudioBufferList*, const AudioTimeStamp*, void*)
{ for (UInt32 b = 0; b < in->mNumberBuffers; ++b) { auto& f = in->mBuffers[b]; auto* d = (const float*) f.mData; for (UInt32 i = 0; i < f.mDataByteSize / 4; ++i) { int c = i % f.mNumberChannels; if (c < 16 && fabsf (d[i]) > peak[c]) peak[c] = fabsf (d[i]); } } return 0; }
int main (int, char** a)
{
    AudioObjectPropertyAddress list { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 }; UInt32 size = 0; AudioObjectID dev = 0;
    AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &list, 0, nullptr, &size); std::vector<AudioObjectID> ids (size / 4); AudioObjectGetPropertyData (kAudioObjectSystemObject, &list, 0, nullptr, &size, ids.data());
    for (auto id : ids) { AudioObjectPropertyAddress w { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, 0 }; CFStringRef s = nullptr; size = sizeof (s); AudioObjectGetPropertyData (id, &w, 0, nullptr, &size, &s); char b[256] = {}; if (s) CFStringGetCString (s, b, 256, kCFStringEncodingUTF8); if (strncmp (b, "BlackHole", 9) == 0) dev = id; }
    AudioDeviceIOProcID p; AudioDeviceCreateIOProcID (dev, io, nullptr, &p); AudioDeviceStart (dev, p); std::string last, out;
    for (int t = 0; t < atoi (a[1]) * 5; ++t) { usleep (200000); std::string now; for (int c = 0; c < 16; ++c) { const float v = peak[c].exchange (0); if (v > 0.03f) { char x[24]; snprintf (x, 24, "%s%d", now.empty() ? "" : "+", c + 1); now += x; } } if (now != last && ! now.empty()) out += " " + now; last = now; }
    AudioDeviceStop (dev, p); printf ("%s\n", out.empty() ? " silence" : out.c_str());
}
