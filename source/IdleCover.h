#pragma once
#include <windows.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <winrt/base.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

// Include after Surface, MAX_ART and MAX_BYTES. No persistent decoder or bitmap
// cache: the caller owns the returned surface and can release it while playing.
namespace IdleCover {
enum class PickResult { Selected, Cancelled, Failed };

inline std::wstring CachePath(const std::wstring& settingsPath) {
    auto path=std::filesystem::path(settingsPath);
    path.replace_extension(L".idle.png");
    return path.wstring();
}

namespace detail {
struct Apartment {
    HRESULT status=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    Apartment(){if(FAILED(status)&&status!=RPC_E_CHANGED_MODE)winrt::check_hresult(status);}
    ~Apartment(){if(SUCCEEDED(status))CoUninitialize();}
};
struct File {
    HANDLE value=INVALID_HANDLE_VALUE;
    ~File(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
};
struct TemporaryFile {
    std::wstring path;
    ~TemporaryFile(){if(!path.empty())DeleteFileW(path.c_str());}
};
struct ImageError {const wchar_t* message;};

inline std::vector<BYTE> ReadFileBytes(const std::wstring& path,DWORD maximum) {
    File file;
    file.value=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(file.value==INVALID_HANDLE_VALUE)throw ImageError{L"无法打开这张图片。"};
    LARGE_INTEGER length{};
    if(!GetFileSizeEx(file.value,&length)||length.QuadPart<=0)throw ImageError{L"图片文件为空或无法读取。"};
    if(length.QuadPart>maximum)throw ImageError{L"图片文件过大，请选择 12 MB 以内的图片。"};
    std::vector<BYTE> bytes(static_cast<size_t>(length.QuadPart));
    DWORD received=0;
    if(!ReadFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&received,nullptr)||received!=bytes.size())
        throw ImageError{L"图片读取失败，请重新选择。"};
    return bytes;
}

inline WICBitmapTransformOptions Orientation(IWICBitmapFrameDecode* frame) {
    winrt::com_ptr<IWICMetadataQueryReader> reader;
    if(FAILED(frame->GetMetadataQueryReader(reader.put())))return WICBitmapTransformRotate0;
    unsigned orientation=1;
    for(const wchar_t* query:{L"/app1/ifd/{ushort=274}",L"/ifd/{ushort=274}"}) {
        PROPVARIANT value{};
        HRESULT result=reader->GetMetadataByName(query,&value);
        if(SUCCEEDED(result)) {
            if(value.vt==VT_UI2)orientation=value.uiVal;
            else if(value.vt==VT_UI4)orientation=value.ulVal;
        }
        PropVariantClear(&value);
        if(SUCCEEDED(result))break;
    }
    switch(orientation) {
    case 2:return WICBitmapTransformFlipHorizontal;
    case 3:return WICBitmapTransformRotate180;
    case 4:return WICBitmapTransformFlipVertical;
    case 5:return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270|WICBitmapTransformFlipHorizontal);
    case 6:return WICBitmapTransformRotate90;
    case 7:return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90|WICBitmapTransformFlipHorizontal);
    case 8:return WICBitmapTransformRotate270;
    default:return WICBitmapTransformRotate0;
    }
}

