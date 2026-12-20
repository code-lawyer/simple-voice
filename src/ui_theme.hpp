#pragma once
#include "place.hpp"
#include "settings.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

inline int UiPx(int dip, UINT dpi) { return MulDiv(dip, static_cast<int>(dpi), 96); }
inline float UiPxF(float dip, UINT dpi) { return dip * static_cast<float>(dpi) / 96.0f; }

inline UINT UiDpi(HWND hwnd) {
  using Fn = UINT(WINAPI*)(HWND);
  static auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
  const UINT dpi = fn != nullptr ? fn(hwnd) : 96;
  return dpi != 0 ? dpi : 96;
}

class UiDpiScope {
 public:
  UiDpiScope() {
    fn_ = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
    if (fn_ != nullptr) old_ = fn_(reinterpret_cast<HANDLE>(-4));
  }
  ~UiDpiScope() { if (fn_ != nullptr && old_ != nullptr) fn_(old_); }
 private:
  using Fn = HANDLE(WINAPI*)(HANDLE);
  Fn fn_ = nullptr;
  HANDLE old_ = nullptr;
};

inline HFONT UiFont(int dip, UINT dpi, bool bold = false) {
  // Microsoft YaHei UI has a real Bold face. A 600 request can embolden Regular in GDI.
  return CreateFontW(-UiPx(dip, dpi), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
      FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
      CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
}

inline Rect UiWorkArea(Rect rect) {
  RECT bounds{rect.x, rect.y, rect.x + rect.w, rect.y + rect.h};
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &info)) {
    return {info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top};
  }
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &bounds, 0);
  return {bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top};
}

struct UiColors {
  COLORREF background = RGB(32,32,32);
  COLORREF text = RGB(245,245,245);
  COLORREF secondary = RGB(196,207,221);
  COLORREF selected = RGB(47,79,129);
  COLORREF selected_text = RGB(255,255,255);
  COLORREF hover = RGB(56,56,56);
  COLORREF border = RGB(82,82,82);
  COLORREF accent = RGB(22,104,121);
  COLORREF rule = RGB(205,215,222);
  COLORREF icon_background = RGB(212,226,232);
  int radius = 10;
  bool outlined = true;
  bool high_contrast = false;
};

inline UINT UiSkinChangedMessage() {
  static const UINT message=RegisterWindowMessageW(L"VoiceIme.AppearanceChanged");
  return message;
}

inline HMENU UiSkinMenu(UiSkin current, UINT first_command) {
  HMENU menu=CreatePopupMenu();
  if (!menu) return nullptr;
  for (auto skin : {UiSkin::Titanium,UiSkin::Daylight,UiSkin::DeepSpace})
    AppendMenuW(menu,MF_STRING,first_command+static_cast<UINT>(skin),SkinLabel(skin));
  CheckMenuRadioItem(menu,first_command,first_command+2,first_command+static_cast<UINT>(current),MF_BYCOMMAND);
  return menu;
}

inline UiSkin UiCurrentSkin() {
#ifdef VOICEIME_UI_TESTING
  // Fixture selection never reads or writes the user's appearance preference.
  wchar_t fixture[32]{};
  GetEnvironmentVariableW(L"VOICEIME_TEST_SKIN",fixture,32);
  if (lstrcmpW(fixture,L"daylight")==0) return UiSkin::Daylight;
  if (lstrcmpW(fixture,L"deep-space")==0) return UiSkin::DeepSpace;
  GetEnvironmentVariableW(L"VOICEIME_TEST_THEME",fixture,32);
  if (lstrcmpW(fixture,L"light")==0) return UiSkin::Daylight;
  if (lstrcmpW(fixture,L"dark")==0) return UiSkin::DeepSpace;
  return UiSkin::Titanium;
#else
  wchar_t directory[32768]{};
#ifdef VOICEIME_TESTING
  const auto count=GetEnvironmentVariableW(L"VOICEIME_TEST_DATA",directory,32768);
  return count && count<32768 ? LoadSkin(std::wstring(directory,count)+L"\\appearance.json") : UiSkin::Titanium;
#else
  const auto count=GetEnvironmentVariableW(L"LOCALAPPDATA",directory,32768);
  return count && count<32768 ? LoadSkin(std::wstring(directory,count)+L"\\VoiceIme\\appearance.json") : UiSkin::Titanium;
#endif
#endif
}

