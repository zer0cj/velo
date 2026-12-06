#pragma once

#include "common.h"

// True when this exe is the copy the installer put in place. Development builds
// never register themselves or ask to become the default.
bool IsInstalledCopy();

// Registers Velo for the current user as an app that can open every supported
// image type, so it appears in Settings > Default apps and in Open with. Windows
// doesn't let apps make themselves the default; the user confirms that in Settings.
void RegisterVelo();

// Supported extensions (without the dot) that currently open with another app.
std::vector<std::wstring> ExtensionsNotUsingVelo();

// "JPEG, PNG and 3 more types" for a list of extensions.
std::wstring DescribeImageTypes(const std::vector<std::wstring>& extensions);

// Opens Velo's page in Settings > Default apps.
void OpenDefaultAppsSettings();
