#include "platform/windows/services/win32_system_text_backend.hpp"
#if __has_include("ISystemTextBackend.hpp")
#include "platform/windows/services/win32_ui_text_utils.hpp"
#include "platform/windows/services/win32_com_apartment.hpp"
#include "platform/windows/win32/win32_render_bridge.hpp"
#include "SystemTextStyle.hpp"
#include "SystemTextRole.hpp"
#include "SystemTextWeight.hpp"
#include "float2.hpp"
#include "float4.hpp"
#include <dwrite.h>
#include <d2d1.h>
#include <wincodec.h>
#include <icu.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <list>
#include "platform/windows/services/win32_system_text_key.hpp"
#include <stdexcept>
#include <vector>

namespace helengine::windows {
/// Retains all DirectWrite layouts and their GPU owners until the established renderer flush boundary.
class Win32SystemTextBackend::State final {
public:
    /// Initializes COM before factories and releases it after every COM resource has been destroyed.
    Win32ComApartment Apartment;
    /// Stores one bounded shaped layout and immutable raster metadata in the LRU cache.
    struct Entry {
        /// Holds a precise request identity excluding presentation tint and position.
        std::string Key;
        /// Owns the native layout for shaped line metrics and bidirectional caret placement.
        Microsoft::WRL::ComPtr<IDWriteTextLayout> Layout;
        /// Borrows the renderer-owned texture wrapper until explicitly retired by this cache.
        RuntimeTexture* Texture = nullptr;
        /// Retains pixel-aligned raster bounds and complete typographic dimensions.
        float Left = 0, Top = 0, Width = 0, Height = 0, Ascent = 0, Descent = 0;
        /// Stores bounded raster dimensions and complete line/UTF-16 counts.
        int PixelWidth = 0, PixelHeight = 0, Lines = 0, TextLength = 0;
        /// Marks native Unicode grapheme boundaries independently from ligature shaping clusters.
        std::vector<bool> Boundaries;
        /// Charges pixel storage and a conservative native layout/input estimate to the cache limit.
        size_t Bytes = 0;
    };
    /// Exposes only the current synchronous borrow; a new request or invalidation replaces its entry pointer.
    class Result final : public ISystemTextLayout {
    public:
        /// Borrows one stable cache entry until the next backend request.
        Entry* Current = nullptr;
        /// Fails explicitly when callers use an invalidated layout borrow.
        Entry& Value() const {
            if (!Current) throw std::logic_error("Windows system layout borrow was invalidated; request a new layout.");
            return *Current;
        }
        /// Gets the optional backend-owned raster texture.
        RuntimeTexture* get_Texture() override { return Value().Texture; }
        /// Gets the visible ink enclosure in top-down layout pixels.
        float4 get_RasterBounds() override { auto& e = Value(); return float4(e.Left, e.Top, e.PixelWidth, e.PixelHeight); }
        /// Gets complete typographic dimensions independently from the raster clip.
        float2 get_Size() override { auto& e = Value(); return float2(e.Width, e.Height); }
        /// Gets the complete shaped line count.
        int32_t get_LineCount() override { return Value().Lines; }
        /// Gets the original UTF-16 input count.
        int32_t get_TextLength() override { return Value().TextLength; }
        /// Gets first-line baseline ascent.
        float get_Ascent() override { return Value().Ascent; }
        /// Gets first-line descent including its resolved line spacing.
        float get_Descent() override { return Value().Descent; }
        /// Checks native Unicode grapheme boundaries, including zero and complete text length.
        bool IsCaretBoundary(int32_t index) override {
            auto& e = Value();
            return index >= 0 && index <= e.TextLength && e.Boundaries[index];
        }
        /// Returns primary and secondary native bidi caret positions at a valid cluster edge.
        float4 GetCaret(int32_t index) override {
            if (!IsCaretBoundary(index)) throw std::out_of_range("Windows text caret index is not a composed UTF-16 boundary.");
            auto& e = Value();
            FLOAT x = 0, y = 0, secondary = 0, secondaryY = 0;
            DWRITE_HIT_TEST_METRICS metrics{}, previous{};
            Check(e.Layout->HitTestTextPosition(index, FALSE, &x, &y, &metrics), "Cannot resolve Windows text caret.");
            secondary = x;
            if (index > 0) Check(e.Layout->HitTestTextPosition(index - 1, TRUE, &secondary, &secondaryY, &previous), "Cannot resolve Windows bidi caret.");
            return float4(x, y, metrics.height, secondaryY == y ? secondary : x);
        }
        /// Resolves native visual hit testing to the nearest Unicode grapheme boundary.
        int32_t HitTest(float x, float y) override {
            if (!std::isfinite(x) || !std::isfinite(y)) throw std::invalid_argument("Windows text hit test requires finite coordinates.");
            auto& e = Value();
            BOOL trailing = FALSE, inside = FALSE;
            DWRITE_HIT_TEST_METRICS metrics{};
            Check(e.Layout->HitTestPoint(x, y, &trailing, &inside, &metrics), "Cannot hit test Windows text.");
            const int begin = static_cast<int>(metrics.textPosition);
            const int end = std::min(e.TextLength, static_cast<int>(metrics.textPosition + metrics.length));
            float best = std::numeric_limits<float>::infinity();
            int result = 0;
            for (int index = begin; index <= end; ++index) {
                if (!e.Boundaries[index]) continue;
                auto caret = GetCaret(index);
                float distance = std::abs(caret.X.ToSingle() - x);
                if (distance < best) { best = distance; result = index; }
            }
            if (std::isfinite(best)) return result;
            int index = std::min(e.TextLength, trailing ? end : begin);
            while (index > 0 && !e.Boundaries[index]) --index;
            return index;
        }
    };
    /// Borrows the renderer whose existing resource table owns imported GPU textures.
    Win32RenderManager2D& Renderer;
    /// Owns the DirectWrite shaping factory and software D2D/WIC raster factories.
    Microsoft::WRL::ComPtr<IDWriteFactory> Write;
    Microsoft::WRL::ComPtr<ID2D1Factory> Draw;
    Microsoft::WRL::ComPtr<IWICImagingFactory> Imaging;
    /// Retains cached entries in most-recent-first order and retired wrappers awaiting a draw-safe flush.
    std::list<Entry> Entries;
    std::vector<RuntimeTexture*> Retired;
    /// Exposes exactly one borrowed result wrapper as required by the generated interface.
    Result Borrow;
    /// Tracks charged retained bytes and the environment-specific text size.
    size_t Bytes = 0, RetiredBytes = 0;
    DWORD TextScale = 100;
    /// Retains the native host's system UI face and user locale in request identities.
    std::wstring Family, Locale;
    /// Binds all shaping and renderer imports to the thread which created this backend.
    DWORD Thread = GetCurrentThreadId();
    /// Checks native HRESULTs without silently substituting a partial layout or raster.
    static void Check(HRESULT result, const char* message) {
        if (FAILED(result)) throw std::runtime_error(std::string(message) + " HRESULT=" + std::to_string(static_cast<unsigned long>(result)));
    }
    /// Resolves native factories and the current system message-font family.
    explicit State(Win32RenderManager2D& renderer) : Renderer(renderer) {
        Check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(Write.GetAddressOf())), "Cannot create DirectWrite factory.");
        Check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, Draw.GetAddressOf()), "Cannot create Direct2D text raster factory.");
        Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Imaging.GetAddressOf())), "Cannot create WIC text raster factory.");
        NONCLIENTMETRICSW metrics{}; metrics.cbSize = sizeof(metrics);
        if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) throw std::runtime_error("Cannot resolve Windows system UI font.");
        Family = metrics.lfMessageFont.lfFaceName;
        wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
        if (!GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH)) throw std::runtime_error("Cannot resolve Windows text locale.");
        Locale = locale; TextScale = Win32UiTextUtils::TextScalePercent();
    }
    /// Enforces the existing single-threaded native renderer contract.
    void CheckThread() const {
        if (Thread != GetCurrentThreadId()) throw std::logic_error("Windows system text requires its renderer thread.");
    }
    /// Retires one entry's texture while preserving its wrapper for already queued commands.
    void Retire(Entry& entry) {
        if (entry.Texture) { Retired.push_back(entry.Texture); RetiredBytes += static_cast<size_t>(entry.PixelWidth) * entry.PixelHeight * 4; }
        entry.Texture = nullptr;
    }
    /// Discards all cache identities while retaining command-safe GPU wrappers until flush.
    void Invalidate() {
        Borrow.Current = nullptr;
        for (auto& entry : Entries) Retire(entry);
        Entries.clear(); Bytes = 0;
    }
    /// Uses native rounding only when the user's installed font collection supplies that design.
    std::wstring ResolveFamily(bool rounded) {
        if (!rounded) return Family;
        Microsoft::WRL::ComPtr<IDWriteFontCollection> collection;
        Check(Write->GetSystemFontCollection(&collection), "Cannot resolve Windows rounded system font collection.");
        UINT32 index = 0; BOOL exists = FALSE;
        Check(collection->FindFamilyName(L"Arial Rounded MT Bold", &index, &exists), "Cannot resolve Windows rounded font family.");
        // Windows has no mandatory rounded UI face; keep the platform UI family when that optional design is absent.
        return exists ? L"Arial Rounded MT Bold" : Family;
    }
    /// Produces complete native metrics, then bounds and uploads only the requested raster intersection.
    Entry Build(std::string key, const std::wstring& text, SystemTextStyle* style, float scale, int width, bool wrap, int alignment, bool clipped, float4 window) {
        Entry entry; entry.Key = std::move(key); entry.TextLength = static_cast<int>(text.size());
        static constexpr float sizes[] = {34, 28, 17, 17, 16, 13, 12};
        static constexpr DWRITE_FONT_WEIGHT weights[] = {DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_WEIGHT_BOLD};
        float point = style->get_PointSize() > 0 ? style->get_PointSize() : sizes[static_cast<int>(style->get_Role())];
        float size = point * scale * TextScale / 100.f;
        if (!std::isfinite(size) || size <= 0 || size > 2048) throw std::length_error("Windows system font exceeds raster limits.");
        auto family = ResolveFamily(style->get_Rounded());
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        Check(Write->CreateTextFormat(family.c_str(), nullptr, weights[static_cast<int>(style->get_Weight())], DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, Locale.c_str(), &format), "Cannot create Windows system text format.");
        Check(format->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP), "Cannot set Windows text wrapping.");
        // Portable alignment is left/center/right; DirectWrite orders leading/trailing/center.
        if (width > 0) Check(format->SetTextAlignment(alignment == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : alignment == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING), "Cannot set Windows text alignment.");
        const float layoutWidth = width > 0 ? static_cast<float>(width) : 1048576.f;
        constexpr float layoutHeight = 2097152.f;
        Check(Write->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format.Get(), layoutWidth, layoutHeight, &entry.Layout), "Cannot shape Windows system text.");
        DWRITE_TEXT_METRICS metrics{};
        Check(entry.Layout->GetMetrics(&metrics), "Cannot measure Windows system text.");
        if (metrics.lineCount > 1024) throw std::length_error("Windows system text exceeds 1024 shaped lines.");
        entry.Width = metrics.widthIncludingTrailingWhitespace; entry.Height = metrics.height; entry.Lines = static_cast<int>(metrics.lineCount);
        std::vector<DWRITE_LINE_METRICS> lines(metrics.lineCount);
        UINT32 actual = 0;
        Check(entry.Layout->GetLineMetrics(lines.data(), static_cast<UINT32>(lines.size()), &actual), "Cannot measure Windows text lines.");
        if (!lines.empty()) { entry.Ascent = lines.front().baseline; entry.Descent = lines.front().height - entry.Ascent; }
        entry.Boundaries.assign(text.size() + 1, false); entry.Boundaries[0] = true;
        UErrorCode unicodeStatus = U_ZERO_ERROR;
        std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> boundaries(ubrk_open(UBRK_CHARACTER, nullptr, reinterpret_cast<const UChar*>(text.data()), static_cast<int32_t>(text.size()), &unicodeStatus), &ubrk_close);
        if (U_FAILURE(unicodeStatus) || !boundaries) throw std::runtime_error("Cannot resolve Windows Unicode grapheme boundaries.");
        for (int32_t index = ubrk_first(boundaries.get()); index != UBRK_DONE; index = ubrk_next(boundaries.get())) entry.Boundaries[index] = true;
        entry.Bytes = sizeof(Entry) + entry.Key.capacity() + text.size() * 32 + entry.Boundaries.size();
        if (text.empty()) return entry;
        DWRITE_OVERHANG_METRICS overhang{};
        Check(entry.Layout->GetOverhangMetrics(&overhang), "Cannot measure Windows text ink.");
        float left = -overhang.left, top = -overhang.top;
        float right = layoutWidth + overhang.right, bottom = layoutHeight + overhang.bottom;
        if (right <= left || bottom <= top) return entry;
        left -= 1; top -= 1; right += 1; bottom += 1;
        if (clipped) {
            if (window.Z.ToSingle() == 0 || window.W.ToSingle() == 0) return entry;
            left = std::max(left, window.X.ToSingle()); top = std::max(top, window.Y.ToSingle());
            right = std::min(right, window.X.ToSingle() + window.Z.ToSingle()); bottom = std::min(bottom, window.Y.ToSingle() + window.W.ToSingle());
        }
        if (right <= left || bottom <= top) return entry;
        entry.Left = std::floor(left); entry.Top = std::floor(top);
        entry.PixelWidth = static_cast<int>(std::ceil(right) - entry.Left); entry.PixelHeight = static_cast<int>(std::ceil(bottom) - entry.Top);
        if (entry.PixelWidth > 4096 || entry.PixelHeight > 4096 || static_cast<uint64_t>(entry.PixelWidth) * entry.PixelHeight > 4194304)
            throw std::length_error("Windows system text exceeds 4096 dimensions or its 16 MiB raster bound.");
        Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
        Check(Imaging->CreateBitmap(entry.PixelWidth, entry.PixelHeight, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap), "Cannot create Windows text raster bitmap.");
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
        auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        Check(Draw->CreateWicBitmapRenderTarget(bitmap.Get(), properties, &target), "Cannot create Windows text raster target.");
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        Check(target->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &brush), "Cannot create Windows text raster brush.");
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->BeginDraw(); target->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
        if (clipped) target->PushAxisAlignedClip(D2D1::RectF(window.X.ToSingle() - entry.Left, window.Y.ToSingle() - entry.Top, window.X.ToSingle() + window.Z.ToSingle() - entry.Left, window.Y.ToSingle() + window.W.ToSingle() - entry.Top), D2D1_ANTIALIAS_MODE_ALIASED);
        target->DrawTextLayout(D2D1::Point2F(-entry.Left, -entry.Top), entry.Layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        if (clipped) target->PopAxisAlignedClip();
        Check(target->EndDraw(), "Cannot rasterize Windows system text.");
        const UINT stride = entry.PixelWidth * 4;
        std::vector<uint8_t> pixels(static_cast<size_t>(stride) * entry.PixelHeight);
        Check(bitmap->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()), "Cannot copy Windows text raster pixels.");
        for (size_t index = 0; index < pixels.size(); index += 4) pixels[index] = pixels[index + 1] = pixels[index + 2] = 255;
        D3D11_TEXTURE2D_DESC description{};
        description.Width = entry.PixelWidth; description.Height = entry.PixelHeight; description.MipLevels = 1; description.ArraySize = 1;
        description.Format = DXGI_FORMAT_R8G8B8A8_UNORM; description.SampleDesc.Count = 1; description.Usage = D3D11_USAGE_IMMUTABLE; description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA initial{}; initial.pSysMem = pixels.data(); initial.SysMemPitch = stride;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Check(Renderer.GetGraphicsDevice()->CreateTexture2D(&description, &initial, &texture), "Cannot upload Windows system text texture.");
        entry.Texture = Renderer.ImportGpuTexture(texture.Get()); entry.Bytes += pixels.size();
        return entry;
    }
};
Win32SystemTextBackend::Win32SystemTextBackend(Win32RenderManager2D& renderer) : Data(std::make_unique<State>(renderer)) {}
Win32SystemTextBackend::~Win32SystemTextBackend() { Invalidate(); FlushRetiredTextures(); }
int32_t Win32SystemTextBackend::get_MaximumTextLength() { return 16384; }
ISystemTextLayout* Win32SystemTextBackend::Layout(HeCppString text, SystemTextStyle* style, float scale, int32_t width, bool wrap, TextAlignment alignment) {
    return LayoutRequest(text, style, scale, width, wrap, alignment, false, float4(0, 0, 0, 0));
}
ISystemTextLayout* Win32SystemTextBackend::LayoutClipped(HeCppString text, SystemTextStyle* style, float scale, int32_t width, bool wrap, TextAlignment alignment, float4 window) {
    return LayoutRequest(text, style, scale, width, wrap, alignment, true, window);
}
ISystemTextLayout* Win32SystemTextBackend::LayoutRequest(HeCppString text, SystemTextStyle* style, float scale, int32_t width, bool wrap, TextAlignment alignment, bool clipped, float4 window) {
    auto& state = *Data; state.CheckThread(); state.Borrow.Current = nullptr;
    if (!style || !std::isfinite(scale) || scale <= 0 || scale > 64 || width < 0 || width > 65536 || (wrap && width == 0)) throw std::invalid_argument("Invalid Windows system text style, scale or layout width.");
    if (static_cast<int>(style->get_Role()) < 0 || static_cast<int>(style->get_Role()) > 6 || static_cast<int>(style->get_Weight()) < 0 || static_cast<int>(style->get_Weight()) > 3 || static_cast<int>(alignment) < 0 || static_cast<int>(alignment) > 2) throw std::invalid_argument("Unknown Windows system typography role, weight or alignment.");
    if (!std::isfinite(style->get_PointSize()) || style->get_PointSize() < 0 || style->get_PointSize() > 256) throw std::invalid_argument("Invalid Windows system text point size.");
    const float x = window.X.ToSingle(), y = window.Y.ToSingle(), w = window.Z.ToSingle(), h = window.W.ToSingle();
    if (clipped && (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h) || w < 0 || h < 0 || !std::isfinite(x + w) || !std::isfinite(y + h))) throw std::invalid_argument("Invalid Windows system text raster window.");
    DWORD textScale = Win32UiTextUtils::TextScalePercent();
    if (textScale != state.TextScale) { state.Invalidate(); state.TextScale = textScale; }
    if (text.raw().size() > 65536) throw std::length_error("Windows UI text exceeds its UTF-8 byte bound.");
    std::string key = Win32SystemTextKey::Create(text.raw(),static_cast<int>(style->get_Role()),
        static_cast<int>(style->get_Weight()),style->get_Rounded(),style->get_PointSize(),scale,width,wrap,
        static_cast<int>(alignment),clipped,x,y,w,h);
    for (auto iterator = state.Entries.begin(); iterator != state.Entries.end(); ++iterator) {
        if (iterator->Key == key) { state.Entries.splice(state.Entries.begin(), state.Entries, iterator); state.Borrow.Current = &state.Entries.front(); return &state.Borrow; }
    }
    auto nativeText = Win32UiTextUtils::Decode(text.raw());
    auto entry = state.Build(std::move(key), nativeText, style, scale, width, wrap, static_cast<int>(alignment), clipped, window);
    constexpr size_t limit = 32 * 1024 * 1024;
    while (!state.Entries.empty() && (state.Entries.size() >= 256 || state.Bytes + entry.Bytes > limit)) {
        auto& oldest = state.Entries.back(); state.Bytes -= oldest.Bytes; state.Retire(oldest); state.Entries.pop_back();
    }
    if (entry.Bytes + state.Bytes + state.RetiredBytes > 64 * 1024 * 1024) {
        if (entry.Texture) state.Renderer.ReleaseTexture(entry.Texture);
        throw std::length_error("Windows system text exceeded its retained command-safe memory bound before renderer flush.");
    }
    state.Bytes += entry.Bytes; state.Entries.push_front(std::move(entry)); state.Borrow.Current = &state.Entries.front();
    return &state.Borrow;
}
void Win32SystemTextBackend::Invalidate() { Data->CheckThread(); Data->Invalidate(); }
bool Win32SystemTextBackend::HasRetiredTextures() const { return !Data->Retired.empty(); }
void Win32SystemTextBackend::FlushRetiredTextures() {
    Data->CheckThread();
    for (auto* texture : Data->Retired) Data->Renderer.ReleaseTexture(texture);
    Data->Retired.clear(); Data->RetiredBytes = 0;
}
}
#endif
