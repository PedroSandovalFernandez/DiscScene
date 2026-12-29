// Per-frame 2D overlays (player panel, CD spindle, toolbar, hints, status) drawn
// with Direct2D. GDI+ was used here before, but GDI+ serializes on a process-wide
// lock, so every artwork decode in a worker thread froze the render loop.
#include "D3D11PrototypeRenderer.h"
#include <DirectXMath.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace miau {
using Microsoft::WRL::ComPtr;

namespace {
enum StatusIcon { Searching = 7, Downloading = 9, Saving, Notice, Warning };
D2D1_COLOR_F Rgba(int r, int g, int b, float a) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, std::clamp(a, 0.0f, 1.0f));
}

ComPtr<ID2D1PathGeometry> Combine(ID2D1Factory* factory, ID2D1Geometry* a, ID2D1Geometry* b, D2D1_COMBINE_MODE mode) {
    ComPtr<ID2D1PathGeometry> out;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&out)) || FAILED(out->Open(&sink))) return nullptr;
    a->CombineWithGeometry(b, mode, nullptr, sink.Get());
    sink->Close();
    return out;
}

ComPtr<ID2D1PathGeometry> Polygon(ID2D1Factory* factory, const D2D1_POINT_2F* points, size_t count, bool closed = true) {
    ComPtr<ID2D1PathGeometry> out;
    ComPtr<ID2D1GeometrySink> sink;
    if (!count || FAILED(factory->CreatePathGeometry(&out)) || FAILED(out->Open(&sink))) return nullptr;
    sink->BeginFigure(points[0], closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLines(points + 1, UINT32(count - 1));
    sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    sink->Close();
    return out;
}

constexpr const wchar_t* kLabels[9] = {L"Frente", L"Trasera", L"Lomo", L"Abrir", L"Dentro", L"CD",
    L"Arte", L"Buscar", L"Ajustes"};
constexpr const wchar_t* kHints[9] = {L"Ver la portada", L"Ver la contraportada", L"Ver el lomo",
    L"Abrir la caja", L"Ver el interior de la caja", L"Orientar el CD para leer la etiqueta",
    L"Elegir o cambiar el arte del álbum", L"Buscar en internet el arte que falta", L"Configuración"};
} // namespace

void D3D11PrototypeRenderer::SetPointer(int x, int y) {
    if (x < 0) { pointer_ = {-1, -1}; pointerMoved_ = {}; return; }
    if (x != pointer_.x || y != pointer_.y) {
        pointer_ = {x, y};
        pointerMoved_ = std::chrono::steady_clock::now();
    }
}

bool D3D11PrototypeRenderer::BeginOverlay(HDC dc, int width, int height) {
    if (!dc || width <= 0 || height <= 0) return false;
    if (!d2dFactory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf())))
        return false;
    if (!dwrite_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) return false;
        dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"es-es", &labelFormat_);
        dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"es-es", &hintFormat_);
        for (auto* format : {labelFormat_.Get(), hintFormat_.Get()}) if (format) {
            format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (labelFormat_) labelFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    if (!d2d_) {
        const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(d2dFactory_->CreateDCRenderTarget(&props, d2d_.GetAddressOf()))) return false;
        d2d_->CreateSolidColorBrush(Rgba(255, 255, 255, 1), brush_.ReleaseAndGetAddressOf());
        d2d_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        panelBitmap_.Reset();
    }
    const RECT bounds{0, 0, width, height};
    if (!brush_ || FAILED(d2d_->BindDC(dc, &bounds))) return false;
    d2d_->BeginDraw();
    d2d_->SetTransform(D2D1::Matrix3x2F::Identity());
    return true;
}

void D3D11PrototypeRenderer::EndOverlay() {
    if (d2d_ && d2d_->EndDraw() == D2DERR_RECREATE_TARGET) {
        d2d_.Reset();
        brush_.Reset();
        panelBitmap_.Reset();
    }
}

