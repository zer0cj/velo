#pragma once

#include "common.h"

struct ViewerOptions {
    std::wstring path;           // an image, a folder, or empty
    std::wstring benchmarkFile;  // when set: time startup and navigation, append results here, then exit
    bool explorer = false;       // start in Explorer rather than Quick View (Quick edit's Explorer button)
};

// Runs the Quick View window until it closes.
int RunViewer(HINSTANCE instance, const ViewerOptions& options, int showCommand);
