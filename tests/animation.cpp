#include "animation.h"
#include "nativeformats.h"
#include <cstdio>
#include <stdexcept>
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); std::printf("PASS: %s\n", message); }
int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        std::vector<BYTE> bytes{'G','I','F','8','9','a',3,0,1,0,0x81,0,0,
            0,0,0, 255,0,0, 0,255,0, 0,0,255,
            0x21,0xff,11,'N','E','T','S','C','A','P','E','2','.','0',3,1,0,0,0};
        auto frame = [&](BYTE left, BYTE color, BYTE disposal, BYTE delay) {
            const unsigned codes = 4 | (unsigned(color) << 3) | (5 << 6);
            const BYTE block[] = {0x21,0xf9,4,BYTE((disposal << 2) | 1),delay,0,0,0,
                0x2c,left,0,0,0,1,0,1,0,0,2,2,BYTE(codes),BYTE(codes >> 8),0};
            bytes.insert(bytes.end(), std::begin(block), std::end(block));
        };
        frame(0,1,1,10); frame(1,2,3,20); frame(2,3,2,30); frame(1,2,1,40); bytes.push_back(0x3b);
        wchar_t cwd[4096]; GetCurrentDirectoryW(4096,cwd);
        const auto path = JoinPath(cwd, L"build\\animation-fixture.gif");
        FILE* file = nullptr; _wfopen_s(&file,path.c_str(),L"wb"); Check(file != nullptr,"GIF fixture created");
        fwrite(bytes.data(),1,bytes.size(),file); fclose(file);
        ComPtr<IWICImagingFactory> factory;
        CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
        DecodeRequest request{path,0,false,100,100,true,false,true}; DecodeResult result;
        Check(SUCCEEDED(DecodeGif(factory.Get(),request,result)),"animated GIF decodes");
        Check(result.storedW == 3 && result.pixW == 3 && result.animation.size() == 4,"GIF logical canvas used for all partial frames");
        Check(result.animationLoops == 0 && result.animation[1].delayMs == 200,"GIF loop extension and frame delays retained");
        auto& a = result.animation;
        Check(a[0].pixels[2] == 255 && a[0].pixels[7] == 0,"first GIF frame has transparent canvas");
        Check(a[1].pixels[2] == 255 && a[1].pixels[5] == 255,"GIF frames composite over retained pixels");
        Check(a[2].pixels[7] == 0 && a[2].pixels[8] == 255,"restore previous disposal removes temporary frame");
        Check(a[3].pixels[11] == 0 && a[3].pixels[5] == 255,"restore background disposal clears frame rectangle");
        request.animation = false; DecodeResult still;
        Check(SUCCEEDED(DecodeGif(factory.Get(),request,still)) && still.animation.empty() && still.pixels == a[0].pixels,
            "thumbnail uses same composited first frame without caching animation");
        ComPtr<IWICBitmapFrameDecode> editFrame; UINT pages = 0, editW = 0, editH = 0;
        Check(SUCCEEDED(OpenImageFrame(factory.Get(),path,0,editFrame,pages)), "GIF editor/export frame opens");
        editFrame->GetSize(&editW,&editH);
        Check(editW == 3 && editH == 1, "GIF editing and export use the same logical canvas as playback");
        request.maxW = 2; DecodeResult scaled;
        Check(SUCCEEDED(DecodeGif(factory.Get(),request,scaled)) && scaled.pixW == 2,"GIF preview scales after composition");
    } catch(const std::exception& error) { std::fprintf(stderr,"FAIL: %s\n",error.what()); return 1; }
    CoUninitialize();
}