void D3D11PrototypeRenderer::DrawPlayerOverlay(const RECT& rect, const RECT* protectedDisc, float opacity) {
    if (opacity <= 0.001f) return;
    const int ventStep = renderQualityMode_ == 0 ? 2 : 1;
    const int panelW = std::max(1, int(rect.right - rect.left)), panelH = std::max(1, int(rect.bottom - rect.top));
    const float side = float(std::min(panelW, panelH));
    if (!panelBitmap_ || panelBitmapW_ != panelW || panelBitmapH_ != panelH || panelBitmapStep_ != ventStep) {
        // Static panel art is rendered once per size into a cached bitmap.
        ComPtr<ID2D1BitmapRenderTarget> layer;
        if (FAILED(d2d_->CreateCompatibleRenderTarget(D2D1::SizeF(float(panelW), float(panelH)), &layer))) return;
        ComPtr<ID2D1SolidColorBrush> b;
        layer->CreateSolidColorBrush(Rgba(0, 0, 0, 0), &b);
        layer->BeginDraw();
        layer->Clear(Rgba(0, 0, 0, 0));
        const float cx = panelW * 0.5f, cy = panelH * 0.5f;
        const float panel = side * 0.96f, half = panel * 0.5f;
        const float x = cx - half, y = cy - half, corner = panel * 0.055f;
        const auto body = D2D1::RoundedRect(D2D1::RectF(x, y, x + panel, y + panel), corner, corner);
        auto shadow = body;
        shadow.rect.top += panel * 0.018f;
        shadow.rect.bottom += panel * 0.018f;
        b->SetColor(Rgba(0, 0, 0, 90 / 255.0f));
        layer->FillRoundedRectangle(shadow, b.Get());
        const D2D1_GRADIENT_STOP stops[] = {{0.0f, Rgba(61, 66, 72, 1)}, {1.0f, Rgba(25, 28, 33, 1)}};
        ComPtr<ID2D1GradientStopCollection> collection;
        ComPtr<ID2D1LinearGradientBrush> gradient;
        layer->CreateGradientStopCollection(stops, 2, &collection);
        if (collection) layer->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
            D2D1::Point2F(x, y), D2D1::Point2F(x + panel, y + panel)), collection.Get(), &gradient);
        if (gradient) layer->FillRoundedRectangle(body, gradient.Get());
        b->SetColor(Rgba(120, 131, 143, 185 / 255.0f));
        layer->DrawRoundedRectangle(body, b.Get(), std::max(1.0f, side * 0.003f));
        b->SetColor(Rgba(12, 15, 20, 190 / 255.0f));
        const float pitch = panel * 5.6f / 137.0f, dot = std::max(0.55f, panel * 0.58f / 137.0f);
        for (int row = -11; row <= 11; row += ventStep) for (int col = -11; col <= 11; col += ventStep) {
            if (std::hypot(float(col), float(row)) < 9.9f) continue;
            const float px = cx + col * pitch, py = cy + row * pitch;
            if (px < x + panel * 0.04f || px > x + panel * 0.96f || py < y + panel * 0.04f || py > y + panel * 0.96f) continue;
            layer->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), dot, dot), b.Get());
        }
        const float well = panel * 58.5f / 137.0f;
        b->SetColor(Rgba(13, 17, 23, 1));
        layer->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), well, well), b.Get());
        b->SetColor(Rgba(117, 139, 155, 125 / 255.0f));
        layer->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), well, well), b.Get(), std::max(1.0f, panel * 0.002f));
        layer->EndDraw();
        panelBitmap_.Reset();
        layer->GetBitmap(&panelBitmap_);
        panelBitmapW_ = panelW; panelBitmapH_ = panelH; panelBitmapStep_ = ventStep;
    }
    if (!panelBitmap_) return;

    const D2D1_RECT_F destination = D2D1::RectF(float(rect.left), float(rect.top),
        float(rect.left + panelW), float(rect.top + panelH));
    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    if (protectedDisc) {
        // Keep the 3D CD visible: the panel is masked out where the disc sits.
        const float discSide = std::min(float(protectedDisc->right - protectedDisc->left),
            float(protectedDisc->bottom - protectedDisc->top));
        const float radius = discSide * 0.42f;
        const float cx = (protectedDisc->left + protectedDisc->right) * 0.5f;
        const float cy = (protectedDisc->top + protectedDisc->bottom) * 0.5f;
        ComPtr<ID2D1RectangleGeometry> bounds;
        ComPtr<ID2D1EllipseGeometry> disc;
        ComPtr<ID2D1Layer> layer;
        d2dFactory_->CreateRectangleGeometry(destination, &bounds);
        d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), &disc);
        d2d_->CreateLayer(&layer);
        const auto mask = bounds && disc ? Combine(d2dFactory_.Get(), bounds.Get(), disc.Get(), D2D1_COMBINE_MODE_EXCLUDE) : nullptr;
        if (mask && layer) {
            d2d_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), mask.Get(),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), alpha), layer.Get());
            d2d_->DrawBitmap(panelBitmap_.Get(), destination);
            d2d_->PopLayer();
        }
        // The transparent clamping ring would otherwise show only the clear colour:
        // add a faint, aligned glimpse of the dotted panel there.
        const float panelCx = (rect.left + rect.right) * 0.5f, panelCy = (rect.top + rect.bottom) * 0.5f;
        if (std::abs(cx - panelCx) < side * 0.22f && std::abs(cy - panelCy) < side * 0.22f) {
            const float inner = radius * (discClearOuterRadius_ / 0.5f);
            const D2D1_GRADIENT_STOP stops[] = {{0.0f, Rgba(61, 66, 72, 55 / 255.0f * alpha)}, {1.0f, Rgba(61, 66, 72, 0)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            ComPtr<ID2D1RadialGradientBrush> backing;
            d2d_->CreateGradientStopCollection(stops, 2, &collection);
            if (collection) d2d_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), inner, inner), collection.Get(), &backing);
            if (backing) d2d_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), inner, inner), backing.Get());
            const int ventStepNow = ventStep;
            const float pitch = side * 0.96f * 5.6f / 137.0f;
            const float dot = std::max(0.55f, side * 0.96f * 0.58f / 137.0f);
            for (int row = -5; row <= 5; row += ventStepNow) for (int col = -5; col <= 5; col += ventStepNow) {
                const float px = panelCx + col * pitch, py = panelCy + row * pitch;
                const float distance = std::hypot(px - cx, py - cy);
                if (distance >= inner - dot) continue;
                const float fade = std::clamp((inner - distance) / (inner * 0.35f), 0.0f, 1.0f);
                brush_->SetColor(Rgba(12, 15, 20, 95 / 255.0f * alpha * fade));
                d2d_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), dot, dot), brush_.Get());
            }
        }
    } else {
        d2d_->DrawBitmap(panelBitmap_.Get(), destination, alpha);
    }
}

