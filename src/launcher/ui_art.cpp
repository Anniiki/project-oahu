#include "ui_art.hpp"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace tdur::launcher {
namespace {
using Microsoft::WRL::ComPtr;

struct Stop {
    float at;
    UINT32 rgb;
    float alpha = 1;
};

// Everything is placed in shares of the area, so the drawing follows any
// size of the window. A resource that is refused leaves its part out.
class Canvas {
  public:
    Canvas(ID2D1RenderTarget* target, D2D1_RECT_F area)
        : target_(target), area_(area) {}

    [[nodiscard]] D2D1_POINT_2F at(float x, float y) const {
        return {area_.left + x * width(), area_.top + y * height()};
    }
    [[nodiscard]] float width() const { return area_.right - area_.left; }
    [[nodiscard]] float height() const { return area_.bottom - area_.top; }

    [[nodiscard]] ComPtr<ID2D1GradientStopCollection>
    stops(std::initializer_list<Stop> list) const {
        D2D1_GRADIENT_STOP values[8]{};
        UINT32 count = 0;
        for (const auto& stop : list)
            values[count++] = {stop.at, D2D1::ColorF(stop.rgb, stop.alpha)};
        ComPtr<ID2D1GradientStopCollection> result;
        target_->CreateGradientStopCollection(values, count, &result);
        return result;
    }
    // From the top to the bottom of a band.
    void band(float top, float bottom, std::initializer_list<Stop> list) {
        ComPtr<ID2D1LinearGradientBrush> brush;
        const auto collection = stops(list);
        if (!collection ||
            FAILED(target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(at(0, top), at(0, bottom)),
                collection.Get(), &brush)))
            return;
        const auto first = at(0, top), last = at(1, bottom);
        target_->FillRectangle({first.x, first.y, last.x, last.y}, brush.Get());
    }
    void side(float from, float to, std::initializer_list<Stop> list) {
        ComPtr<ID2D1LinearGradientBrush> brush;
        const auto collection = stops(list);
        if (!collection ||
            FAILED(target_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(at(from, 0), at(to, 0)),
                collection.Get(), &brush)))
            return;
        const auto first = at(from, 0), last = at(to, 1);
        target_->FillRectangle({first.x, first.y, last.x, last.y}, brush.Get());
    }
  private:
    ID2D1RenderTarget* target_;
    D2D1_RECT_F area_;
};

// Draws inside a rounded rectangle.
template <typename Draw>
void rounded(ID2D1Factory* factory, ID2D1RenderTarget* target, D2D1_RECT_F area,
             float radius, Draw draw) {
    ComPtr<ID2D1RoundedRectangleGeometry> cut;
    ComPtr<ID2D1Layer> layer;
    if (FAILED(factory->CreateRoundedRectangleGeometry({area, radius, radius},
                                                       &cut)) ||
        FAILED(target->CreateLayer(nullptr, &layer)))
        return;
    target->PushLayer(D2D1::LayerParameters(area, cut.Get()), layer.Get());
    draw();
    target->PopLayer();
}

// Pixels of one drawing unit: the scale of the screen and of the page.
float pixels_per_unit(ID2D1RenderTarget* target) {
    float dpi = 96, vertical = 96;
    target->GetDpi(&dpi, &vertical);
    D2D1_MATRIX_3X2_F scale{};
    target->GetTransform(&scale);
    return dpi / 96 * scale._11;
}

// A picture of the program at `width` pixels, B8G8R8X8, rows from the top.
std::vector<std::uint32_t> picture_pixels(const wchar_t* name, UINT width,
                                          UINT& height) {
    const HMODULE module = GetModuleHandleW(nullptr);
    const HRSRC place = FindResourceW(module, name, RT_RCDATA);
    const HGLOBAL loaded = place ? LoadResource(module, place) : nullptr;
    auto* bytes = loaded ? static_cast<BYTE*>(LockResource(loaded)) : nullptr;
    if (!bytes)
        return {};
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                    COINIT_DISABLE_OLE1DDE);
    std::vector<std::uint32_t> pixels;
    {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> colours;
        ComPtr<IWICBitmapScaler> scaled;
        UINT from_width = 0, from_height = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                       CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&wic))) &&
            SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(
                bytes, SizeofResource(module, place))) &&
            SUCCEEDED(wic->CreateDecoderFromStream(
                stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) &&
            SUCCEEDED(frame->GetSize(&from_width, &from_height)) &&
            from_width != 0 &&
            SUCCEEDED(wic->CreateFormatConverter(&colours)) &&
            SUCCEEDED(colours->Initialize(frame.Get(),
                                          GUID_WICPixelFormat32bppBGR,
                                          WICBitmapDitherTypeNone, nullptr, 0,
                                          WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(wic->CreateBitmapScaler(&scaled))) {
            height = std::max(1u, MulDiv(width, from_height, from_width) > 0
                                      ? static_cast<UINT>(MulDiv(
                                            width, from_height, from_width))
                                      : 1u);
            pixels.resize(static_cast<std::size_t>(width) * height);
            if (FAILED(scaled->Initialize(colours.Get(), width, height,
                                          WICBitmapInterpolationModeFant)) ||
                FAILED(scaled->CopyPixels(
                    nullptr, width * 4, static_cast<UINT>(pixels.size() * 4),
                    reinterpret_cast<BYTE*>(pixels.data()))))
                pixels.clear();
        }
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    return pixels;
}

// Fills the area with the picture, cut rather than stretched. `x` and `y` say
// which share of the cut goes to the left and to the top.
void fill_with(ID2D1RenderTarget* target, Picture& kept, const wchar_t* name,
               D2D1_RECT_F area, float x, float y) {
    const float width = area.right - area.left;
    const float height = area.bottom - area.top;
    if (width <= 0 || height <= 0)
        return;
    // A few sizes only: a window being resized does not read it every time.
    constexpr float kRatio[] = {2.0f, 1.6f};
    const float ratio = kRatio[std::wstring_view(name) == L"OAHU_SPACE"];
    const float needed =
        std::max(width, height * ratio) * pixels_per_unit(target);
    UINT step = 640;
    for (const UINT next : {960u, 1280u, 1920u, 2560u})
        if (static_cast<float>(step) < needed)
            step = next;
    if (kept.width != step) {
        kept = {};
        kept.width = step;
        UINT rows = 0;
        const auto pixels = picture_pixels(name, step, rows);
        if (!pixels.empty())
            target->CreateBitmap(
                D2D1::SizeU(step, rows), pixels.data(), step * 4,
                D2D1::BitmapProperties(D2D1::PixelFormat(
                    DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)),
                kept.bitmap.GetAddressOf());
    }
    if (!kept.bitmap)
        return;
    const auto size = kept.bitmap->GetSize();
    const float cut = std::min(size.width / width, size.height / height);
    const float left = (size.width - width * cut) * x;
    const float top = (size.height - height * cut) * y;
    target->DrawBitmap(
        kept.bitmap.Get(), area, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
        D2D1::RectF(left, top, left + width * cut, top + height * cut));
}
} // namespace