inline UiColors UiPalette(UiSkin skin = UiSkin::Titanium) {
  UiColors colors;
  if (skin==UiSkin::Daylight) {
    colors.background=RGB(255,255,255); colors.text=RGB(32,46,60);
    colors.secondary=RGB(92,106,120); colors.selected=RGB(229,237,254);
    colors.selected_text=RGB(35,78,155); colors.hover=RGB(237,242,254);
    colors.border=RGB(213,223,233); colors.rule=RGB(224,230,237);
    colors.accent=RGB(42,98,206); colors.icon_background=RGB(237,242,254);
    colors.radius=12; colors.outlined=true;
  } else if (skin==UiSkin::DeepSpace) {
    colors.background=RGB(16,27,35); colors.text=RGB(237,244,247);
    colors.secondary=RGB(155,175,185); colors.selected=RGB(38,61,73);
    colors.selected_text=RGB(196,238,243); colors.hover=RGB(32,49,60);
    colors.border=RGB(58,79,91); colors.rule=RGB(41,60,71);
    colors.accent=RGB(146,208,219); colors.icon_background=colors.selected;
    colors.radius=12; colors.outlined=true;
  } else {
    colors.background=RGB(240,243,245); colors.text=RGB(34,51,61);
    colors.secondary=RGB(83,105,118); colors.selected=RGB(212,226,232);
    colors.selected_text=RGB(22,78,96); colors.hover=RGB(227,234,239);
    colors.border=RGB(184,198,207); colors.rule=RGB(205,215,222);
    colors.accent=RGB(22,104,121); colors.icon_background=RGB(212,226,232);
    colors.radius=10; colors.outlined=true;
  }
  HIGHCONTRASTW contrast{};
  contrast.cbSize = sizeof(contrast);
  bool high_contrast=SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
      (contrast.dwFlags & HCF_HIGHCONTRASTON);
#ifdef VOICEIME_UI_TESTING
  wchar_t contrast_fixture[4]{};
  GetEnvironmentVariableW(L"VOICEIME_TEST_HIGH_CONTRAST",contrast_fixture,4);
  high_contrast=high_contrast || lstrcmpW(contrast_fixture,L"1")==0;
#endif
  if (high_contrast) {
    colors.high_contrast=true;
    colors.background = GetSysColor(COLOR_WINDOW);
    colors.text = colors.secondary = GetSysColor(COLOR_WINDOWTEXT);
    colors.selected = colors.hover = GetSysColor(COLOR_HIGHLIGHT);
    colors.selected_text = GetSysColor(COLOR_HIGHLIGHTTEXT);
    colors.border = GetSysColor(COLOR_WINDOWTEXT);
    colors.rule = colors.accent = colors.secondary;
    colors.icon_background = colors.background;
    colors.outlined = true;
  }
  return colors;
}

inline void UiFill(HDC dc, const RECT& rect, COLORREF color) {
  HBRUSH brush = CreateSolidBrush(color);
  FillRect(dc, &rect, brush);
  DeleteObject(brush);
}

// Pure-C++ sub-pixel signed-distance-field anti-aliased renderer over a 32-bit
// top-down BGRX DIB. Requires zero external DLLs (safe inside injected TSF DLLs)
// while delivering crisp vector icons, circles, and smooth rounded pills.
class UiCanvas {
 public:
  UiCanvas(std::uint32_t* bits, int width, int height)
      : bits_(bits), width_(width), height_(height) {}
  bool valid() const { return bits_ != nullptr && width_ > 0 && height_ > 0; }

  void Blend(int x, int y, COLORREF color, float alpha) {
    if (!valid() || x < 0 || y < 0 || x >= width_ || y >= height_ || alpha <= 0.002f) return;
    const std::uint32_t sr = GetRValue(color), sg = GetGValue(color), sb = GetBValue(color);
    std::uint32_t& dst = bits_[y * width_ + x];
    if (alpha >= 0.998f) {
      dst = (sr << 16) | (sg << 8) | sb;
      return;
    }
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    const float inv = 1.0f - a;
    const std::uint32_t dr = (dst >> 16) & 0xFFu;
    const std::uint32_t dg = (dst >> 8) & 0xFFu;
    const std::uint32_t db = dst & 0xFFu;
    const auto r = static_cast<std::uint32_t>(sr * a + dr * inv + 0.5f);
    const auto g = static_cast<std::uint32_t>(sg * a + dg * inv + 0.5f);
    const auto b = static_cast<std::uint32_t>(sb * a + db * inv + 0.5f);
    dst = (r << 16) | (g << 8) | b;
  }