void D3D11PrototypeRenderer::DrawPlayerHub(const RECT& rect, double discAngleDegrees, float opacity, const RECT* movingDisc) {
    if (opacity <= 0.001f) return;
    ComPtr<ID2D1Layer> layer;
    ComPtr<ID2D1PathGeometry> mask;
    if (movingDisc) {
        // The spindle is behind the moving 3D disc: only its centre hole may reveal it.
        const float radius = 0.42f * std::min(float(movingDisc->right - movingDisc->left),
            float(movingDisc->bottom - movingDisc->top));
        const float discCx = (movingDisc->left + movingDisc->right) * 0.5f;
        const float discCy = (movingDisc->top + movingDisc->bottom) * 0.5f;
        ComPtr<ID2D1EllipseGeometry> outer, hole;
        ComPtr<ID2D1RectangleGeometry> everything;
        d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(discCx, discCy), radius, radius), &outer);
        d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(discCx, discCy), radius * 0.118f, radius * 0.118f), &hole);
        d2dFactory_->CreateRectangleGeometry(D2D1::RectF(-1e5f, -1e5f, 1e5f, 1e5f), &everything);
        if (outer && hole && everything)
            if (const auto ring = Combine(d2dFactory_.Get(), outer.Get(), hole.Get(), D2D1_COMBINE_MODE_EXCLUDE))
                mask = Combine(d2dFactory_.Get(), everything.Get(), ring.Get(), D2D1_COMBINE_MODE_EXCLUDE);
        d2d_->CreateLayer(&layer);
        if (mask && layer) d2d_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), mask.Get()), layer.Get());
    }
    const float side = std::min(float(rect.right - rect.left), float(rect.bottom - rect.top));
    const float cx = (rect.left + rect.right) * 0.5f + side * float(std::clamp(discOffsetXPercent_, -40.0, 40.0) / 100.0);
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float r = side * 0.42f * float(std::clamp(discScalePercent_, 50.0, 180.0) / 100.0) * 0.118f;
    const float a = std::clamp(opacity, 0.0f, 1.0f);
    const float rimWidth = std::max(0.7f, side * 0.002f), shineWidth = std::max(0.6f, side * 0.0015f);
    const auto centre = D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r);
    brush_->SetColor(Rgba(22, 24, 28, a));
    d2d_->FillEllipse(centre, brush_.Get());
    brush_->SetColor(Rgba(111, 119, 130, a * 210 / 255.0f));
    d2d_->DrawEllipse(centre, brush_.Get(), rimWidth);
    const float phase = float(discAngleDegrees * DirectX::XM_PI / 180.0);
    auto point = [&](float radius, float angle) {
        return D2D1::Point2F(cx + r * radius * std::cos(angle + phase), cy + r * radius * std::sin(angle + phase));
    };
    for (int i = 0; i < 3; ++i) {
        const float angle = i * DirectX::XM_2PI / 3.0f;
        const D2D1_POINT_2F tooth[] = {point(0.60f, angle - 0.23f), point(0.96f, angle - 0.15f),
            point(1.03f, angle), point(0.96f, angle + 0.15f), point(0.60f, angle + 0.23f)};
        if (const auto shape = Polygon(d2dFactory_.Get(), tooth, 5)) {
            brush_->SetColor(Rgba(65, 69, 76, a));
            d2d_->FillGeometry(shape.Get(), brush_.Get());
        }
        brush_->SetColor(Rgba(179, 189, 200, a * 205 / 255.0f));
        d2d_->DrawLine(tooth[0], tooth[1], brush_.Get(), shineWidth);
    }
    const auto inner = D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.71f, r * 0.71f);
    brush_->SetColor(Rgba(22, 24, 28, a));
    d2d_->FillEllipse(inner, brush_.Get());
    brush_->SetColor(Rgba(111, 119, 130, a * 210 / 255.0f));
    d2d_->DrawEllipse(inner, brush_.Get(), rimWidth);
    brush_->SetColor(Rgba(5, 6, 8, a));
    for (int i = 0; i < 6; ++i) {
        const float angle = i * DirectX::XM_2PI / 6.0f;
        const D2D1_POINT_2F slot[] = {point(0.32f, angle - 0.13f), point(0.54f, angle - 0.10f),
            point(0.54f, angle + 0.10f), point(0.32f, angle + 0.13f)};
        if (const auto shape = Polygon(d2dFactory_.Get(), slot, 4)) d2d_->FillGeometry(shape.Get(), brush_.Get());
    }
    if (mask && layer) d2d_->PopLayer();
}