inline std::unique_ptr<Surface> DecodeSquare(const std::vector<BYTE>& bytes,IWICImagingFactory* factory) {
    winrt::com_ptr<IWICStream> stream;
    winrt::check_hresult(factory->CreateStream(stream.put()));
    winrt::check_hresult(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size())));
    winrt::com_ptr<IWICBitmapDecoder> decoder;
    winrt::check_hresult(factory->CreateDecoderFromStream(stream.get(),nullptr,WICDecodeMetadataCacheOnDemand,decoder.put()));
    winrt::com_ptr<IWICBitmapFrameDecode> frame;
    winrt::check_hresult(decoder->GetFrame(0,frame.put()));
    UINT width=0,height=0;
    winrt::check_hresult(frame->GetSize(&width,&height));
    if(!width||!height||width>16384||height>16384||uint64_t(width)*height>64000000ULL)
        throw ImageError{L"图片尺寸过大，请选择较小的图片。"};
    winrt::com_ptr<IWICBitmapSource> source=frame.as<IWICBitmapSource>();
    auto orientation=Orientation(frame.get());
    if(orientation!=WICBitmapTransformRotate0) {
        winrt::com_ptr<IWICBitmapFlipRotator> rotate;
        winrt::check_hresult(factory->CreateBitmapFlipRotator(rotate.put()));
        winrt::check_hresult(rotate->Initialize(source.get(),orientation));
        source=rotate.as<IWICBitmapSource>();
        winrt::check_hresult(source->GetSize(&width,&height));
    }
    // Crop before downsampling so wide photos retain their square's resolution.
    UINT crop=std::min(width,height),size=std::min(crop,UINT(MAX_ART));
    winrt::com_ptr<IWICBitmapClipper> clip;
    winrt::check_hresult(factory->CreateBitmapClipper(clip.put()));
    WICRect area{int((width-crop)/2),int((height-crop)/2),int(crop),int(crop)};
    winrt::check_hresult(clip->Initialize(source.get(),&area));
    source=clip.as<IWICBitmapSource>();
    if(size!=crop) {
        winrt::com_ptr<IWICBitmapScaler> scaler;
        winrt::check_hresult(factory->CreateBitmapScaler(scaler.put()));
        winrt::check_hresult(scaler->Initialize(source.get(),size,size,WICBitmapInterpolationModeHighQualityCubic));
        source=scaler.as<IWICBitmapSource>();
    }
    winrt::com_ptr<IWICFormatConverter> converter;
    winrt::check_hresult(factory->CreateFormatConverter(converter.put()));
    winrt::check_hresult(converter->Initialize(source.get(),GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    auto surface=std::make_unique<Surface>(int(size),int(size));
    auto pixels=static_cast<BYTE*>(surface->bits);
    winrt::check_hresult(converter->CopyPixels(nullptr,size*4,size*size*4,pixels));
    for(size_t i=0;i<size_t(size)*size*4;i+=4) {
        unsigned alpha=pixels[i+3];
        for(int c=0;c<3;++c)pixels[i+c]=BYTE(pixels[i+c]+24*(255-alpha)/255);
        pixels[i+3]=255;
    }
    return surface;
}

inline void SavePng(Surface& surface,const std::wstring& destination,IWICImagingFactory* factory) {
    GUID unique{};
    winrt::check_hresult(CoCreateGuid(&unique));
    wchar_t suffix[40]{};
    if(!StringFromGUID2(unique,suffix,int(std::size(suffix))))throw winrt::hresult_error(E_FAIL);
    TemporaryFile temporary{destination+L"."+suffix+L".tmp"};
    {
        // Keep all encoder/file handles inside this scope before atomic replace.
        winrt::com_ptr<IWICStream> stream;
        winrt::check_hresult(factory->CreateStream(stream.put()));
        winrt::check_hresult(stream->InitializeFromFilename(temporary.path.c_str(),GENERIC_WRITE));
        winrt::com_ptr<IWICBitmapEncoder> encoder;
        winrt::check_hresult(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,encoder.put()));
        winrt::check_hresult(encoder->Initialize(stream.get(),WICBitmapEncoderNoCache));
        winrt::com_ptr<IWICBitmapFrameEncode> frame;
        winrt::check_hresult(encoder->CreateNewFrame(frame.put(),nullptr));
        winrt::check_hresult(frame->Initialize(nullptr));
        winrt::check_hresult(frame->SetSize(surface.w,surface.h));
        WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
        winrt::check_hresult(frame->SetPixelFormat(&format));
        if(format!=GUID_WICPixelFormat32bppBGRA)throw winrt::hresult_error(E_UNEXPECTED);
        winrt::check_hresult(frame->WritePixels(surface.h,surface.w*4,surface.w*surface.h*4,static_cast<BYTE*>(surface.bits)));
        winrt::check_hresult(frame->Commit());
        winrt::check_hresult(encoder->Commit());
    }
    if(!MoveFileExW(temporary.path.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(GetLastError()));
    temporary.path.clear();
}

inline winrt::com_ptr<IWICImagingFactory> Factory() {
    winrt::com_ptr<IWICImagingFactory> factory;
    winrt::check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
        __uuidof(IWICImagingFactory),factory.put_void()));
    return factory;
}
} // namespace detail

inline PickResult ChooseFile(HWND owner,std::wstring& selected,std::wstring& error) noexcept {
    error.clear();
    try {
        detail::Apartment apartment;
        // The native picker needs an STA UI thread. Do not silently change an
        // existing MTA apartment or display a dialog on a worker thread.
        winrt::check_hresult(apartment.status);
        winrt::com_ptr<IFileOpenDialog> dialog;
        winrt::check_hresult(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,
            __uuidof(IFileOpenDialog),dialog.put_void()));
        DWORD options=0;
        winrt::check_hresult(dialog->GetOptions(&options));
        winrt::check_hresult(dialog->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR|FOS_DONTADDTORECENT));
        const COMDLG_FILTERSPEC types[]={{L"图片",L"*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff;*.webp"},{L"所有文件",L"*.*"}};
        winrt::check_hresult(dialog->SetFileTypes(UINT(std::size(types)),types));
        winrt::check_hresult(dialog->SetTitle(L"选择等待背景"));
        winrt::check_hresult(dialog->SetOkButtonLabel(L"使用图片"));
        HRESULT status=dialog->Show(owner);
        if(status==HRESULT_FROM_WIN32(ERROR_CANCELLED))return PickResult::Cancelled;
        winrt::check_hresult(status);
        winrt::com_ptr<IShellItem> item;
        winrt::check_hresult(dialog->GetResult(item.put()));
        PWSTR path=nullptr;
        winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH,&path));
        std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> owned(path,CoTaskMemFree);
        selected.assign(path);
        return PickResult::Selected;
    } catch(...) {
        error=L"无法打开图片选择窗口，请重试。";
        return PickResult::Failed;
    }
}

inline std::unique_ptr<Surface> Import(const std::wstring& source,const std::wstring& settingsPath,std::wstring& error) noexcept {
    error.clear();
    try {
        detail::Apartment apartment;
        auto factory=detail::Factory();
        auto surface=detail::DecodeSquare(detail::ReadFileBytes(source,MAX_BYTES),factory.get());
        try {detail::SavePng(*surface,CachePath(settingsPath),factory.get());}
        catch(...) {throw detail::ImageError{L"无法保存图片，请检查云吞所在文件夹是否可写。"};}
        return surface;
    } catch(detail::ImageError const& e) {error=e.message;}
      catch(std::bad_alloc const&) {error=L"内存不足，无法载入这张图片。";}
      catch(...) {error=L"无法读取这张图片，请选择其他图片。";}
    return nullptr;
}

inline std::unique_ptr<Surface> Load(const std::wstring& settingsPath,std::wstring* error=nullptr) noexcept {
    if(error)error->clear();
    try {
        detail::Apartment apartment;
        auto factory=detail::Factory();
        // A lossless 2048px PNG can exceed the selected-source 12 MB bound.
        return detail::DecodeSquare(detail::ReadFileBytes(CachePath(settingsPath),20*1024*1024),factory.get());
    } catch(...) {if(error)*error=L"无法读取等待背景，请重新选择图片。";}
    return nullptr;
}
} // namespace IdleCover
