#pragma once

#include "common.h"

struct ViewerOptions {
    std::wstring path;           // an image, a folder, or empty
    std::wstring benchmarkFile;  // when set: time startup and navigation, append results here, then exit
};

// Runs the Quick View window until it closes.
int RunViewer(HINSTANCE instance, const ViewerOptions& options, int showCommand);