void D3D11PrototypeRenderer::DrawToolbarIcon(int index, const D2D1_RECT_F& box, const D2D1_COLOR_F& color) {
    // Icons are drawn in a 24x24 design grid and scaled to the button.
    const float s = (box.right - box.left) / 24.0f;
    d2d_->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(box.left, box.top));
    static constexpr float w = 1.7f;
    auto tint = [&](float alpha) { auto c = color; c.a *= alpha; brush_->SetColor(c); };
    auto line = [&](float x1, float y1, float x2, float y2, float width = w) {
        d2d_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush_.Get(), width);
    };
    auto frame = [&](float l, float t, float r, float b, float radius = 1.5f) {
        d2d_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, t, r, b), radius, radius), brush_.Get(), w);
    };
    auto fill = [&](float l, float t, float r, float b) { d2d_->FillRectangle(D2D1::RectF(l, t, r, b), brush_.Get()); };
    auto ring = [&](float x, float y, float radius, float width = w) {
        d2d_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius, radius), brush_.Get(), width);
    };
    auto shape = [&](std::initializer_list<D2D1_POINT_2F> pts, bool closed, bool filled) {
        if (const auto g = Polygon(d2dFactory_.Get(), pts.begin(), pts.size(), closed)) {
            if (filled) d2d_->FillGeometry(g.Get(), brush_.Get());
            else d2d_->DrawGeometry(g.Get(), brush_.Get(), w);
        }
    };
    using D2D1::Point2F;
    tint(1.0f);
    switch (index) {
    case 0: // Front: case with its cover
        frame(4, 4, 20, 20); tint(0.4f); fill(7, 7, 17, 17); break;
    case 1: // Back: spines + barcode
        frame(4, 4, 20, 20); line(7, 4.5f, 7, 19.5f, 1.2f); line(17, 4.5f, 17, 19.5f, 1.2f);
        line(10, 13, 10, 17, 1.0f); line(11.6f, 13, 11.6f, 17, 1.4f); line(13.4f, 13, 13.4f, 17, 1.0f); break;
    case 2: // Side: the thin spine
        frame(9.5f, 3, 14.5f, 21, 1.2f); tint(0.4f); fill(11, 6, 13, 15); break;
    case 3: // Open: lid swinging open
        frame(10, 5, 21, 19); shape({Point2F(10, 5), Point2F(3, 7.5f), Point2F(3, 21.5f), Point2F(10, 19)}, true, false); break;
    case 4: // Inside: open booklet
        frame(3, 5, 11.4f, 19, 1.0f); frame(12.6f, 5, 21, 19, 1.0f);
        line(14.6f, 9, 19, 9, 1.2f); line(14.6f, 12, 19, 12, 1.2f); line(14.6f, 15, 17.5f, 15, 1.2f); break;
    case 5: // CD
        ring(12, 12, 8.5f); ring(12, 12, 2.4f); tint(0.55f);
        shape({Point2F(12 + 5.6f * std::cos(3.6f), 12 + 5.6f * std::sin(3.6f)),
               Point2F(12 + 5.6f * std::cos(4.0f), 12 + 5.6f * std::sin(4.0f)),
               Point2F(12 + 5.6f * std::cos(4.4f), 12 + 5.6f * std::sin(4.4f))}, false, false); break;
    case 6: // Artwork: a picture
        frame(3, 5, 21, 19); shape({Point2F(5, 17), Point2F(10, 11), Point2F(13, 14.5f), Point2F(15.5f, 12), Point2F(19, 17)}, false, false);
        d2d_->FillEllipse(D2D1::Ellipse(Point2F(16, 8.8f), 1.6f, 1.6f), brush_.Get()); break;
    case 7: // Search: magnifier
        ring(10.5f, 10.5f, 6); line(15, 15, 20.5f, 20.5f, 2.4f); break;
    case 8: // Settings: gear
        ring(12, 12, 5.4f); ring(12, 12, 2.0f);
        for (int k = 0; k < 8; ++k) {
            const float t = k * DirectX::XM_PI / 4.0f;
            line(12 + 6.0f * std::cos(t), 12 + 6.0f * std::sin(t), 12 + 8.8f * std::cos(t), 12 + 8.8f * std::sin(t), 2.6f);
        }
        break;
    case Downloading:
        line(12, 2.5f, 12, 13);
        shape({Point2F(8, 9), Point2F(12, 13), Point2F(16, 9)}, false, false);
        frame(4, 15.5f, 20, 21);
        break;
    case Saving:
        shape({Point2F(4, 4), Point2F(17, 4), Point2F(20, 7), Point2F(20, 20), Point2F(4, 20)}, true, false);
        frame(8, 4, 16, 9, 0);
        frame(7.5f, 13, 16.5f, 20, 0.8f);
        break;
    case Notice:
    case Warning:
        ring(12, 12, 8.5f);
        line(12, index == Warning ? 7 : 11.5f, 12, index == Warning ? 13 : 16.5f);
        d2d_->FillEllipse(D2D1::Ellipse(Point2F(12, index == Warning ? 16.5f : 8), 1, 1), brush_.Get());
        break;
    }
    d2d_->SetTransform(D2D1::Matrix3x2F::Identity());
}

