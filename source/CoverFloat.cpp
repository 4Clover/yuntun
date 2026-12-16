// CoverFloat: native Win32, event-driven GSMTC, bounded WIC artwork decoding.
// Build with source/build.ps1. Windows 10 1809+ x64. No third-party runtime.
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <functional>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "AppInfo.h"
#include "RecordSwap.h"

using namespace winrt;
using Windows::Foundation::IAsyncOperation;
using namespace Windows::Media::Control;
using namespace Windows::Storage::Streams;
using Session = GlobalSystemMediaTransportControlsSession;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
constexpr UINT WM_ART = WM_APP + 1, WM_TRAY = WM_APP + 2, WM_FLIP_CARD = WM_APP + 3;
constexpr UINT WM_PLAYBACK=WM_APP+4,WM_MEDIA_RESULT=WM_APP+5;
constexpr UINT_PTR FADE_TIMER = 1;
constexpr int MAX_ART = 2048;
// Physical pixels, independent of desktop scaling. Small cards keep a small cache.
int ArtworkLimit(int pixels) {
    for(int limit:{768,1024,1536,MAX_ART})if(pixels<=limit)return limit;
    return MAX_ART;
}
constexpr DWORD MAX_BYTES = 12 * 1024 * 1024;
constexpr double FADE_MS = 440.0;
constexpr wchar_t CLASS_NAME[] = L"CoverFloat.Native.Window";
const std::wstring WAIT_TEXT = L"等待播放器";
const std::wstring WAIT_TRACK_TEXT = L"等待播放";
const std::wstring NO_ART_TEXT = L"这首歌暂无封面";
const std::wstring COVER_ERROR_TEXT = L"暂时无法读取封面";
std::wstring testSource;

bool IsIdleMessage(const std::wstring& message) {
    return message == WAIT_TEXT || message == WAIT_TRACK_TEXT ||
        message == NO_ART_TEXT || message == COVER_ERROR_TEXT;
}

int Clamp(int n, int lo, int hi) { return std::max(lo, std::min(n, hi)); }
std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return wchar_t(towlower(c)); });
    return s;
}
bool MatchesSource(const Session& session) {
    return testSource.empty() || Lower(std::wstring(session.SourceAppUserModelId())) == Lower(testSource);
}
uint64_t Hash(const std::vector<BYTE>& data) {
    uint64_t h = 14695981039346656037ULL;
    for (auto b : data) { h ^= b; h *= 1099511628211ULL; }
    return h;
}
struct Artwork {
    UINT width = 0, height = 0;
    std::vector<BYTE> pixels;
    std::wstring title, song, artist, message;
    std::wstring albumTitle, albumArtist;
    uint64_t hash = 0;
    int playback=-1;
    uint64_t generation = 0;
};
struct Shared {
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<uint64_t> generation{0};
    std::atomic<bool> rebuild{true};
    std::atomic<int> artLimit{768};
    std::mutex mutex;
    HWND hwnd = nullptr;
    std::unique_ptr<Artwork> latest;
    std::vector<int> commands;
    void Command(int value){
        {std::lock_guard<std::mutex> lock(mutex);if(commands.size()>=8)return;commands.push_back(value);}
        SetEvent(wake);
    }
    std::vector<int> TakeCommands(){std::lock_guard<std::mutex> lock(mutex);std::vector<int> result;result.swap(commands);return result;}
    ~Shared() { CloseHandle(stop); CloseHandle(wake); }
    void Signal() { ++generation; SetEvent(wake); }
    void Publish(std::unique_ptr<Artwork> result, uint64_t version) {
        std::lock_guard<std::mutex> lock(mutex);
        if (hwnd && version == generation && WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) {
            result->generation = version;
            latest = std::move(result); // One-slot mailbox: bursts never accumulate images.
            PostMessageW(hwnd, WM_ART, 0, 0);
        }
    }
};

// A finite wait that is interrupted immediately when the window exits.
// Completion owns its event, so cancelling cannot leave a dangling callback.
template<class T> T Await(IAsyncOperation<T> const& operation, const std::shared_ptr<Shared>& s) {
    auto done = std::shared_ptr<void>(CreateEventW(nullptr, TRUE, FALSE, nullptr), [](void* h) { CloseHandle(h); });
    operation.Completed([done](auto const&, auto const&) noexcept { SetEvent(done.get()); });
    HANDLE handles[] = {s->stop, done.get()};
    DWORD wait = WaitForMultipleObjects(2, handles, FALSE, 5000);
    if (wait != WAIT_OBJECT_0 + 1) {
        try { operation.Cancel(); } catch (...) {}
        throw hresult_error(HRESULT_FROM_WIN32(wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_CANCELLED));
    }
    return operation.GetResults();
}

void Decode(const std::vector<BYTE>& bytes, Artwork& art, IWICImagingFactory* factory, int limit=MAX_ART) {
    com_ptr<IWICStream> stream;
    check_hresult(factory->CreateStream(stream.put()));
    check_hresult(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size())));
    com_ptr<IWICBitmapDecoder> decoder;
    check_hresult(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put()));
    com_ptr<IWICBitmapFrameDecode> frame;
    check_hresult(decoder->GetFrame(0, frame.put()));
    UINT w = 0, h = 0;
    check_hresult(frame->GetSize(&w, &h));
    if (!w || !h || w > 16384 || h > 16384 || uint64_t(w) * h > 64000000ULL)
        throw hresult_error(E_INVALIDARG);
    double scale = std::min(1.0, double(Clamp(limit,1,MAX_ART)) / std::max(w, h));
    art.width = std::max(1u, UINT(w * scale));
    art.height = std::max(1u, UINT(h * scale));
    com_ptr<IWICBitmapScaler> scaler;
    check_hresult(factory->CreateBitmapScaler(scaler.put()));
    check_hresult(scaler->Initialize(frame.get(), art.width, art.height, WICBitmapInterpolationModeHighQualityCubic));
    com_ptr<IWICFormatConverter> converter;
    check_hresult(factory->CreateFormatConverter(converter.put()));
    check_hresult(converter->Initialize(scaler.get(), GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
    art.pixels.resize(size_t(art.width) * art.height * 4);
    check_hresult(converter->CopyPixels(nullptr, art.width * 4, static_cast<UINT>(art.pixels.size()), art.pixels.data()));
    // Flatten transparency against the window's charcoal background once.
    for (size_t i = 0; i < art.pixels.size(); i += 4) {
        unsigned a = art.pixels[i + 3];
        for (int c = 0; c < 3; ++c) art.pixels[i + c] = BYTE(art.pixels[i + c] + 24 * (255 - a) / 255);
        art.pixels[i + 3] = 255;
    }
    art.hash = Hash(art.pixels);
}

struct Binding {
    Session session{nullptr};
    Session::MediaPropertiesChanged_revoker media;
    Session::PlaybackInfoChanged_revoker playback;
};
#include "MediaTransport.h"

void Reader(std::shared_ptr<Shared> s) noexcept {
    try {
        init_apartment(apartment_type::multi_threaded);
        com_ptr<IWICImagingFactory> factory;
        check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), factory.put_void()));
        std::weak_ptr<Shared> weak = s;
        auto changed = [weak](auto const&, auto const&) noexcept { if (auto p = weak.lock()) p->Signal(); };
        Manager manager{nullptr};
        Manager::SessionsChanged_revoker sessionsEvent;
        Manager::CurrentSessionChanged_revoker currentEvent;
        std::vector<Binding> bindings;
        unsigned retries = 0;
        DWORD delay = 0;
        for (;;) {
            HANDLE events[] = {s->stop, s->wake};
            DWORD reason = WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, delay);
            if (reason == WAIT_OBJECT_0 || reason == WAIT_FAILED) break;
            if (reason == WAIT_OBJECT_0 + 1) retries = 0;
            uint64_t version = s->generation;
            delay = INFINITE;
            auto art = std::make_unique<Artwork>();
            bool retry = false;
            auto commands = s->TakeCommands();
            bool controlsHandled=false;
            try {
                if (!manager) {
                    manager = Await(Manager::RequestAsync(), s);
                    const auto sessionsChanged = [weak](auto const&, auto const&) noexcept {
                        if (auto p = weak.lock()) { p->rebuild = true; p->Signal(); }
                    };
                    sessionsEvent = manager.SessionsChanged(auto_revoke, sessionsChanged);
                    currentEvent = manager.CurrentSessionChanged(auto_revoke, sessionsChanged);
                }
                if (s->rebuild.exchange(false)) {
                    bindings.clear();
                    for (auto const& item : manager.GetSessions()) {
                        try {
                            if (!MatchesSource(item)) continue;
                            Binding b;
                            b.session = item;
                            b.media = item.MediaPropertiesChanged(auto_revoke, changed);
                            b.playback = item.PlaybackInfoChanged(auto_revoke, changed);
                            bindings.push_back(std::move(b));
                        } catch (const hresult_error&) {
                            // A session can close while its handlers are being registered.
                            s->rebuild = true;
                            retry = true;
                        }
                    }
                }
                using PlaybackStatus = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
                Session selected{nullptr};
                auto consider = [&](const Session& item) {
                    try {
                        if (!item || !MatchesSource(item)) return false;
                        const auto info = item.GetPlaybackInfo();
                        if (!info || info.PlaybackStatus() == PlaybackStatus::Closed) return false;
                        bool playing = info.PlaybackStatus() == PlaybackStatus::Playing;
                        if (playing || !selected) selected = item;
                        return playing;
                    } catch (const hresult_error&) {
                        return false;
                    }
                };
                // Prefer Windows' current session among players with the same playback state.
                if (!consider(manager.GetCurrentSession())) {
                    for (auto const& b : bindings) if (consider(b.session)) break;
                }
                controlsHandled=true;RunMediaCommands(commands,selected,s);
                if (!selected) {
                    art->message = WAIT_TEXT;
                } else {
                    auto props = Await(selected.TryGetMediaPropertiesAsync(), s);
                    art->title = std::wstring(props.Title());
                    art->song=art->title;art->artist=std::wstring(props.Artist());
                    art->albumTitle = std::wstring(props.AlbumTitle());
                    art->albumArtist = std::wstring(props.AlbumArtist());
                    if (!art->artist.empty()) art->title += L" · " + art->artist;
                    try {
                        auto thumb = props.Thumbnail();
                        if (thumb) {
                            auto input = Await(thumb.OpenReadAsync(), s);
                            uint64_t length = input.Size();
                            if (length > 0 && length <= MAX_BYTES) {
                                DataReader reader(input.GetInputStreamAt(0));
                                reader.InputStreamOptions(InputStreamOptions::None);
                                UINT count = Await(reader.LoadAsync(static_cast<UINT>(length)), s);
                                if (count != length) throw hresult_error(E_FAIL);
                                std::vector<BYTE> bytes(count);
                                reader.ReadBytes(bytes);
                                reader.Close();
                                Decode(bytes, *art, factory.get(), s->artLimit.load());
                            }
                            input.Close();
                        }
                    } catch (...) {
                        art->pixels.clear();
                        art->width = art->height = 0;
                        art->hash = 0;
                    }
                    auto playback=selected.GetPlaybackInfo().PlaybackStatus();
                    art->playback = playback == PlaybackStatus::Playing ? 1 : 0;
                    if (art->pixels.empty()) {
                        art->message = art->song.empty() ? WAIT_TRACK_TEXT : NO_ART_TEXT;
                        retry = true;
                    }
                }
            } catch (...) {
                if(!controlsHandled)RunMediaCommands(commands,Session{nullptr},s);
                bindings.clear();
                sessionsEvent.revoke();
                currentEvent.revoke();
                manager = nullptr;
                s->rebuild = true;
                *art = {};
                art->message = COVER_ERROR_TEXT;
                retry = true;
            }
            // A media session can publish its thumbnail after the first update.
            if (retry && retries < 3) delay = DWORD(400u << retries++);
            s->Publish(std::move(art), version);
        }
    } catch (...) {
        auto art = std::make_unique<Artwork>();
        art->message = COVER_ERROR_TEXT;
        s->Publish(std::move(art), s->generation);
    }
}

