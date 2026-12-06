#pragma once
#include "decoder.h"

// Shared opening path for viewer, editor and export. Native readers never modify sources.
HRESULT OpenImageFrame(IWICImagingFactory* factory, const std::wstring& path, UINT page,
                       ComPtr<IWICBitmapFrameDecode>& frame, UINT& pages);