  static float SdRoundBox(float px, float py, float cx, float cy, float hx, float hy, float r) {
    const float qx = std::fabs(px - cx) - (hx - r);
    const float qy = std::fabs(py - cy) - (hy - r);
    const float ox = std::max(qx, 0.0f);
    const float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
  }

  void FillRoundRect(float x0, float y0, float x1, float y1, float radius,
                     COLORREF fill, bool stroked = false, COLORREF stroke = 0, float stroke_w = 1.0f) {
    if (!valid() || x1 <= x0 || y1 <= y0) return;
    const float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1);
    const float hx = 0.5f * (x1 - x0), hy = 0.5f * (y1 - y0);
    const float r = std::clamp(radius, 0.0f, std::min(hx, hy));
    const int ix0 = std::max(0, static_cast<int>(std::floor(x0 - 1.0f)));
    const int iy0 = std::max(0, static_cast<int>(std::floor(y0 - 1.0f)));
    const int ix1 = std::min(width_ - 1, static_cast<int>(std::ceil(x1 + 1.0f)));
    const int iy1 = std::min(height_ - 1, static_cast<int>(std::ceil(y1 + 1.0f)));
    const float inset = (stroked ? stroke_w : 0.0f) + 1.5f;
    const int safe_x0 = static_cast<int>(std::ceil(x0 + std::max(r, inset)));
    const int safe_x1 = static_cast<int>(std::floor(x1 - std::max(r, inset)));
    const int safe_y0 = static_cast<int>(std::ceil(y0 + inset));
    const int safe_y1 = static_cast<int>(std::floor(y1 - inset));
    const bool has_fast_span = safe_x0 < safe_x1 && safe_y0 <= safe_y1;
    const std::uint32_t packed_fill = (static_cast<std::uint32_t>(GetRValue(fill)) << 16) |
                                      (static_cast<std::uint32_t>(GetGValue(fill)) << 8) |
                                      static_cast<std::uint32_t>(GetBValue(fill));
    auto shade_pixel = [&](int x, int y, float py) {
      const float px = x + 0.5f;
      const float d = SdRoundBox(px, py, cx, cy, hx, hy, r);
      const float outer_a = std::clamp(0.5f - d, 0.0f, 1.0f);
      if (outer_a <= 0.002f) return;
      if (!stroked) {
        Blend(x, y, fill, outer_a);
      } else {
        const float inner_d = d + stroke_w;
        const float inner_a = std::clamp(0.5f - inner_d, 0.0f, 1.0f);
        if (inner_a >= 0.998f) {
          bits_[y * width_ + x] = packed_fill;
        } else {
          if (inner_a > 0.002f) Blend(x, y, fill, inner_a);
          const float border_a = std::clamp(outer_a - inner_a, 0.0f, 1.0f);
          if (border_a > 0.002f) Blend(x, y, stroke, border_a);
        }
      }
    };
    for (int y = iy0; y <= iy1; ++y) {
      const float py = y + 0.5f;
      if (has_fast_span && y >= safe_y0 && y <= safe_y1) {
        const int left_end = std::min(ix1, safe_x0 - 1);
        for (int x = ix0; x <= left_end; ++x) shade_pixel(x, y, py);
        const int fill_start = std::max(ix0, safe_x0);
        const int fill_end = std::min(ix1, safe_x1);
        if (fill_start <= fill_end) {
          std::fill_n(bits_ + y * width_ + fill_start, fill_end - fill_start + 1, packed_fill);
        }
        const int right_start = std::max(ix0, safe_x1 + 1);
        for (int x = right_start; x <= ix1; ++x) shade_pixel(x, y, py);
      } else {
        for (int x = ix0; x <= ix1; ++x) shade_pixel(x, y, py);
      }
    }
  }

  void StrokeRoundRect(float x0, float y0, float x1, float y1, float radius,
                       float stroke_w, COLORREF color) {
    if (!valid() || x1 <= x0 || y1 <= y0) return;
    const float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1);
    const float hx = 0.5f * (x1 - x0), hy = 0.5f * (y1 - y0);
    const float r = std::clamp(radius, 0.0f, std::min(hx, hy));
    const float half_w = 0.5f * stroke_w;
    const int pad = static_cast<int>(std::ceil(half_w + 1.5f));
    const int ix0 = std::max(0, static_cast<int>(std::floor(x0)) - pad);
    const int iy0 = std::max(0, static_cast<int>(std::floor(y0)) - pad);
    const int ix1 = std::min(width_ - 1, static_cast<int>(std::ceil(x1)) + pad);
    const int iy1 = std::min(height_ - 1, static_cast<int>(std::ceil(y1)) + pad);
    // Skip the hollow interior where SDF distance is far below -half_w - 0.5.
    const float band = std::max(r, half_w) + half_w + 2.0f;
    const int hole_x0 = static_cast<int>(std::ceil(x0 + band));
    const int hole_x1 = static_cast<int>(std::floor(x1 - band));
    const int hole_y0 = static_cast<int>(std::ceil(y0 + band));
    const int hole_y1 = static_cast<int>(std::floor(y1 - band));
    const bool has_hole = hole_x0 < hole_x1 && hole_y0 < hole_y1;
    auto shade_edge = [&](int x, int y, float py) {
      const float px = x + 0.5f;
      const float d = std::fabs(SdRoundBox(px, py, cx, cy, hx, hy, r)) - half_w;
      const float a = std::clamp(0.5f - d, 0.0f, 1.0f);
      if (a > 0.002f) Blend(x, y, color, a);
    };
    for (int y = iy0; y <= iy1; ++y) {
      const float py = y + 0.5f;
      if (has_hole && y >= hole_y0 && y <= hole_y1) {
        const int left_end = std::min(ix1, hole_x0 - 1);
        for (int x = ix0; x <= left_end; ++x) shade_edge(x, y, py);
        const int right_start = std::max(ix0, hole_x1 + 1);
        for (int x = right_start; x <= ix1; ++x) shade_edge(x, y, py);
      } else {
        for (int x = ix0; x <= ix1; ++x) shade_edge(x, y, py);
      }
    }
  }

  void FillCircle(float cx, float cy, float radius, COLORREF color) {
    if (!valid() || radius <= 0.0f) return;
    const int ix0 = std::max(0, static_cast<int>(std::floor(cx - radius - 1.5f)));
    const int iy0 = std::max(0, static_cast<int>(std::floor(cy - radius - 1.5f)));
    const int ix1 = std::min(width_ - 1, static_cast<int>(std::ceil(cx + radius + 1.5f)));
    const int iy1 = std::min(height_ - 1, static_cast<int>(std::ceil(cy + radius + 1.5f)));
    for (int y = iy0; y <= iy1; ++y) {
      const float dy = (y + 0.5f) - cy;
      for (int x = ix0; x <= ix1; ++x) {
        const float dx = (x + 0.5f) - cx;
        const float d = std::sqrt(dx * dx + dy * dy) - radius;
        const float a = std::clamp(0.5f - d, 0.0f, 1.0f);
        if (a > 0.002f) Blend(x, y, color, a);
      }
    }
  }

  void DrawLine(float x0, float y0, float x1, float y1, float thickness, COLORREF color) {
    if (!valid() || thickness <= 0.0f) return;
    const float half_w = 0.5f * thickness;
    const float dx = x1 - x0, dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    const int pad = static_cast<int>(std::ceil(half_w + 1.5f));
    const int ix0 = std::max(0, static_cast<int>(std::floor(std::min(x0, x1))) - pad);
    const int iy0 = std::max(0, static_cast<int>(std::floor(std::min(y0, y1))) - pad);
    const int ix1 = std::min(width_ - 1, static_cast<int>(std::ceil(std::max(x0, x1))) + pad);
    const int iy1 = std::min(height_ - 1, static_cast<int>(std::ceil(std::max(y0, y1))) + pad);
    for (int y = iy0; y <= iy1; ++y) {
      const float py = y + 0.5f;
      for (int x = ix0; x <= ix1; ++x) {
        const float px = x + 0.5f;
        const float t = len2 > 1e-6f ? std::clamp(((px - x0) * dx + (py - y0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
        const float ex = px - (x0 + t * dx), ey = py - (y0 + t * dy);
        const float d = std::sqrt(ex * ex + ey * ey) - half_w;
        const float a = std::clamp(0.5f - d, 0.0f, 1.0f);
        if (a > 0.002f) Blend(x, y, color, a);
      }
    }
  }

  // Draws a bottom semicircle arc (angle 0..PI, downward U-shape) with rounded caps.
  void DrawLowerArc(float cx, float cy, float radius, float thickness, COLORREF color) {
    if (!valid() || radius <= 0.0f || thickness <= 0.0f) return;
    const float half_w = 0.5f * thickness;
    const int pad = static_cast<int>(std::ceil(half_w + 1.5f));
    const int ix0 = std::max(0, static_cast<int>(std::floor(cx - radius)) - pad);
    const int iy0 = std::max(0, static_cast<int>(std::floor(cy)) - pad);
    const int ix1 = std::min(width_ - 1, static_cast<int>(std::ceil(cx + radius)) + pad);
    const int iy1 = std::min(height_ - 1, static_cast<int>(std::ceil(cy + radius)) + pad);
    for (int y = iy0; y <= iy1; ++y) {
      const float dy = (y + 0.5f) - cy;
      for (int x = ix0; x <= ix1; ++x) {
        const float dx = (x + 0.5f) - cx;
        float d = 0.0f;
        if (dy >= 0.0f) {
          d = std::fabs(std::sqrt(dx * dx + dy * dy) - radius) - half_w;
        } else {
          const float ex = std::fabs(dx) - radius;
          d = std::sqrt(ex * ex + dy * dy) - half_w;
        }
        const float a = std::clamp(0.5f - d, 0.0f, 1.0f);
        if (a > 0.002f) Blend(x, y, color, a);
      }
    }
  }

 private:
  std::uint32_t* bits_ = nullptr;
  int width_ = 0;
  int height_ = 0;
};

// Reusable 32-bit DIB offscreen buffer for anti-aliased owner-drawn controls.
class UiOffscreen {
 public:
  UiOffscreen(HDC target, int width, int height)
      : target_(target), width_(std::max(1, width)), height_(std::max(1, height)) {
    buffer_ = CreateCompatibleDC(target_);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width_;
    info.bmiHeader.biHeight = -height_;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    bitmap_ = CreateDIBSection(target_, &info, DIB_RGB_COLORS, &raw, nullptr, 0);
    if (buffer_ && bitmap_ && raw) {
      bits_ = static_cast<std::uint32_t*>(raw);
      old_ = SelectObject(buffer_, bitmap_);
    }
  }
  ~UiOffscreen() {
    if (old_) SelectObject(buffer_, old_);
    if (bitmap_) DeleteObject(bitmap_);
    if (buffer_) DeleteDC(buffer_);
  }
  UiOffscreen(const UiOffscreen&) = delete;
  UiOffscreen& operator=(const UiOffscreen&) = delete;

  bool valid() const { return old_ != nullptr && bits_ != nullptr; }
  HDC dc() const { return old_ ? buffer_ : target_; }
  UiCanvas canvas() const { return UiCanvas(bits_, width_, height_); }
  void Commit(int dst_x, int dst_y) const {
    if (old_) BitBlt(target_, dst_x, dst_y, width_, height_, buffer_, 0, 0, SRCCOPY);
  }

 private:
  HDC target_ = nullptr;
  HDC buffer_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ old_ = nullptr;
  std::uint32_t* bits_ = nullptr;
  int width_ = 0;
  int height_ = 0;
};

// On Windows 11, request native hardware anti-aliased rounded corners & border.
// Falls back cleanly to GDI region clipping on Windows 10.
inline bool UiApplyDwmChrome(HWND hwnd, const UiColors& colors) {
  if (!hwnd) return false;
  using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  static DwmSetAttrFn fn = []() -> DwmSetAttrFn {
    HMODULE mod = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return mod ? reinterpret_cast<DwmSetAttrFn>(GetProcAddress(mod, "DwmSetWindowAttribute")) : nullptr;
  }();
  if (!fn) return false;
  constexpr DWORD kCornerPreference = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE
  constexpr DWORD kBorderColor = 34;       // DWMWA_BORDER_COLOR
  constexpr DWORD kRound = 2;              // DWMWCP_ROUND
  const HRESULT hr = fn(hwnd, kCornerPreference, &kRound, sizeof(kRound));
  if (FAILED(hr)) return false;
  const COLORREF border = colors.outlined ? colors.border : 0xFFFFFFFEu;
  fn(hwnd, kBorderColor, &border, sizeof(border));
  return true;
}

inline void UiSurface(HDC dc, const RECT& rect, const UiColors& colors, UINT dpi,
                      UiCanvas* canvas = nullptr, bool dwm_chrome = false) {
  UiFill(dc, rect, colors.background);
  if (!colors.outlined) return;
  if (dwm_chrome) {
    // DWM draws the hardware anti-aliased outer corner & border on Windows 11.
    // Still render a crisp 1px edge inside for captured offscreen screenshots.
    if (canvas && canvas->valid()) {
      GdiFlush();
      const float bw = std::max(1.0f, UiPxF(1.0f, dpi));
      canvas->StrokeRoundRect(static_cast<float>(rect.left) + bw * 0.5f,
                              static_cast<float>(rect.top) + bw * 0.5f,
                              static_cast<float>(rect.right) - bw * 0.5f,
                              static_cast<float>(rect.bottom) - bw * 0.5f,
                              UiPxF(8.0f, dpi), bw, colors.border);
    }
    return;
  }
  if (canvas && canvas->valid()) {
    GdiFlush();
    const float bw = std::max(1.0f, UiPxF(1.0f, dpi));
    canvas->StrokeRoundRect(static_cast<float>(rect.left) + bw * 0.5f,
                            static_cast<float>(rect.top) + bw * 0.5f,
                            static_cast<float>(rect.right) - bw * 0.5f,
                            static_cast<float>(rect.bottom) - bw * 0.5f,
                            UiPxF(static_cast<float>(colors.radius), dpi), bw, colors.border);
    return;
  }
  HPEN pen=CreatePen(PS_SOLID,std::max(1,UiPx(1,dpi)),colors.border);
  auto old_pen=SelectObject(dc,pen); auto old_brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
  RoundRect(dc,rect.left,rect.top,rect.right-1,rect.bottom-1,UiPx(colors.radius*2,dpi),UiPx(colors.radius*2,dpi));
  SelectObject(dc,old_brush); SelectObject(dc,old_pen); DeleteObject(pen);
}

// Persistent 32-bit DIB cache reused across frames so high-frequency live
// repaints never allocate/destroy GDI bitmaps on every audio tick.
class UiCachedDib {
 public:
  ~UiCachedDib() { Release(); }
  UiCachedDib() = default;
  UiCachedDib(const UiCachedDib&) = delete;
  UiCachedDib& operator=(const UiCachedDib&) = delete;

  bool Ensure(HDC reference, int width, int height, bool* reused = nullptr) {
    const int w = std::max(1, width), h = std::max(1, height);
    if (buffer_ && bitmap_ && bits_ && width_ == w && height_ == h) {
      if (reused) *reused = true;
      return true;
    }
    if (reused) *reused = false;
    Release();
    buffer_ = CreateCompatibleDC(reference);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    bitmap_ = CreateDIBSection(reference, &info, DIB_RGB_COLORS, &raw, nullptr, 0);
    if (buffer_ && bitmap_ && raw) {
      bits_ = static_cast<std::uint32_t*>(raw);
      old_ = SelectObject(buffer_, bitmap_);
      width_ = w;
      height_ = h;
      return true;
    }
    Release();
    return false;
  }

  void Release() {
    if (old_ && buffer_) SelectObject(buffer_, old_);
    if (bitmap_) DeleteObject(bitmap_);
    if (buffer_) DeleteDC(buffer_);
    buffer_ = nullptr;
    bitmap_ = nullptr;
    old_ = nullptr;
    bits_ = nullptr;
    width_ = height_ = 0;
  }

  bool valid() const { return buffer_ != nullptr && bits_ != nullptr; }
  HDC dc() const { return buffer_; }
  UiCanvas canvas() const { return UiCanvas(bits_, width_, height_); }
  void Blit(HDC target, const RECT& area) const {
    if (!buffer_) return;
    const int x = std::max(0L, area.left);
    const int y = std::max(0L, area.top);
    const int w = std::min(static_cast<long>(width_), area.right) - x;
    const int h = std::min(static_cast<long>(height_), area.bottom) - y;
    if (w > 0 && h > 0) BitBlt(target, x, y, w, h, buffer_, x, y, SRCCOPY);
  }

 private:
  HDC buffer_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ old_ = nullptr;
  std::uint32_t* bits_ = nullptr;
  int width_ = 0, height_ = 0;
};

// One complete offscreen 32-bit DIB frame prevents background-only flashes
// and enables smooth anti-aliased vector drawing with zero extra DLLs.
class UiPaintFrame {
 public:
  explicit UiPaintFrame(HWND hwnd, UiCachedDib* cache = nullptr) : hwnd_(hwnd), cache_(cache) {
    target_ = BeginPaint(hwnd_, &paint_);
    GetClientRect(hwnd_, &rect_);
    const int w = std::max(1L, rect_.right);
    const int h = std::max(1L, rect_.bottom);
    if (cache_ && cache_->Ensure(target_, w, h, &reused_)) return;
    cache_ = nullptr;
    reused_ = false;
    buffer_ = CreateCompatibleDC(target_);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* raw = nullptr;
    bitmap_ = CreateDIBSection(target_, &info, DIB_RGB_COLORS, &raw, nullptr, 0);
    if (buffer_ && bitmap_ && raw) {
      bits_ = static_cast<std::uint32_t*>(raw);
      old_ = SelectObject(buffer_, bitmap_);
    }
  }
  ~UiPaintFrame() {
    if (cache_ && cache_->valid()) {
      cache_->Blit(target_, paint_.rcPaint);
    } else if (old_) {
      BitBlt(target_, 0, 0, rect_.right, rect_.bottom, buffer_, 0, 0, SRCCOPY);
      SelectObject(buffer_, old_);
    }
    if (bitmap_) DeleteObject(bitmap_);
    if (buffer_) DeleteDC(buffer_);
    EndPaint(hwnd_, &paint_);
  }
  HDC dc() const { return cache_ ? cache_->dc() : (old_ ? buffer_ : target_); }
  RECT rect() const { return rect_; }
  RECT dirty() const { return paint_.rcPaint; }
  bool reused() const { return cache_ != nullptr && reused_; }
  UiCanvas canvas() const {
    return cache_ ? cache_->canvas() : UiCanvas(bits_, std::max(1L, rect_.right), std::max(1L, rect_.bottom));
  }
 private:
  HWND hwnd_; PAINTSTRUCT paint_{}; RECT rect_{};
  UiCachedDib* cache_ = nullptr;
  bool reused_ = false;
  HDC target_ = nullptr, buffer_ = nullptr; HBITMAP bitmap_ = nullptr; HGDIOBJ old_ = nullptr;
  std::uint32_t* bits_ = nullptr;
};

inline void UiRoundWindow(HWND hwnd, UINT dpi, int radius, const UiColors* colors = nullptr) {
  const UiColors resolved = colors ? *colors : UiPalette(UiCurrentSkin());
  if (UiApplyDwmChrome(hwnd, resolved)) {
    SetWindowRgn(hwnd, nullptr, FALSE);
    return;
  }
  RECT rect{}; GetWindowRect(hwnd,&rect);
  const int diameter=UiPx(radius*2,dpi);
  HRGN region=CreateRoundRectRgn(0,0,rect.right-rect.left+1,rect.bottom-rect.top+1,diameter,diameter);
  if (region && !SetWindowRgn(hwnd,region,TRUE)) DeleteObject(region);
}

inline bool UiPlaceWindow(HWND hwnd, Rect placed, UINT dpi, int radius, const UiColors* colors = nullptr,
                          bool dwm_already_applied = false) {
  RECT current{}; GetWindowRect(hwnd,&current);
  const bool moved=current.left!=placed.x || current.top!=placed.y;
  const bool sized=current.right-current.left!=placed.w || current.bottom-current.top!=placed.h;
  const bool hidden=!IsWindowVisible(hwnd);
  if (moved || sized || hidden) {
    UINT flags=SWP_NOACTIVATE|SWP_NOZORDER;
    if (!moved) flags|=SWP_NOMOVE;
    if (!sized) flags|=SWP_NOSIZE;
    if (hidden) flags|=SWP_SHOWWINDOW;
    SetWindowPos(hwnd,nullptr,placed.x,placed.y,placed.w,placed.h,flags);
    if ((sized || hidden) && !dwm_already_applied) UiRoundWindow(hwnd,dpi,radius,colors);
  }
  return sized || hidden;
}