struct Surface {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ saved = nullptr;
    void* bits = nullptr;
    int w = 0, h = 0;
    Surface(int width, int height) : w(width), h(height) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dc || !bitmap) {
            if (bitmap) DeleteObject(bitmap);
            if (dc) DeleteDC(dc);
            throw std::bad_alloc();
        }
        saved = SelectObject(dc, bitmap);
    }
    ~Surface() { SelectObject(dc, saved); DeleteObject(bitmap); DeleteDC(dc); }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
};
void Fill(HDC dc, RECT r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void Label(HDC dc, const std::wstring& text, RECT r, int size, COLORREF color, bool bold = false) {
    HFONT font = CreateFontW(-size, 0, 0, 0, bold ? FW_MEDIUM : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
        DEFAULT_PITCH, L"Microsoft YaHei");
    auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteObject(font);
}
std::unique_ptr<Surface> Placeholder(const std::wstring& message) {
    auto p = std::make_unique<Surface>(512, 512);
    Fill(p->dc, {0, 0, 512, 512}, RGB(24, 25, 28));
    auto pen = CreatePen(PS_SOLID, 2, RGB(83, 86, 92));
    auto oldPen = SelectObject(p->dc, pen);
    auto oldBrush = SelectObject(p->dc, GetStockObject(NULL_BRUSH));
    Ellipse(p->dc, 205, 125, 307, 227);
    Ellipse(p->dc, 217, 137, 295, 215);
    Ellipse(p->dc, 242, 162, 270, 190);
    SelectObject(p->dc, oldBrush);
    SelectObject(p->dc, oldPen);
    DeleteObject(pen);
    Label(p->dc, message, {20, 255, 492, 297}, 26, RGB(226, 227, 231), true);
    const wchar_t* hint = L"请在播放器中开启 SMTC 并播放歌曲";
    if (message == WAIT_TRACK_TEXT) hint = L"请在播放器中播放一首歌";
    if (message == NO_ART_TEXT) hint = L"可右键选择等待背景";
    if (message == COVER_ERROR_TEXT) hint = L"请右键选择“重新读取封面”";
    Label(p->dc, hint, {15, 305, 497, 338}, 18, RGB(149, 152, 160));
    Label(p->dc, L"拖动封面移动 · 拖动四角缩放", {15, 393, 497, 425}, 17, RGB(129, 132, 141));
    Label(p->dc, L"右键打开菜单", {15, 424, 497, 456}, 17, RGB(129, 132, 141));
    return p;
}
std::unique_ptr<Surface> Scaled(Surface& src, int size) {
    auto dst = std::make_unique<Surface>(size, size);
    int crop = std::min(src.w, src.h);
    if(crop==size) {
        BitBlt(dst->dc,0,0,size,size,src.dc,(src.w-crop)/2,(src.h-crop)/2,SRCCOPY);
        return dst;
    }
    // Build once per size/track; animation continues to use the cached surface.
    // WIC has consistent full-color resampling across monitors and DPI settings.
    struct Apartment {
        HRESULT status=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        ~Apartment(){if(SUCCEEDED(status))CoUninitialize();}
    } apartment;
    com_ptr<IWICImagingFactory> factory;
    check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
        __uuidof(IWICImagingFactory),factory.put_void()));
    com_ptr<IWICBitmap> bitmap;
    check_hresult(factory->CreateBitmapFromMemory(src.w,src.h,GUID_WICPixelFormat32bppBGR,
        src.w*4,src.w*src.h*4,static_cast<BYTE*>(src.bits),bitmap.put()));
    com_ptr<IWICBitmapClipper> clip;
    check_hresult(factory->CreateBitmapClipper(clip.put()));
    WICRect rect{(src.w-crop)/2,(src.h-crop)/2,crop,crop};
    check_hresult(clip->Initialize(bitmap.get(),&rect));
    com_ptr<IWICBitmapScaler> scaler;
    check_hresult(factory->CreateBitmapScaler(scaler.put()));
    check_hresult(scaler->Initialize(clip.get(),size,size,WICBitmapInterpolationModeHighQualityCubic));
    check_hresult(scaler->CopyPixels(nullptr,size*4,size*size*4,static_cast<BYTE*>(dst->bits)));
    return dst;
}
#include "IdleCover.h"
void Square(RECT& r, UINT edge, const RECT& start, int minimum, int maximum) {
    int w = r.right - r.left, h = r.bottom - r.top;
    int old = start.right - start.left;
    int size = Clamp(std::abs(w - old) >= std::abs(h - old) ? w : h, minimum, maximum);
    if (edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT || edge == WMSZ_LEFT) r.left = r.right - size;
    else r.right = r.left + size;
    if (edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT || edge == WMSZ_TOP) r.top = r.bottom - size;
    else r.bottom = r.top + size;
}
void SnapCenter(RECT& r, const RECT& monitor, int threshold) {
    int width = r.right - r.left, height = r.bottom - r.top;
    int x = monitor.left + (monitor.right - monitor.left - width) / 2;
    int y = monitor.top + (monitor.bottom - monitor.top - height) / 2;
    if (std::abs(r.left - x) <= threshold) { r.left = x; r.right = x + width; }
    if (std::abs(r.top - y) <= threshold) { r.top = y; r.bottom = y + height; }
}
#include "ModernUI.h"
#include "HoverEffect.h"
#include "ChangerHardware.h"
#include "CardBack.h"
#include "MediaButtons.h"
INT_PTR CALLBACK OpacityDialog(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_INITDIALOG) {
        DarkDialogStyle(dialog, message, wp, lp);
        SetWindowLongPtrW(dialog, GWLP_USERDATA, lp);
        SetDlgItemInt(dialog, 202, *reinterpret_cast<int*>(lp), FALSE);
        SendDlgItemMessageW(dialog, 202, EM_SETLIMITTEXT, 3, 0);
        SendDlgItemMessageW(dialog, 202, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(dialog, 202));
        return FALSE;
    }
    if (message == WM_COMMAND) {
        if (LOWORD(wp) == IDOK) {
            BOOL valid = FALSE;
            UINT value = GetDlgItemInt(dialog, 202, &valid, FALSE);
            if (!valid || value < 1 || value > 100) {
                SetDlgItemTextW(dialog, 204, L"请输入 1–100 之间的整数");
                SetFocus(GetDlgItem(dialog, 202));
                SendDlgItemMessageW(dialog, 202, EM_SETSEL, 0, -1);
                return TRUE;
            }
            *reinterpret_cast<int*>(GetWindowLongPtrW(dialog, GWLP_USERDATA)) = static_cast<int>(value);
            EndDialog(dialog, IDOK); return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(dialog, IDCANCEL); return TRUE; }
    }
    if (message == WM_CLOSE) { EndDialog(dialog, IDCANCEL); return TRUE; }
    return DarkDialogStyle(dialog, message, wp, lp);
}