void D3D11PrototypeRenderer::DrawControls(int width, int height, ViewAction activeAction, bool active,
    bool canInspectInside, const std::wstring& artworkStatus) {
    const auto now = std::chrono::steady_clock::now();
    const float dt = overlayTick_.time_since_epoch().count() ?
        std::clamp(std::chrono::duration<float>(now - overlayTick_).count(), 0.0f, 0.1f) : 0.0f;
    overlayTick_ = now;
    const auto buttons = ViewButtons(width, height);
    const float pillL = float(buttons.front().x - 8), pillR = float(buttons.back().x + buttons.back().w + 8);
    const float pillT = float(buttons.front().y - 6), pillB = float(buttons.front().y + buttons.front().h + 6);

    int hovered = -1;
    for (size_t i = 0; i < buttons.size(); ++i)
        if (pointer_.x >= 0 && buttons[i].Contains(pointer_.x, pointer_.y)) hovered = int(i);
    // Toolbar auto-hides: visible while the mouse moves, sits near it, or a fixed view is active.
    const bool moving = pointer_.x >= 0 && now - pointerMoved_ < std::chrono::milliseconds(2500);
    const bool nearBar = pointer_.x >= 0 && pointer_.y >= pillT - 40;
    const float target = (moving || nearBar || active) ? 1.0f : 0.0f;
    toolbarAlpha_ += (target - toolbarAlpha_) * std::min(1.0f, dt * (target > toolbarAlpha_ ? 10.0f : 4.0f));

    auto textPill = [&](const std::wstring& text, float centerX, float top, float alpha, bool wrap) {
        if (text.empty() || !hintFormat_) return 0.0f;
        ComPtr<IDWriteTextLayout> layout;
        const float maxW = std::min(float(width) - 32.0f, 640.0f);
        if (FAILED(dwrite_->CreateTextLayout(text.c_str(), UINT32(text.size()), hintFormat_.Get(), maxW, 200.0f, &layout))) return 0.0f;
        layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TEXT_METRICS m{};
        layout->GetMetrics(&m);
        const float w = std::min(maxW, m.width) + 28.0f, h = m.height + 12.0f;
        const auto box = D2D1::RoundedRect(D2D1::RectF(centerX - w / 2, top, centerX + w / 2, top + h), h / 2, h / 2);
        brush_->SetColor(Rgba(14, 18, 24, 0.88f * alpha));
        d2d_->FillRoundedRectangle(box, brush_.Get());
        brush_->SetColor(Rgba(255, 255, 255, 0.08f * alpha));
        d2d_->DrawRoundedRectangle(box, brush_.Get(), 1.0f);
        brush_->SetColor(Rgba(226, 232, 238, alpha));
        layout->SetMaxWidth(w);
        layout->SetMaxHeight(h);
        d2d_->DrawTextLayout(D2D1::Point2F(box.rect.left, top), layout.Get(), brush_.Get());
        return h;
    };

    if (toolbarAlpha_ > 0.01f) {
        const float a = toolbarAlpha_;
        const auto pill = D2D1::RoundedRect(D2D1::RectF(pillL, pillT, pillR, pillB), 14, 14);
        brush_->SetColor(Rgba(14, 17, 22, 0.80f * a));
        d2d_->FillRoundedRectangle(pill, brush_.Get());
        brush_->SetColor(Rgba(255, 255, 255, 0.07f * a));
        d2d_->DrawRoundedRectangle(pill, brush_.Get(), 1.0f);
        brush_->SetColor(Rgba(255, 255, 255, 0.12f * a));
        for (int split : {6, 8}) {
            const float x = (buttons[split - 1].x + buttons[split - 1].w + buttons[split].x) * 0.5f;
            d2d_->DrawLine(D2D1::Point2F(x, pillT + 12), D2D1::Point2F(x, pillB - 12), brush_.Get(), 1.0f);
        }
        for (size_t i = 0; i < buttons.size(); ++i) {
            const auto& b = buttons[i];
            const bool enabled = b.action != ViewAction::Inside || canInspectInside;
            const bool selected = active && b.action == activeAction;
            const auto cell = D2D1::RoundedRect(D2D1::RectF(float(b.x), float(b.y), float(b.x + b.w), float(b.y + b.h)), 9, 9);
            if (selected) { brush_->SetColor(Rgba(58, 132, 204, 0.92f * a)); d2d_->FillRoundedRectangle(cell, brush_.Get()); }
            else if (int(i) == hovered && enabled) { brush_->SetColor(Rgba(255, 255, 255, 0.10f * a)); d2d_->FillRoundedRectangle(cell, brush_.Get()); }
            const auto color = !enabled ? Rgba(120, 126, 134, 0.5f * a) : selected ? Rgba(255, 255, 255, a) : Rgba(222, 228, 235, a);
            const bool label = b.w + 4 >= ToolbarLabelMinWidth;
            const float icon = label ? b.w * 0.42f : b.w * 0.56f;
            const float iconTop = label ? b.y + b.h * 0.14f : b.y + (b.h - icon) * 0.5f;
            const float iconLeft = b.x + (b.w - icon) * 0.5f;
            DrawToolbarIcon(int(i), D2D1::RectF(iconLeft, iconTop, iconLeft + icon, iconTop + icon), color);
            if (label && labelFormat_) {
                brush_->SetColor(color);
                const auto* caption = Tr(kLabels[i]);
                d2d_->DrawText(caption, UINT32(wcslen(caption)), labelFormat_.Get(),
                    D2D1::RectF(float(b.x), b.y + b.h * 0.64f, float(b.x + b.w), float(b.y + b.h - 2)), brush_.Get());
            }
        }
        // One line of context above the bar: what the hovered button does, or why the turn paused.
        std::wstring hint;
        if (hovered >= 0) {
            hint = Tr(kHints[hovered]);
            if (buttons[hovered].action == ViewAction::Inside && !canInspectInside) hint = Tr(L"Abre la caja primero para ver el interior");
        } else if (active) {
            hint = Tr(L"Vista fija · vuelve a girar sola en unos segundos");
        }
        textPill(hint, (pillL + pillR) * 0.5f, pillT - 40, a, false);
    }

    const bool showBadge = !artworkStatus.empty();
    if (showBadge) {
        const std::wstring_view status = artworkStatus;
        if (status.starts_with(Tr(L"Descargando "))) artworkBadgeIcon_ = Downloading;
        else if (status.starts_with(Tr(L"Guardando ")) || status.starts_with(Tr(L"Guardado ")) ||
                 status.starts_with(Tr(L"Arte descargado — ")) || status.starts_with(Tr(L"Imágenes nuevas: ")) ||
                 status.starts_with(Tr(L"Guardando el arte elegido..."))) artworkBadgeIcon_ = Saving;
        else if (status.starts_with(Tr(L"Buscando opciones para ")) || status.starts_with(Tr(L"Buscando arte del álbum...")) ||
                 status.starts_with(Tr(L"Buscando en MusicBrainz...")) || status.starts_with(Tr(L"Buscando álbum en MusicBrainz...")) ||
                 status.starts_with(Tr(L"Buscando arte en Coveralia...")) || status.starts_with(Tr(L"Buscando solo las piezas faltantes con los filtros actuales...")) ||
                 status.starts_with(L"MusicBrainz:") || status.starts_with(L"MusicBrainz :") ||
                 status.starts_with(L"Cover Art Archive")) artworkBadgeIcon_ = Searching;
        else if (status.starts_with(Tr(L"No se encontraron opciones válidas en ")) ||
                 status.starts_with(Tr(L"No se encontró arte adicional")) ||
                 status.starts_with(Tr(L"Faltan imágenes interiores válidas; elige entre las ediciones disponibles")) ||
                 status.starts_with(Tr(L"MusicBrainz no respondió"))) artworkBadgeIcon_ = Warning;
        else artworkBadgeIcon_ = Notice;
    }
    artworkBadgeAlpha_ = std::clamp(artworkBadgeAlpha_ + dt * (showBadge ? 6.0f : -4.0f), 0.0f, 1.0f);
    if (artworkBadgeAlpha_ > 0.0f) {
        const float x = float(width) - 48.0f, y = float(height) - 48.0f;
        const auto badge = D2D1::RoundedRect(D2D1::RectF(x, y, x + 36, y + 36), 9, 9);
        brush_->SetColor(Rgba(14, 18, 24, 0.90f * artworkBadgeAlpha_));
        d2d_->FillRoundedRectangle(badge, brush_.Get());
        brush_->SetColor(Rgba(255, 255, 255, 0.12f * artworkBadgeAlpha_));
        d2d_->DrawRoundedRectangle(badge, brush_.Get(), 1.0f);
        DrawToolbarIcon(artworkBadgeIcon_, D2D1::RectF(x + 7, y + 7, x + 29, y + 29),
            Rgba(226, 232, 238, artworkBadgeAlpha_));
    }
}

} // namespace miau
