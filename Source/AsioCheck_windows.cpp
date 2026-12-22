// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Windows: starts the invisible copy of the app (see AsioCheck.h).
#include <functional>
#include <string>
#include <vector>
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

namespace vsh
{
int runHiddenCopy (const std::wstring& arguments, int timeLimitMs, const std::function<bool()>& cancelled)
{
    // Messages like "Device not found", which some drivers show, stay on this desktop.
    static const HDESK desktop = CreateDesktopW (L"VshAsioCheck", nullptr, nullptr, 0, GENERIC_ALL, nullptr);

    std::vector<wchar_t> path (32768);
    if (GetModuleFileNameW (nullptr, path.data(), (DWORD) path.size()) == 0)
        return -1;
    std::wstring command = L"\"" + std::wstring (path.data()) + L"\" " + arguments;
    std::vector<wchar_t> line (command.begin(), command.end());
    line.push_back (0);

    wchar_t desktopName[] = L"VshAsioCheck";
    STARTUPINFOW start {};
    start.cb = sizeof (start);
    if (desktop != nullptr)
        start.lpDesktop = desktopName;
    PROCESS_INFORMATION process {};
    if (! CreateProcessW (nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process))
        return -1;

    // Ends together with the app, whatever happens.
    const HANDLE job = CreateJobObjectW (nullptr, nullptr);
    if (job != nullptr)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        SetInformationJobObject (job, JobObjectExtendedLimitInformation, &limits, sizeof (limits));
        AssignProcessToJobObject (job, process.hProcess);
    }
    DWORD code = (DWORD) -1;
    bool ended = false;
    for (int waited = 0; waited < timeLimitMs && ! cancelled(); waited += 50)
        if (WaitForSingleObject (process.hProcess, 50) == WAIT_OBJECT_0)
        {
            GetExitCodeProcess (process.hProcess, &code);
            ended = true;
            break;
        }
    if (! ended)
        TerminateProcess (process.hProcess, 1);
    CloseHandle (process.hThread);
    CloseHandle (process.hProcess);
    if (job != nullptr)
        CloseHandle (job);
    return ended ? (int) code : -1;
}
} // namespace vsh