INT_PTR CALLBACK IdleOpacityDialog(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    const auto result = OpacityDialog(dialog, message, wp, lp);
    if (message == WM_INITDIALOG) SetDlgItemTextW(dialog, 203, L"等待画面透明度");
    return result;
}

std::wstring AngleText(int tenths) {
    return std::to_wstring(tenths/10)+(tenths%10?L"."+std::to_wstring(tenths%10):L"");
}
bool ParseAngle(const std::wstring& input,int& tenths) {
    if(input.empty()||input.size()>4)return false;
    size_t i=0;int degrees=0;
    while(i<input.size()&&input[i]>=L'0'&&input[i]<=L'9')degrees=degrees*10+input[i++]-L'0';
    if(!i)return false;
    int fraction=0;
    if(i<input.size()) {
        if(input[i++]!=L'.'||i+1!=input.size()||input[i]<L'0'||input[i]>L'9')return false;
        fraction=input[i++]-L'0';
    }
    if(i!=input.size()||degrees*10+fraction>450)return false;
    tenths=degrees*10+fraction;return true;
}
struct AngleChoice {int value=45;std::function<void(int)> preview;};
INT_PTR CALLBACK AngleDialog(HWND dialog,UINT message,WPARAM wp,LPARAM lp) {
    if(message==WM_INITDIALOG) {
        DarkDialogStyle(dialog,message,wp,lp);
        auto choice=reinterpret_cast<AngleChoice*>(lp);
        SetWindowLongPtrW(dialog,GWLP_USERDATA,lp);
        SendDlgItemMessageW(dialog,202,EM_SETLIMITTEXT,8,0);
        SetDlgItemTextW(dialog,202,AngleText(choice->value).c_str());
        SendDlgItemMessageW(dialog,202,EM_SETSEL,0,-1);SetFocus(GetDlgItem(dialog,202));return FALSE;
    }
    if(message==WM_COMMAND) {
        auto choice=reinterpret_cast<AngleChoice*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
        if(!choice)return FALSE;
        wchar_t text[16]{};GetDlgItemTextW(dialog,202,text,16);int value=0;
        bool valid=ParseAngle(text,value);
        if(LOWORD(wp)==202&&HIWORD(wp)==EN_CHANGE) {
            if(valid&&choice->preview)choice->preview(value);
            SetDlgItemTextW(dialog,204,valid?L"0–45°，可输入一位小数":L"请输入 0–45，最多一位小数");return TRUE;
        }
        if(LOWORD(wp)==IDOK) {
            if(!valid){SetDlgItemTextW(dialog,204,L"请输入 0–45，最多一位小数");SetFocus(GetDlgItem(dialog,202));return TRUE;}
            choice->value=value;EndDialog(dialog,IDOK);return TRUE;
        }
        if(LOWORD(wp)==IDCANCEL){EndDialog(dialog,IDCANCEL);return TRUE;}
    }
    if(message==WM_CLOSE){EndDialog(dialog,IDCANCEL);return TRUE;}
    return DarkDialogStyle(dialog,message,wp,lp);
}

