#include "../Source/CableSetup.h"
#include <cstdio>
#include <cstdlib>
int main (int, char** a) { printf ("SET %s: %d\n", a[1], cablesetup::set ("BlackHole 16ch", atoi (a[1]))); }