void draw_earth(ID2D1Factory* factory, ID2D1RenderTarget* target,
                Pictures& pictures, D2D1_RECT_F area, float radius) {
    rounded(factory, target, area, radius, [&] {
        fill_with(target, pictures.earth, L"OAHU_EARTH", area, 1, 0.35f);
        // Shade under the words, at the left and at the bottom.
        Canvas c(target, area);
        c.side(0, 0.62f, {{0, 0x02050C, 0.72f}, {1, 0x02050C, 0}});
        c.band(0.62f, 1, {{0, 0x02050C, 0}, {1, 0x02050C, 0.45f}});
    });
}

void draw_space(ID2D1RenderTarget* target, Pictures& pictures,
                D2D1_RECT_F area) {
    fill_with(target, pictures.space, L"OAHU_SPACE", area, 0.5f, 1);
    // The Earth stays behind the words.
    Canvas c(target, area);
    c.band(0.55f, 1, {{0, 0x02050C, 0}, {1, 0x02050C, 0.62f}});
}

namespace {
// The logo at `size` pixels, B8G8R8A8 premultiplied, rows from the top. The
// icon holds the usual sizes exactly, up to 400 %.
std::vector<std::uint32_t> logo_pixels(int size) {
    const auto icon =
        static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), L"OAHU_ICON",
                                      IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
    if (!icon)
        return {};
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(size) * size);
    ICONINFO parts{};
    int rows = 0;
    if (GetIconInfo(icon, &parts)) {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER),
                          size,
                          -size,
                          1,
                          32,
                          BI_RGB,
                          0,
                          0,
                          0,
                          0,
                          0};
        const HDC screen = GetDC(nullptr);
        rows = GetDIBits(screen, parts.hbmColor, 0, static_cast<UINT>(size),
                         pixels.data(), &info, DIB_RGB_COLORS);
        ReleaseDC(nullptr, screen);
        DeleteObject(parts.hbmColor);
        DeleteObject(parts.hbmMask);
    }
    DestroyIcon(icon);
    if (rows != size)
        return {};
    for (auto& pixel : pixels) {
        const std::uint32_t alpha = pixel >> 24;
        const auto part = [&](int shift) {
            return ((pixel >> shift & 0xFF) * alpha + 127) / 255 << shift;
        };
        pixel = alpha << 24 | part(16) | part(8) | part(0);
    }
    return pixels;
}
} // namespace

void draw_mark(ID2D1RenderTarget* target, D2D1_RECT_F area) {
    const int size =
        std::clamp(static_cast<int>(std::lround((area.right - area.left) *
                                                pixels_per_unit(target))),
                   16, 256);
    // One size at a time: it changes with the scale of the screen only.
    static int kept = 0;
    static std::vector<std::uint32_t> pixels;
    if (kept != size) {
        pixels = logo_pixels(size);
        kept = size;
    }
    if (pixels.empty())
        return;
    ComPtr<ID2D1Bitmap> bitmap;
    const auto side = static_cast<UINT32>(size);
    if (SUCCEEDED(target->CreateBitmap(
            D2D1::SizeU(side, side), pixels.data(), side * 4,
            D2D1::BitmapProperties(D2D1::PixelFormat(
                DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
            bitmap.GetAddressOf())))
        target->DrawBitmap(bitmap.Get(), area);
}

void draw_rail_light(ID2D1RenderTarget* target, D2D1_RECT_F area) {
    Canvas c(target, area);
    c.band(0, 1, {{0, 0x050A14, 0.86f}, {1, 0x050A14, 0.62f}});
    // The electric blue edge of the atmosphere.
    const float edge = 1 / c.width();
    c.side(1 - edge, 1, {{0, 0x1E8CFF, 0.55f}, {1, 0x1E8CFF, 0.55f}});
}

} // namespace tdur::launcher