struct App {
    HWND hwnd = nullptr;
    std::wstring settings;
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    std::thread worker;
    std::unique_ptr<Surface> current, previous, currentScaled, previousScaled, buffer;
    uint64_t currentHash = 0;
    std::wstring currentMessage = WAIT_TEXT;
    ULONGLONG fadeStart = 0;
    bool fading = false, topmost = true, snapCenter = true;
    bool roundedCorners = true;
    bool locked = false;
    bool trayV4 = false;
    bool hoverEnabled = false, pixelLayer = false, hoverTimer = false, mouseRegistered = false;
    bool manipulating = false, menuOpen = false;
    HoverMotion hover;
    MediaButtons media;
    int pressedMedia=0;
    bool mediaProbed=false;
    CardFlip flip;
    std::wstring trackTitle,trackArtist;
    std::wstring trackAlbumTitle,trackAlbumArtist;
    RecordSwap recordSwap;
    std::unique_ptr<Surface> backBase,backBlend,previousBack;
    std::unique_ptr<Surface> backPlate,backPlateBlend,previousPlate;
    bool pressed=false,lockedPressed=false;
    POINT pressPoint{};
    std::unique_ptr<Surface> hoverFrame;
    HANDLE hoverClock = nullptr;
    std::chrono::steady_clock::time_point hoverTick{}, hoverNext{};
    static constexpr auto hoverPeriod = std::chrono::nanoseconds(16666667);
    int opacity = 100;
    int idleOpacity = 100;
    int fadeFromOpacity = 100;
    bool customIdle = false;
    int hoverAngleTenths = 45;
    RECT sizingStart{};
    UINT dpi = 96;
    UINT taskbarRestart = RegisterWindowMessageW(L"TaskbarCreated");
    int Dip(int n) const { return MulDiv(n, dpi, 96); }
    int Size() const { RECT r{}; GetClientRect(hwnd, &r); return std::max(1L, r.right); }
    bool NeedsPixels() const{return hoverEnabled||flip.active||flip.Back()||media.Visible();}
    void InvalidateCache() { media.ClearImages();currentScaled.reset(); previousScaled.reset(); buffer.reset(); hoverFrame.reset();backBase.reset();backBlend.reset();previousBack.reset();backPlate.reset();backPlateBlend.reset();previousPlate.reset();recordSwap={}; }
    bool RefreshMouseSubscription(){
        // Playback buttons observe pointer movement even on a static, unlocked cover.
        bool receive=true;
        if(receive==mouseRegistered)return true;
        RAWINPUTDEVICE device{1,2,DWORD(receive?RIDEV_INPUTSINK:RIDEV_REMOVE),receive?hwnd:nullptr};
        if(!RegisterRawInputDevices(&device,1,sizeof(device)))return false;
        mouseRegistered=receive;return true;
    }
    void ObserveMouse(LPARAM input){
        if(locked){
            RAWINPUT raw{};UINT bytes=sizeof(raw);
            if(GetRawInputData(reinterpret_cast<HRAWINPUT>(input),RID_INPUT,&raw,&bytes,sizeof(RAWINPUTHEADER))!=UINT(-1)&&raw.header.dwType==RIM_TYPEMOUSE){
                POINT point{};GetCursorPos(&point);USHORT buttons=raw.data.mouse.usButtonFlags;
                if(buttons&RI_MOUSE_LEFT_BUTTON_DOWN){lockedPressed=PointOnCard(point);pressPoint=point;pressedMedia=lockedPressed?MediaAt(point):0;}
                if((buttons&RI_MOUSE_LEFT_BUTTON_UP)&&lockedPressed){
                    lockedPressed=false;
                    if(PointOnCard(point)&&std::abs(point.x-pressPoint.x)<=GetSystemMetrics(SM_CXDRAG)&&std::abs(point.y-pressPoint.y)<=GetSystemMetrics(SM_CYDRAG))
                        ActivateClick(point,pressedMedia);
                    pressedMedia=0;
                }
            }
        }
        UpdateHover();
    }
    float EffectiveHoverAngle()const{return hoverEnabled?hoverAngleTenths*.1f:0.f;}
    HoverMotion VisualHover()const{return hoverEnabled?hover:HoverMotion{};}
    int MediaAt(POINT point){
        if(menuOpen||manipulating||flip.active||(!currentMessage.empty()&&currentMessage!=NO_ART_TEXT))return 0;
        RECT r{};GetWindowRect(hwnd,&r);CardProjection projection(Size(),hover.x,hover.y,EffectiveHoverAngle());
        return media.Hit(projection,Size(),int(dpi),float(point.x-r.left),float(point.y-r.top));
    }
    void ActivateClick(POINT point,int button){
        if(button){if(MediaAt(point)==button){media.pulse[button-1]=1;shared->Command(button);StartAnimation();}return;}
        // A press that starts on the cover must never trigger a newly revealed button.
        if(MediaAt(point))return;
        RECT r{};GetWindowRect(hwnd,&r);ToggleFlip(float(point.x-(r.left+r.right)/2),float(point.y-(r.top+r.bottom)/2));
    }
    void UpdateMediaTarget(){
        bool enabled=!menuOpen&&!manipulating&&!flip.active&&!fading&&(currentMessage.empty()||currentMessage==NO_ART_TEXT);
        media.Target(hover,enabled,hoverEnabled&&hoverAngleTenths>0);
        bool shown=false;for(float target:media.target)shown|=target>0;
        if(shown&&!mediaProbed){mediaProbed=true;shared->Command(4);}
        if(!shown&&hover.targetLight==0)mediaProbed=false;
    }
    bool PointOnCard(POINT point){
        if(menuOpen||manipulating||!IsWindowVisible(hwnd)||IsIconic(hwnd))return false;
        RECT r{};GetWindowRect(hwnd,&r);if(!PtInRect(&r,point))return false;
        HWND under=GetAncestor(WindowFromPoint(point),GA_ROOT);
        if(under&&under!=hwnd)for(HWND h=GetWindow(hwnd,GW_HWNDPREV);h;h=GetWindow(h,GW_HWNDPREV))if(h==under)return false;
        if(hoverFrame&&hoverFrame->w==r.right-r.left){
            auto pixels=static_cast<const uint32_t*>(hoverFrame->bits);
            if((pixels[(point.y-r.top)*hoverFrame->w+point.x-r.left]>>24)<16)return false;
        }
        return true;
    }
    void BlendBackLayer(std::unique_ptr<Surface>& target, std::unique_ptr<Surface>& previousLayer,
        Surface& next, BYTE alpha) {
        const int size = next.w;
        if (previousLayer->w != size) previousLayer = Scaled(*previousLayer,size);
        if (!target || target->w != size) target = std::make_unique<Surface>(size,size);
        BitBlt(target->dc,0,0,size,size,previousLayer->dc,0,0,SRCCOPY);
        BLENDFUNCTION blend{AC_SRC_OVER,0,alpha,0};
        AlphaBlend(target->dc,0,0,size,size,next.dc,0,0,size,size,blend);
    }
    Surface& BackTexture() {
        if (!backBase) {
            backPlate = std::make_unique<Surface>(Size(),Size());
            backBase = BuildCardBack(*currentScaled,trackTitle,trackArtist,backPlate.get());
        }
        if (fading) {
            const BYTE alpha = BYTE(std::lround(FadeFraction()*255));
            if (previousPlate) BlendBackLayer(backPlateBlend,previousPlate,*backPlate,alpha);
            if (previousBack && !recordSwap.active) {
                BlendBackLayer(backBlend,previousBack,*backBase,alpha);
                return *backBlend;
            }
        }
        return *backBase;
    }
    void FinishRecordSwap() {
        if (!recordSwap.active) return;
        recordSwap = {};
        previousBack.reset();
        backBlend.reset();
    }
    void StartAnimation(){
        if(!hoverTimer){hoverTick=std::chrono::steady_clock::now();hoverNext=hoverTick+hoverPeriod;ScheduleHover();}
    }
    void ToggleFlip(float side,float vertical=0){
        if(flip.active||!currentMessage.empty())return;
        const CardProjection resting(Size(),hover.x,hover.y,EffectiveHoverAngle());
        float x=side/resting.half,y=vertical/resting.half;
        resting.FacePoint(resting.center+side,resting.center+vertical,x,y);
        media.Reset();
        flip.Toggle(x,y);
        RoundRegion();
        ApplyOpacity();
        StartAnimation();
    }
    void StopHover(){
        if(hoverClock)CancelWaitableTimer(hoverClock);
        hoverTimer=false;
    }
    void ScheduleHover(){
        if(!hoverClock)hoverClock=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
        if(!hoverClock){hoverTimer=false;return;}
        auto delay=std::chrono::duration_cast<std::chrono::nanoseconds>(hoverNext-std::chrono::steady_clock::now()).count();
        LARGE_INTEGER due{};due.QuadPart=-std::max<LONGLONG>(1,delay/100);
        hoverTimer=SetWaitableTimer(hoverClock,&due,0,nullptr,nullptr,FALSE)!=FALSE;
    }
    void HoverTarget(float x,float y,bool inside){
        const bool wasPixels=NeedsPixels();
        hover.Target(x,y,inside);
        // Track the pointer for playback controls when the hover effect is off.
        if(!hoverEnabled){hover.x=hover.targetX;hover.y=hover.targetY;hover.light=hover.targetLight;}
        UpdateMediaTarget();
        if(wasPixels!=NeedsPixels()){RoundRegion();ApplyOpacity();}
        if(hover.Pending()||media.Pending()||flip.active)StartAnimation();
    }
    void AdvanceHover(){
        if(!hoverTimer)return;
        try{
            auto now=std::chrono::steady_clock::now();
            float ms=std::chrono::duration<float,std::milli>(now-hoverTick).count();hoverTick=now;
            const bool wasPixels=NeedsPixels();
            bool pending=hover.Step(ms),wasFlipping=flip.active;flip.Step(ms);UpdateMediaTarget();pending=media.Step(ms)||pending||flip.active;
            if(recordSwap.Finished(GetTickCount64()))FinishRecordSwap();
            pending = pending || recordSwap.active;
            if(wasPixels!=NeedsPixels()||(wasFlipping&&!flip.active&&!hoverEnabled)){RoundRegion();ApplyOpacity();}
            else RequestPaint();
            if(!pending){StopHover();return;}
            // Schedule from the previous deadline so rendering time does not reduce the frame rate.
            hoverNext+=hoverPeriod;now=std::chrono::steady_clock::now();
            if(hoverNext<=now)hoverNext=now+hoverPeriod;
            ScheduleHover();
        }catch(...){StopHover();}
    }
    bool PumpEvents(DWORD timeout){
        // Wait on the UI thread: no polling, worker thread, or system-wide timer-resolution change.
        DWORD result=MsgWaitForMultipleObjectsEx(hoverTimer?1:0,&hoverClock,timeout,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(result==WAIT_FAILED)return false;
        if(hoverTimer&&result==WAIT_OBJECT_0)AdvanceHover();
        MSG msg{};
        for(int count=0;count<64&&PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++count){
            if(msg.message==WM_QUIT)return false;
            TranslateMessage(&msg);DispatchMessageW(&msg);
        }
        return true;
    }
    void UpdateHover(){
        POINT point{};GetCursorPos(&point);RECT r{};GetWindowRect(hwnd,&r);
        bool inside=!manipulating&&!menuOpen&&IsWindowVisible(hwnd)&&!IsIconic(hwnd)&&PtInRect(&r,point);
        if(inside){
            HWND under=GetAncestor(WindowFromPoint(point),GA_ROOT);
            if(under&&under!=hwnd){
                // Ignore the pointer when another window visually covers the card.
                for(HWND h=GetWindow(hwnd,GW_HWNDPREV);h;h=GetWindow(h,GW_HWNDPREV)){
                    if(h==under){inside=false;break;}
                }
            }
        }
        float size=float(std::max(1L,r.right-r.left));
        HoverTarget(inside?(point.x-r.left)*2/size-1:0,inside?(point.y-r.top)*2/size-1:0,inside);
    }
    bool ConfigureHoverInput(){
        if(!RefreshMouseSubscription())return false;
        if(!hoverEnabled){StopHover();hover.Reset();media.Reset();flip.Finish();hoverFrame.reset();if(hoverClock){CloseHandle(hoverClock);hoverClock=nullptr;}}
        return true;
    }
    void PauseHover(){
        FinishRecordSwap();StopHover();hover.Reset();media.Reset();pressedMedia=0;flip.Finish();RoundRegion();ApplyOpacity();
    }
    int HoverCorner(int x,int y){
        if(!hoverEnabled)return 0;
        CardProjection projection(Size(),hover.x,hover.y,EffectiveHoverAngle(),&flip);int grip=Dip(20);
        const POINT corners[]={projection.Corner(-1,-1),projection.Corner(1,-1),projection.Corner(-1,1),projection.Corner(1,1)};
        const int hits[]={HTTOPLEFT,HTTOPRIGHT,HTBOTTOMLEFT,HTBOTTOMRIGHT};
        for(int i=0;i<4;++i)if(std::abs(x-corners[i].x)<grip&&std::abs(y-corners[i].y)<grip)return hits[i];
        return 0;
    }
    bool IdleScreen() const { return IsIdleMessage(currentMessage); }
    int CurrentOpacity() const { return IdleScreen() ? idleOpacity : opacity; }
    double FadeFraction() const {
        const double time = std::min(1.0, double(GetTickCount64() - fadeStart) / FADE_MS);
        return time * time * (3.0 - 2.0 * time);
    }
    int DisplayOpacity() const {
        if (!fading) return CurrentOpacity();
        return int(std::lround(fadeFromOpacity + (CurrentOpacity() - fadeFromOpacity) * FadeFraction()));
    }
    std::unique_ptr<Surface> IdleAwarePlaceholder(const std::wstring& message) const {
        if (customIdle && IsIdleMessage(message)) {
            if (auto image = IdleCover::Load(settings)) return image;
        }
        return Placeholder(message);
    }
    void ReplaceIdleBackground(std::unique_ptr<Surface> image) {
        if (!IdleScreen()) return;
        current = image ? std::move(image) : Placeholder(currentMessage);
        KillTimer(hwnd, FADE_TIMER);
        fading = false;
        previous.reset();
        InvalidateCache();
        ApplyOpacity();
    }
    void ChooseIdleBackground() {
        std::wstring source, error;
        const auto picked = IdleCover::ChooseFile(hwnd, source, error);
        if (picked == IdleCover::PickResult::Cancelled) return;
        if (picked == IdleCover::PickResult::Selected) {
            if (auto image = IdleCover::Import(source, settings, error)) {
                customIdle = true;
                Save();
                ReplaceIdleBackground(std::move(image));
                return;
            }
        }
        MessageBoxW(hwnd, error.c_str(), L"云吞 · 等待背景", MB_OK | MB_ICONWARNING);
    }
    bool PresentHover(){
        if(!hoverFrame||hoverFrame->w!=Size())hoverFrame=std::make_unique<Surface>(Size(),Size());
        const CardProjection projection(Size(),hover.x,hover.y,EffectiveHoverAngle(),&flip);
        Surface* reverse=(projection.back||flip.active)?&BackTexture():nullptr;
        const auto frame = recordSwap.Frame(GetTickCount64());
        const bool movingRecord = projection.back && recordSwap.active && previousBack;
        const RecordPlacement placement{frame.height,frame.angle,frame.discOpacity,
            movingRecord&&!frame.outgoing?previousBack.get():nullptr};
        if (movingRecord && frame.outgoing && previousBack) reverse = previousBack.get();
        Surface& face=projection.back?*reverse:*buffer;
        const Surface* plate=projection.back?(fading&&backPlateBlend?backPlateBlend.get():backPlate.get()):nullptr;
        const Surface* other=flip.active?(projection.back?buffer.get():reverse):nullptr;
        RenderHoverCard(face,*hoverFrame,VisualHover(),roundedCorners?float(Dip(12)):0.f,
            projection,plate,other,movingRecord?&placement:nullptr);
        if (movingRecord) RenderChangerHardware(*hoverFrame,projection,frame.swing,frame.lift,
            frame.hardwareOpacity,frame.spindleLift);
        media.Render(face,*hoverFrame,projection,int(dpi),projection.back);
        POINT source{};SIZE size{Size(),Size()};BLENDFUNCTION blend{AC_SRC_OVER,0,BYTE((DisplayOpacity()*255+50)/100),AC_SRC_ALPHA};
        return UpdateLayeredWindow(hwnd,nullptr,nullptr,&size,hoverFrame->dc,&source,0,&blend,ULW_ALPHA)!=FALSE;
    }
    void RequestPaint(){
        if(NeedsPixels()&&pixelLayer&&current){
            // UpdateLayeredWindow windows do not rely on WM_PAINT invalidation.
            Compose();PresentHover();ValidateRect(hwnd,nullptr);
        }else InvalidateRect(hwnd,nullptr,FALSE);
    }
    void ApplyOpacity() {
        RefreshMouseSubscription();if(!locked)lockedPressed=false;
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        bool pixels=NeedsPixels();
        if(pixelLayer!=pixels){SetWindowLongPtrW(hwnd,GWL_EXSTYLE,style&~WS_EX_LAYERED);style&=~WS_EX_LAYERED;pixelLayer=pixels;}
        LONG_PTR wanted=locked?(style|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE):(style & ~(WS_EX_TRANSPARENT|WS_EX_NOACTIVATE));
        const int activeOpacity = DisplayOpacity();
        if (pixels || activeOpacity < 100 || locked) {
            wanted |= WS_EX_LAYERED;
            if (wanted!=style) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, wanted);
            if(!pixels)SetLayeredWindowAttributes(hwnd, 0, BYTE((activeOpacity * 255 + 50) / 100), LWA_ALPHA);
        } else {
            wanted &= ~WS_EX_LAYERED;
            if (wanted!=style) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, wanted);
        }
        if(pixels)RequestPaint();
        else RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_FRAME|RDW_UPDATENOW);
    }
    void RoundRegion() {
        int preference = roundedCorners&&!NeedsPixels() ? 2 : 1;
        DwmSetWindowAttribute(hwnd, 33, &preference, sizeof(preference));
        if (!roundedCorners || NeedsPixels()) { SetWindowRgn(hwnd, nullptr, TRUE); return; }
        RECT r{}; GetClientRect(hwnd, &r);
        int radius = Dip(12);
        HRGN region = CreateRoundRectRgn(0, 0, r.right + 1, r.bottom + 1, radius * 2, radius * 2);
        if (region && !SetWindowRgn(hwnd, region, TRUE)) DeleteObject(region);
        // Windows owns the region after a successful SetWindowRgn.
    }
    void Compose() {
        int size = Size();
        if (buffer && buffer->w != size) InvalidateCache();
        if (!buffer) buffer = std::make_unique<Surface>(size, size);
        if (!currentScaled) currentScaled = Scaled(*current, size);
        if (fading && previous) {
            if (!previousScaled) previousScaled = Scaled(*previous, size);
            BitBlt(buffer->dc, 0, 0, size, size, previousScaled->dc, 0, 0, SRCCOPY);
            const double t = FadeFraction();
            // Blend the new image by its share of the current visible opacity.
            const double to = t * CurrentOpacity(), from = (1.0 - t) * fadeFromOpacity;
            BLENDFUNCTION blend{AC_SRC_OVER, 0, BYTE(std::lround(to * 255 / (to + from))), 0};
            AlphaBlend(buffer->dc, 0, 0, size, size, currentScaled->dc, 0, 0, size, size, blend);
        } else BitBlt(buffer->dc, 0, 0, size, size, currentScaled->dc, 0, 0, SRCCOPY);
    }
    bool AlbumChanged(const Artwork& art, bool trackChanged) const {
        if (!currentMessage.empty() || !art.message.empty() || art.pixels.empty()) return false;
        if (!trackAlbumTitle.empty() && !art.albumTitle.empty()) {
            const auto differs = [](const std::wstring& before,const std::wstring& after) {
                return CompareStringOrdinal(before.c_str(),-1,after.c_str(),-1,TRUE) != CSTR_EQUAL;
            };
            return differs(trackAlbumTitle,art.albumTitle) ||
                (!trackAlbumArtist.empty() && !art.albumArtist.empty() && differs(trackAlbumArtist,art.albumArtist));
        }
        // Clients without album metadata can still identify a changed cover on a new track.
        return trackChanged && currentHash != art.hash;
    }
    void Receive() {
        std::unique_ptr<Artwork> art;
        { std::lock_guard<std::mutex> lock(shared->mutex); art = std::move(shared->latest); }
        if (!art) return;
        if (art->generation != shared->generation) return;
        std::wstring title = art->title.empty() ? L"云吞" : art->title + L" — 云吞";
        SetWindowTextW(hwnd, title.c_str());
        bool playbackChanged=art->playback>=0&&media.playback!=art->playback;
        if(art->playback>=0)media.SetPlayback(art->playback);
        bool metadataChanged=trackTitle!=art->song||trackArtist!=art->artist;
        const auto now = GetTickCount64();
        const auto visibleRecord = recordSwap.Frame(now);
        const bool animateRecord = AlbumChanged(*art, metadataChanged) && flip.Back() && !flip.active &&
            !manipulating && !menuOpen && IsWindowVisible(hwnd) && !IsIconic(hwnd);
        const bool carryRecord = recordSwap.active && !recordSwap.Finished(now) && art->message.empty() &&
            (!animateRecord || visibleRecord.outgoing || visibleRecord.discOpacity <= .10f);
        const auto runningSwap = recordSwap;
        const bool replaceAlbumInfo = metadataChanged || !art->message.empty() || AlbumChanged(*art,false);
        if (replaceAlbumInfo || !art->albumTitle.empty()) trackAlbumTitle = art->albumTitle;
        if (replaceAlbumInfo || !art->albumArtist.empty()) trackAlbumArtist = art->albumArtist;
        trackTitle=art->song;trackArtist=art->artist;
        if (art->hash == currentHash && art->message == currentMessage && !animateRecord) {
            if(metadataChanged){backBase.reset();backBlend.reset();media.ClearImages();}
            if(playbackChanged || metadataChanged) RequestPaint();
            return;
        }
        const bool wasIdle = IdleScreen();
        const int previousOpacity = DisplayOpacity();
        std::unique_ptr<Surface> lastBack;
        if (carryRecord) lastBack = std::move(previousBack);
        else if (fading && backBlend && !recordSwap.active) lastBack = std::move(backBlend);
        else lastBack = std::move(backBase);
        auto lastPlate=fading&&backPlateBlend?std::move(backPlateBlend):std::move(backPlate);
        std::unique_ptr<Surface> next;
        if (art->pixels.empty()) next = IdleAwarePlaceholder(art->message);
        else {
            next = std::make_unique<Surface>(art->width, art->height);
            memcpy(next->bits, art->pixels.data(), art->pixels.size());
        }
        if (fading) {
            Compose(); // Rapid skips fade from the visible composite, never an old track.
            previous = std::move(buffer);
        } else previous = std::move(current);
        current = std::move(next);
        currentHash = art->hash;
        currentMessage = art->message;
        InvalidateCache();
        previousBack=std::move(lastBack);
        previousPlate=std::move(lastPlate);
        if(!currentMessage.empty()){media.Reset();if(currentMessage!=NO_ART_TEXT)media.SetPlayback(-1);flip={};}
        fadeStart = GetTickCount64();
        fadeFromOpacity = previousOpacity;
        fading = true;
        if (carryRecord) recordSwap = runningSwap;
        else if (animateRecord && previousBack) recordSwap.Start(fadeStart,visibleRecord);
        SetTimer(hwnd, FADE_TIMER, 33, nullptr);
        if (wasIdle != IdleScreen() || !currentMessage.empty()) { RoundRegion(); ApplyOpacity(); }
        else RequestPaint();
        if(recordSwap.active)StartAnimation();
    }
    void RefreshArtworkSize(bool signal=true) {
        int limit=ArtworkLimit(Size());
        int oldLimit=shared->artLimit.exchange(limit);
        // No requests during a drag and no quality downgrade of an existing cover.
        if(signal && limit>oldLimit)shared->Signal();
    }
    void ChooseAngle() {
        int original=hoverAngleTenths;bool wasEnabled=hoverEnabled;
        AngleChoice choice{original,[&](int value){
            hoverAngleTenths=value;hoverEnabled=true;hover.x=.85f;hover.y=-.45f;hover.light=.65f;
            RoundRegion();ApplyOpacity();RequestPaint();
        }};
        auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(221),hwnd,AngleDialog,reinterpret_cast<LPARAM>(&choice));
        StopHover();hover.Reset();hoverEnabled=wasEnabled;hoverAngleTenths=result==IDOK?choice.value:original;
        RoundRegion();ApplyOpacity();RequestPaint();if(result==IDOK)Save();
    }
    void Save() {
        RECT r{}; GetWindowRect(hwnd, &r);
        auto put = [&](const wchar_t* key, int value) {
            WritePrivateProfileStringW(L"window", key, std::to_wstring(value).c_str(), settings.c_str());
        };
        put(L"x", r.left); put(L"y", r.top); put(L"size", r.right - r.left);
        put(L"topmost", topmost ? 1 : 0);
        put(L"snapCenter", snapCenter ? 1 : 0);
        put(L"roundedCorners", roundedCorners ? 1 : 0);
        put(L"opacity", opacity);
        put(L"locked", locked ? 1 : 0);
        put(L"hoverEffect", hoverEnabled ? 1 : 0);
        put(L"hoverAngleTenths",hoverAngleTenths);
        put(L"idleOpacity", idleOpacity);
        put(L"customIdle", customIdle ? 1 : 0);
    }
    void Fit(bool reset = false) {
        RECT r{}; GetWindowRect(hwnd, &r);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
        int maxSize = std::min(mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top);
        int size = Clamp(reset ? Dip(300) : int(r.right - r.left), std::min(Dip(144), maxSize), std::min(Dip(1000), maxSize));
        int x = reset ? mi.rcWork.right - size - Dip(28) : Clamp(r.left, mi.rcWork.left, mi.rcWork.right - size);
        int y = reset ? mi.rcWork.top + Dip(28) : Clamp(r.top, mi.rcWork.top, mi.rcWork.bottom - size);
        SetWindowPos(hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, x, y, size, size, SWP_NOACTIVATE);
    }
    void Tray(bool remove = false) {
        NOTIFYICONDATAW icon{sizeof(icon)};
        icon.hWnd = hwnd; icon.uID = 1;
        icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        icon.uCallbackMessage = WM_TRAY;
        icon.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        wcscpy_s(icon.szTip, locked ? L"云吞 · 已锁定，右键解锁" : L"云吞 · 右键菜单");
        if(remove){Shell_NotifyIconW(NIM_DELETE,&icon);trayV4=false;}
        else if(Shell_NotifyIconW(NIM_ADD,&icon)){
            icon.uVersion=NOTIFYICON_VERSION_4;
            trayV4=Shell_NotifyIconW(NIM_SETVERSION,&icon)!=FALSE;
        }
    }
    void Center() {
        RECT r{}; GetWindowRect(hwnd, &r);
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) return;
        int width = r.right - r.left, height = r.bottom - r.top;
        int x = mi.rcMonitor.left + (mi.rcMonitor.right - mi.rcMonitor.left - width) / 2;
        int y = mi.rcMonitor.top + (mi.rcMonitor.bottom - mi.rcMonitor.top - height) / 2;
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
        Save();
    }
    void MediaGuide(){
        menuOpen=true;PauseHover();DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(211),hwnd,ModernHelpDialog,2);menuOpen=false;shared->rebuild=true;shared->Command(4);UpdateHover();
    }
    void Help() {
        DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(211), hwnd, ModernHelpDialog, 0);
    }
    std::wstring StartupCommand() const {
        wchar_t path[32768]{}; GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
        return L"\"" + std::wstring(path) + L"\"";
    }
    bool StartupEnabled() const {
        wchar_t value[32768]{}; DWORD bytes=sizeof(value);
        LSTATUS status=RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",L"云吞",RRF_RT_REG_SZ,nullptr,value,&bytes);
        return status==ERROR_SUCCESS && Lower(value)==Lower(StartupCommand());
    }
    void ToggleStartup() {
        HKEY key=nullptr;
        LSTATUS status=RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr);
        if(status==ERROR_SUCCESS){
            if(StartupEnabled())status=RegDeleteValueW(key,L"云吞");
            else {auto value=StartupCommand();status=RegSetValueExW(key,L"云吞",0,REG_SZ,reinterpret_cast<const BYTE*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));}
            RegCloseKey(key);
        }
        if(status!=ERROR_SUCCESS && status!=ERROR_FILE_NOT_FOUND)
            DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(211),hwnd,ModernHelpDialog,1);
    }
    void Menu(POINT pt, bool fromTray = false) {
        if(locked && !fromTray)return;
        if(menuOpen)return;
        menuOpen=true;PauseHover();
        std::vector<UIMenuItem> items{
            {13,locked?L"解锁封面":L"锁定封面",L"",locked,locked?12:11},
            {6,L"居中到当前屏幕",L"",false,1},
            {7,L"自动对齐中线",L"",snapCenter,2},
            {0,L"",L"",false,0},
            {1,L"置顶显示",L"",topmost,3},
            {roundedCorners?8:9,L"圆角封面",L"",roundedCorners,4},
            {10,L"封面透明度",std::to_wstring(opacity)+L"%",false,5},
            {20,L"等待画面透明度",std::to_wstring(idleOpacity)+L"%",false,5},
            {18,L"选择等待背景…",L"",false,4},
            {14,L"悬停效果",L"",hoverEnabled,13},
            {15,L"悬停倾角",AngleText(hoverAngleTenths)+L"°",false,13},
            {16,L"SMTC 设置说明",L"",false,8},
            {0,L"",L"",false,0},
            {2,L"重新读取封面",L"",false,6},
            {3,L"重置位置和大小",L"",false,7},
            {12,L"开机启动",L"",StartupEnabled(),10},
            {4,L"使用帮助",L"",false,8},
            {0,L"",L"",false,0},
            {5,L"退出云吞",L"",false,9}
        };
        if (customIdle) {
            const auto position = std::find_if(items.begin(), items.end(),
                [](const UIMenuItem& item) { return item.command == 18; });
            items.insert(position + 1, {19,L"恢复默认等待背景",L"",false,6});
        }
        const int command = ShowModernMenu(hwnd, pt, std::move(items));
        if (command == 1) { topmost = !topmost; SetWindowPos(hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); Save(); }
        if (command == 2) {
            shared->rebuild = true;
            shared->Signal();
        }
        if (command == 3) { Fit(true); ShowWindow(hwnd, SW_SHOWNOACTIVATE); Save(); }
        if (command == 4) Help();
        if (command == 5) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        if (command == 6) Center();
        if (command == 7) { snapCenter = !snapCenter; Save(); }
        if (command == 8 || command == 9) {
            roundedCorners = command == 9;
            RoundRegion(); RequestPaint(); Save();
        }
        if (command == 10 || command == 20) {
            auto& setting = command == 20 ? idleOpacity : opacity;
            int selected = setting;
            const auto dialog = command == 20 ? IdleOpacityDialog : OpacityDialog;
            if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(201), hwnd, dialog,
                reinterpret_cast<LPARAM>(&selected)) == IDOK) {
                setting = selected; ApplyOpacity(); Save();
            }
        }
        if (command == 18) ChooseIdleBackground();
        if (command == 19) { customIdle = false; ReplaceIdleBackground(nullptr); Save(); }
        if (command == 15) ChooseAngle();
        if (command == 16) MediaGuide();
        if (command == 12) ToggleStartup();
        if (command == 13) {
            locked = !locked;
            ApplyOpacity(); Save();
            NOTIFYICONDATAW icon{sizeof(icon)};icon.hWnd=hwnd;icon.uID=1;icon.uFlags=NIF_TIP;
            wcscpy_s(icon.szTip,locked?L"云吞 · 已锁定，右键解锁":L"云吞 · 右键菜单");Shell_NotifyIconW(NIM_MODIFY,&icon);
        }
        if(command==14){
            hoverEnabled=!hoverEnabled;
            if(!ConfigureHoverInput()){hoverEnabled=false;ConfigureHoverInput();}
            RoundRegion();ApplyOpacity();Save();
        }
        menuOpen=false;UpdateHover();
        PostMessageW(hwnd, WM_NULL, 0, 0);
    }
    void Shutdown() {
        StopHover();if(hoverClock){CloseHandle(hoverClock);hoverClock=nullptr;}
        if(mouseRegistered){RAWINPUTDEVICE device{1,2,RIDEV_REMOVE,nullptr};RegisterRawInputDevices(&device,1,sizeof(device));mouseRegistered=false;}
        { std::lock_guard<std::mutex> lock(shared->mutex); shared->hwnd = nullptr; shared->latest.reset(); }
        SetEvent(shared->stop);
        if (worker.joinable()) worker.join();
    }
};

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* a = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        a = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        a->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(a));
    }
    if (!a) return DefWindowProcW(hwnd, msg, wp, lp);
    try {
        if (msg == a->taskbarRestart) { a->Tray(); return 0; }
        switch (msg) {
        case WM_NCCALCSIZE: return 0;
        case WM_NCPAINT: return 0;
        case WM_NCACTIVATE: return TRUE; // Suppress the native thick activation frame.
        case WM_ERASEBKGND: return 1;
        case WM_INPUT:a->ObserveMouse(lp);return DefWindowProcW(hwnd,msg,wp,lp);
        case WM_PLAYBACK:a->media.SetPlayback(int(wp)-1);a->RequestPaint();return 0;
        case WM_MEDIA_RESULT:
            if(lp==2){if(!a->menuOpen)a->MediaGuide();return 0;}
            if(!lp){NOTIFYICONDATAW icon{sizeof(icon)};icon.hWnd=hwnd;icon.uID=1;icon.uFlags=NIF_INFO;wcscpy_s(icon.szInfoTitle,L"播放控制");wcscpy_s(icon.szInfo,L"播放器暂未响应，请检查 SMTC 是否已开启。");icon.dwInfoFlags=NIIF_INFO;Shell_NotifyIconW(NIM_MODIFY,&icon);}return 0;
        case WM_NCHITTEST: {
            if(a->locked)return HTTRANSPARENT;
            RECT r{}; GetWindowRect(hwnd, &r);
            int x = GET_X_LPARAM(lp) - r.left, y = GET_Y_LPARAM(lp) - r.top;
            if(a->MediaAt(POINT{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}))return HTCLIENT;
            if(int corner=a->HoverCorner(x,y))return corner;
            int c = a->Dip(20), w = r.right - r.left, h = r.bottom - r.top;
            if (x < c && y < c) return HTTOPLEFT;
            if (x >= w - c && y < c) return HTTOPRIGHT;
            if (x < c && y >= h - c) return HTBOTTOMLEFT;
            if (x >= w - c && y >= h - c) return HTBOTTOMRIGHT;
            return HTCLIENT;
        }
        case WM_FLIP_CARD:{RECT r{};GetWindowRect(hwnd,&r);a->ToggleFlip(float(GET_X_LPARAM(lp)-(r.left+r.right)/2),float(GET_Y_LPARAM(lp)-(r.top+r.bottom)/2));return 0;}
        case WM_LBUTTONDOWN:
            if(a->locked)return 0;
            a->pressed=true;GetCursorPos(&a->pressPoint);a->pressedMedia=a->MediaAt(a->pressPoint);SetCapture(hwnd);return 0;
        case WM_MOUSEMOVE:
            if(a->pressed&&a->pressedMedia==0&&(wp&MK_LBUTTON)){
                POINT point{};GetCursorPos(&point);
                if(std::abs(point.x-a->pressPoint.x)>GetSystemMetrics(SM_CXDRAG)||std::abs(point.y-a->pressPoint.y)>GetSystemMetrics(SM_CYDRAG)){
                    a->pressed=false;ReleaseCapture();SendMessageW(hwnd,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(point.x,point.y));
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if(a->pressed){int button=a->pressedMedia;a->pressed=false;a->pressedMedia=0;ReleaseCapture();POINT point{};GetCursorPos(&point);if(a->PointOnCard(point))a->ActivateClick(point,button);}
            return 0;
        case WM_CAPTURECHANGED:a->pressed=false;a->pressedMedia=0;return 0;
        case WM_CANCELMODE:a->pressed=false;if(GetCapture()==hwnd)ReleaseCapture();return 0;
        case WM_NCLBUTTONDBLCLK: return 0;
        case WM_NCLBUTTONDOWN:if(a->locked)return 0;break;
        case WM_NCRBUTTONUP: { POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; a->Menu(pt); return 0; }
        case WM_CONTEXTMENU: { POINT pt{}; GetCursorPos(&pt); a->Menu(pt); return 0; }
        case WM_ENTERSIZEMOVE:
            if(a->locked)return 0;
            a->manipulating=true;a->PauseHover();
            GetWindowRect(hwnd, &a->sizingStart);
            return 0;
        case WM_SIZING: if(a->locked)return FALSE;Square(*reinterpret_cast<RECT*>(lp), static_cast<UINT>(wp), a->sizingStart, a->Dip(144), a->Dip(1000)); return TRUE;
        case WM_MOVING: {
            if(a->locked)return FALSE;
            if (!a->snapCenter) return FALSE;
            auto r = reinterpret_cast<RECT*>(lp);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(MonitorFromRect(r, MONITOR_DEFAULTTONEAREST), &mi)) SnapCenter(*r, mi.rcMonitor, a->Dip(16));
            return TRUE;
        }
        case WM_EXITSIZEMOVE:
            a->manipulating=false;a->Fit();a->RefreshArtworkSize();a->UpdateHover();a->Save();a->RequestPaint();return 0;
        case WM_GETMINMAXINFO: {
            auto info = reinterpret_cast<MINMAXINFO*>(lp);
            info->ptMinTrackSize = {a->Dip(144), a->Dip(144)};
            info->ptMaxTrackSize = {a->Dip(1000), a->Dip(1000)};
            return 0;
        }
        case WM_SIZE:a->InvalidateCache();a->RoundRegion();a->RequestPaint();return 0;
        case WM_DPICHANGED: {
            a->dpi = HIWORD(wp);
            auto r = reinterpret_cast<RECT*>(lp);
            int size = r->right - r->left;
            SetWindowPos(hwnd, nullptr, r->left, r->top, size, size, SWP_NOACTIVATE | SWP_NOZORDER);
            a->Fit();a->RefreshArtworkSize(); return 0;
        }
        case WM_DISPLAYCHANGE: a->Fit();a->RefreshArtworkSize(); return 0;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) a->shared->Signal();
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            try {
                a->Compose();
                if(a->NeedsPixels())a->PresentHover();
                else BitBlt(dc,0,0,a->Size(),a->Size(),a->buffer->dc,0,0,SRCCOPY);
            }
            catch (...) { Fill(dc, ps.rcPaint, RGB(24, 25, 28)); }
            EndPaint(hwnd, &ps); return 0;
        }
        case WM_PRINTCLIENT:
            a->Compose();
            if(a->NeedsPixels()){a->PresentHover();BitBlt(reinterpret_cast<HDC>(wp),0,0,a->Size(),a->Size(),a->hoverFrame->dc,0,0,SRCCOPY);}
            else BitBlt(reinterpret_cast<HDC>(wp),0,0,a->Size(),a->Size(),a->buffer->dc,0,0,SRCCOPY);
            return 0;
        case WM_ART: a->Receive(); return 0;
        case WM_TIMER:
            if (wp == FADE_TIMER) {
                if (GetTickCount64() - a->fadeStart >= FADE_MS) {
                    KillTimer(hwnd, FADE_TIMER); a->fading = false;
                    a->previous.reset(); a->previousScaled.reset();
                    if (!a->recordSwap.active) a->previousBack.reset();
                    a->backBlend.reset();a->previousPlate.reset();a->backPlateBlend.reset();
                }
                if(a->recordSwap.active && a->hoverTimer) return 0;
                if(!a->NeedsPixels() && a->fadeFromOpacity != a->CurrentOpacity()) a->ApplyOpacity();
                else a->RequestPaint();
            }
            return 0;
        case WM_TRAY: {
            UINT event=a->trayV4?LOWORD(lp):UINT(lp);
            if(event==WM_CONTEXTMENU || (!a->trayV4 && event==WM_RBUTTONUP)){
                POINT pt{};
                if(a->trayV4){pt={GET_X_LPARAM(wp),GET_Y_LPARAM(wp)};if(pt.x==-1 && pt.y==-1)GetCursorPos(&pt);}
                else GetCursorPos(&pt);
                a->Menu(pt,true);
            }
            if(event==WM_LBUTTONDBLCLK && !a->locked){a->Fit();ShowWindow(hwnd,SW_SHOWNOACTIVATE);}
            return 0;
        }
        case WM_KEYDOWN: if (wp == VK_ESCAPE && !a->locked) PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
        case WM_CLOSE: a->Save(); DestroyWindow(hwnd); return 0;
        case WM_DESTROY:
            KillTimer(hwnd, FADE_TIMER); a->Tray(true); a->Shutdown(); PostQuitMessage(0); return 0;
        }
    } catch (...) { /* Exceptions must never cross the window procedure ABI. */ }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int Probe(const std::wstring& file) {
    auto state = std::make_shared<Shared>();
    std::ofstream out{std::filesystem::path(file)};
    try {
        init_apartment(apartment_type::multi_threaded);
        auto manager = Await(Manager::RequestAsync(), state);
        unsigned count = 0, matched = 0;
        for (auto session : manager.GetSessions()) {
            ++count;
            auto id = std::wstring(session.SourceAppUserModelId());
            out << "source=" << to_string(id) << "\n";
            if (MatchesSource(session)) {
                ++matched;
                auto props = Await(session.TryGetMediaPropertiesAsync(), state);
                out << "matched_title=" << to_string(props.Title()) << "\n";
                out << "has_thumbnail=" << bool(props.Thumbnail()) << "\n";
            }
        }
        out << "api=OK\nsessions=" << count << "\nmatched_sessions=" << matched << "\n";
        return 0;
    } catch (hresult_error const& e) {
        out << "api=ERROR\nhresult=" << std::hex << uint32_t(e.code()) << "\n";
        return 1;
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring probe, settingsOverride;
    for (int i = 1; i + 1 < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg == L"--probe") probe = argv[++i];
        else if (arg == L"--source-id") testSource = argv[++i];
        else if (arg == L"--settings") settingsOverride = argv[++i];
    }
    LocalFree(argv);
    if (!probe.empty()) return Probe(probe);
    HANDLE singleton = CreateMutexW(nullptr, FALSE, testSource.empty() ? L"Local\\CoverFloat.Native.1" : L"Local\\CoverFloat.Native.Test");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND old = FindWindowW(CLASS_NAME, nullptr)) { ShowWindow(old, SW_SHOWNOACTIVATE); SetForegroundWindow(old); }
        CloseHandle(singleton); return 0;
    }
    try {
        App a;
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        a.settings = settingsOverride.empty() ? (std::filesystem::path(exe).parent_path() / L"云吞.ini").wstring() : settingsOverride;
        auto read = [&](const wchar_t* key, int fallback) { return int(GetPrivateProfileIntW(L"window", key, fallback, a.settings.c_str())); };
        a.topmost = read(L"topmost", 1) != 0;
        a.snapCenter = read(L"snapCenter", 1) != 0;
        a.roundedCorners = read(L"roundedCorners", 1) != 0;
        a.opacity = Clamp(read(L"opacity", 100), 1, 100);
        a.idleOpacity = Clamp(read(L"idleOpacity", a.opacity), 1, 100);
        a.customIdle = read(L"customIdle",0) != 0;
        a.locked = read(L"locked", 0) != 0;
        a.hoverEnabled=read(L"hoverEffect",1)!=0;
        a.hoverAngleTenths=Clamp(read(L"hoverAngleTenths",45),0,450);
        a.dpi = GetDpiForSystem();
        int size = Clamp(read(L"size", a.Dip(300)), a.Dip(144), a.Dip(1000));
        POINT defaultPoint{GetSystemMetrics(SM_CXSCREEN) - size - a.Dip(28), a.Dip(40)};
        a.current = a.IdleAwarePlaceholder(WAIT_TEXT);
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
        wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        wc.lpszClassName = CLASS_NAME;
        RegisterClassExW(&wc);
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | (a.topmost ? WS_EX_TOPMOST : 0), CLASS_NAME,
            L"云吞", WS_POPUP | WS_THICKFRAME, read(L"x", defaultPoint.x), read(L"y", defaultPoint.y),
            size, size, nullptr, nullptr, instance, &a);
        if (!hwnd) throw hresult_error(HRESULT_FROM_WIN32(GetLastError()));
        a.dpi = GetDpiForWindow(hwnd);
        // The rounded region also works on Windows 10. Hide native activation chrome.
        DWMNCRENDERINGPOLICY noFrame = DWMNCRP_DISABLED;
        DwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &noFrame, sizeof(noFrame));
        a.RoundRegion();
        a.Fit();
        a.ApplyOpacity();
        a.shared->hwnd = hwnd;
        a.RefreshArtworkSize(false);
        a.worker = std::thread(Reader, a.shared);
        a.Tray();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        if(!a.ConfigureHoverInput()){a.hoverEnabled=false;a.RoundRegion();a.ApplyOpacity();}
        a.UpdateHover();
        while(a.PumpEvents(INFINITE)){}
        a.Shutdown();
    } catch (...) {
        MessageBoxW(nullptr, L"无法启动云吞。需要 Windows 10 1809 或更新版本。", L"云吞", MB_OK | MB_ICONERROR);
        CloseHandle(singleton); return 1;
    }
    CloseHandle(singleton);
    return 0;
}
