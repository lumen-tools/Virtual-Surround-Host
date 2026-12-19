// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Diagnose build only (VSH_ASAN): settings of AddressSanitizer. On the first wrong memory access
// it stops the app and writes its report to the desktop ("VSH-Fehlerbericht.<number>").

#include <cstdio>
#include <cstdlib>

extern "C" const char* __asan_default_options()
{
    static char options[1024];
    const char* home = std::getenv ("HOME");
    std::snprintf (options, sizeof (options),
                   "abort_on_error=1:halt_on_error=1:detect_container_overflow=0:detect_odr_violation=0:"
                   "detect_leaks=0:print_summary=1:log_path=%s/Desktop/VSH-Fehlerbericht",
                   home != nullptr ? home : "/tmp");
    return options;
}
