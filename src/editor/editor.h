#pragma once

#include "common.h"

// VeloEdit.exe: Edit mode. Opens one image for adjustments, crop and
// straighten, and saves the result as a copy.
int RunEditor(HINSTANCE instance, const std::wstring& path, int showCommand,
              const std::vector<std::wstring>& batch = {});
