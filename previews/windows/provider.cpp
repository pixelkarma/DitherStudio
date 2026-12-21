#define NOMINMAX
#include <windows.h>

#include "../header.h"
#include <algorithm>
#include <memory>
#include <propsys.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <wrl.h>
#include <wrl/module.h>

using namespace Microsoft::WRL;
#define CHECK_HR(expr)                                                         \
  do {                                                                         \
    HRESULT hr_ = (expr);                                                      \
    if (FAILED(hr_))                                                           \
      return hr_;                                                              \
  } while (false)

class __declspec(uuid("01F9BE6C-CE53-47C3-BB71-BB97B8BCE461"))
StudioProvider final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IInitializeWithStream,
                          IThumbnailProvider> {
  ComPtr<IStream> input;

public:
  HRESULT STDMETHODCALLTYPE Initialize(IStream *stream, DWORD) override {
    if (!stream)
      return E_INVALIDARG;
    if (input)
      return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    input = stream;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetThumbnail(UINT size, HBITMAP *bitmap,
                                         WTS_ALPHATYPE *alpha) override {
    if (!bitmap || !alpha || !size)
      return E_INVALIDARG;
    *bitmap = nullptr;
    *alpha = WTSAT_UNKNOWN;
    if (!input)
      return E_UNEXPECTED;
    CHECK_HR(input->Seek({}, STREAM_SEEK_SET, nullptr));
    BYTE header[8];
    ULONG count = 0;
    CHECK_HR(input->Read(header, 8, &count));
    unsigned n = count == 8 ? Preview::length(header) : 0;
    if (!n)
      return WINCODEC_ERR_BADIMAGE;
    std::unique_ptr<BYTE[]> png(new (std::nothrow) BYTE[n]);
    if (!png)
      return E_OUTOFMEMORY;
    CHECK_HR(input->Read(png.get(), n, &count));
    if (count != n || !Preview::valid(png.get()))
      return WINCODEC_ERR_BADIMAGE;

    ComPtr<IWICImagingFactory> factory;
    CHECK_HR(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                              CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> stream;
    CHECK_HR(factory->CreateStream(&stream));
    CHECK_HR(stream->InitializeFromMemory(png.get(), n));
    ComPtr<IWICBitmapDecoder> decoder;
    CHECK_HR(
        factory->CreateDecoder(GUID_ContainerFormatPng, nullptr, &decoder));
    CHECK_HR(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand));
    ComPtr<IWICBitmapFrameDecode> frame;
    CHECK_HR(decoder->GetFrame(0, &frame));
    UINT w, h;
    CHECK_HR(frame->GetSize(&w, &h));
    if (!w || !h || w > Preview::limit || h > Preview::limit)
      return WINCODEC_ERR_BADIMAGE;
    ComPtr<IWICBitmapSource> source = frame;
    UINT longest = std::max(w, h);
    if (size < longest) {
      w = std::max(1u, w * size / longest);
      h = std::max(1u, h * size / longest);
      ComPtr<IWICBitmapScaler> scaled;
      CHECK_HR(factory->CreateBitmapScaler(&scaled));
      CHECK_HR(scaled->Initialize(frame.Get(), w, h,
                                  WICBitmapInterpolationModeFant));
      source = scaled;
    }
    ComPtr<IWICBitmapSource> pixels;
    CHECK_HR(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source.Get(),
                                    &pixels));
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -static_cast<LONG>(h);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *data = nullptr;
    auto dib =
        CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    if (!dib)
      return E_OUTOFMEMORY;
    HRESULT hr = pixels->CopyPixels(nullptr, 4 * w, 4 * w * h,
                                    static_cast<BYTE *>(data));
    if (FAILED(hr)) {
      DeleteObject(dib);
      return hr;
    }
    *bitmap = dib;
    *alpha = WTSAT_ARGB;
    return S_OK;
  }
};
CoCreatableClass(StudioProvider);
STDAPI DllGetClassObject(REFCLSID id, REFIID iid, void **result) {
  return Module<InProc>::GetModule().GetClassObject(id, iid, result);
}
STDAPI DllCanUnloadNow() {
  return Module<InProc>::GetModule().Terminate() ? S_OK : S_FALSE;
}
