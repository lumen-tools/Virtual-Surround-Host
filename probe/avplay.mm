#import <AVFoundation/AVFoundation.h>
int main (int, char** a) { @autoreleasepool { AVPlayer* p = [AVPlayer playerWithURL:[NSURL fileURLWithPath:@(a[1])]]; [p play]; [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:atof (a[2])]]; if (p.error || p.currentItem.error) NSLog (@"%@ %@", p.error, p.currentItem.error); } }
