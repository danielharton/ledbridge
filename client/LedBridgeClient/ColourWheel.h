#pragma once
#include "Text.h"
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/wx.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

/// Hue around the circle, saturation from the center. Brightness has its own slider.
class ColourWheel : public wxControl {
    double hue = 0, saturation = 0;
    wxBitmap wheel;
    std::function<void(wxColour)> picked;

    static wxColour colour(double h, double s) {
        auto rgb = wxImage::HSVtoRGB(wxImage::HSVValue(h, s, 1));
        return wxColour(rgb.red, rgb.green, rgb.blue);
    }
    double radius() const {
        auto size = GetClientSize();
        return std::max(1, std::min(size.x, size.y) / 2 - FromDIP(12));
    }
    void render() {
        auto size = GetClientSize();
        if (size.x < 1 || size.y < 1)
            return;
        wxImage image(size);
        image.InitAlpha();
        double cx = size.x / 2.0, cy = size.y / 2.0, r = radius();
        for (int y = 0; y < size.y; y++)
            for (int x = 0; x < size.x; x++) {
                double dx = x + 0.5 - cx, dy = y + 0.5 - cy, d = std::hypot(dx, dy);
                double h = std::atan2(dy, dx) / (2 * M_PI);
                auto c = colour(h < 0 ? h + 1 : h, std::min(1.0, d / r));
                image.SetRGB(x, y, c.Red(), c.Green(), c.Blue());
                image.SetAlpha(x, y, (unsigned char)(255 * std::clamp(r - d + 0.5, 0.0, 1.0)));
            }
        wheel = wxBitmap(IsEnabled() ? image : image.ConvertToDisabled(200));
    }
    void paint() {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetBackgroundColour()));
        dc.Clear();
        if (!wheel.IsOk() || wheel.GetSize() != GetClientSize())
            render();
        if (!wheel.IsOk())
            return;
        dc.DrawBitmap(wheel, 0, 0, true);
        if (!IsEnabled())
            return;
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
        double x = GetClientSize().x / 2.0 + std::cos(hue * 2 * M_PI) * saturation * radius();
        double y = GetClientSize().y / 2.0 + std::sin(hue * 2 * M_PI) * saturation * radius();
        double k = FromDIP(9);
        gc->SetBrush(wxBrush(colour(hue, saturation)));
        gc->SetPen(wxPen(wxColour(0, 0, 0, 110), FromDIP(4)));
        gc->DrawEllipse(x - k, y - k, 2 * k, 2 * k);
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        gc->SetPen(wxPen(*wxWHITE, FromDIP(2)));
        gc->DrawEllipse(x - k, y - k, 2 * k, 2 * k);
    }
    void pick(const wxPoint &p) {
        double dx = p.x - GetClientSize().x / 2.0, dy = p.y - GetClientSize().y / 2.0;
        double h = std::atan2(dy, dx) / (2 * M_PI);
        hue = h < 0 ? h + 1 : h;
        saturation = std::min(1.0, std::hypot(dx, dy) / radius());
        Refresh();
        if (picked)
            picked(colour(hue, saturation));
    }

  public:
    ColourWheel(wxWindow *parent, std::function<void(wxColour)> callback)
        : wxControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE),
          picked(std::move(callback)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(FromDIP(wxSize(260, 260)));
        SetName(wxString::FromUTF8(tr("Color wheel")));
        Bind(wxEVT_PAINT, [this](wxPaintEvent &) { paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent &e) {
            Refresh();
            e.Skip();
        });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent &e) {
            CaptureMouse();
            pick(e.GetPosition());
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent &e) {
            if (HasCapture())
                pick(e.GetPosition());
        });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent &) {
            if (HasCapture())
                ReleaseMouse();
        });
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [](wxMouseCaptureLostEvent &) {});
    }
    bool dragging() const { return HasCapture(); }
    void set(const wxColour &c) {
        auto hsv = wxImage::RGBtoHSV(wxImage::RGBValue(c.Red(), c.Green(), c.Blue()));
        if (hsv.hue == hue && hsv.saturation == saturation)
            return;
        hue = hsv.hue;
        saturation = hsv.saturation;
        Refresh();
    }
    bool Enable(bool enable = true) override {
        bool changed = wxControl::Enable(enable);
        if (changed) {
            wheel = wxNullBitmap;
            Refresh();
        }
        return changed;
    }
};
