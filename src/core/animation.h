#pragma once
#include "decoder.h"
// GIF frames are composited on the logical canvas before preview scaling.
HRESULT DecodeGif(IWICImagingFactory* factory, const DecodeRequest& request, DecodeResult& output);
