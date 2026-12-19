// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Diagnose build only (VSH_ASAN): settings of AddressSanitizer. On the first wrong memory access
// it stops the app and writes its report to the desktop (see setAsanReportFolder).
//
// __asan_default_options runs while AddressSanitizer is still starting: it only returns fixed
// text and calls nothing (calling printf there stopped the app right at launch).

#include <sanitizer/common_interface_defs.h>
#include <string>

extern "C" __attribute__ ((no_sanitize ("address"))) const char* __asan_default_options()
{
    return "abort_on_error=1:halt_on_error=1:detect_container_overflow=0:detect_odr_violation=0:"
           "detect_leaks=0:print_summary=1";
}

// Called once the app runs: the report goes to "<folder>/VSH-Fehlerbericht.<number>".
void setAsanReportFolder (const std::string& folder)
{
    static std::string path; // must stay valid
    path = folder + "/VSH-Fehlerbericht";
    __sanitizer_set_report_path (path.c_str());
}
