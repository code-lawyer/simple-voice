#pragma once
#include "ui_theme.hpp"
#include <algorithm>
#include <string>
#include <vector>

inline std::wstring UiDisplayCaption(std::wstring text, bool show_keys) {
  if (!show_keys && text.size() >= 4 && text.compare(text.size() - 4, 2, L"(&") == 0 && text.back() == L')')
    text.resize(text.size() - 4);
  return text;
}

inline COLORREF UiContrastInk(COLORREF bg) {
  const int luma = (299 * GetRValue(bg) + 587 * GetGValue(bg) + 114 * GetBValue(bg)) / 1000;
  return luma < 155 ? RGB(255, 255, 255) : RGB(19, 26, 34);
}

inline void UiDrawRoundBox(HDC dc, const RECT& bounds, float radius_dip, UINT dpi,
                           COLORREF fill, bool stroked, COLORREF stroke, COLORREF backdrop) {
  const int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
  if (w <= 0 || h <= 0) return;
  UiOffscreen off(dc, w, h);
  if (!off.valid()) {
    UiFill(dc, bounds, fill);
    return;
  }
  UiFill(off.dc(), {0, 0, w, h}, backdrop);
  GdiFlush();
  auto canvas = off.canvas();
  canvas.FillRoundRect(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h),
                       UiPxF(radius_dip, dpi), fill, stroked, stroke, std::max(1.0f, UiPxF(1.0f, dpi)));
  off.Commit(bounds.left, bounds.top);
}

inline void UiDrawFocusRing(HDC dc, const RECT& bounds, float radius_dip, UINT dpi,
                            const UiColors& colors, COLORREF accent_override = CLR_INVALID) {
  if (colors.high_contrast) {
    RECT r = bounds;
    DrawFocusRect(dc, &r);
    return;
  }
  const COLORREF ring = accent_override != CLR_INVALID ? accent_override : colors.accent;
  HPEN pen = CreatePen(PS_SOLID, std::max(1, UiPx(1, dpi)), ring);
  auto old_pen = SelectObject(dc, pen);
  auto old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
  const int d = std::max(2, UiPx(static_cast<int>(radius_dip * 2.0f), dpi));
  RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, d, d);
  SelectObject(dc, old_brush);
  SelectObject(dc, old_pen);
  DeleteObject(pen);
}

inline void UiDrawKeycaps(HDC dc, const RECT& bounds, HFONT font, UINT dpi,
                          const UiColors& colors, const std::wstring& shortcut, COLORREF backdrop) {
  const int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
  if (w <= 0 || h <= 0) return;
  UiOffscreen off(dc, w, h);
  HDC target = off.valid() ? off.dc() : dc;
  const int ox = off.valid() ? 0 : bounds.left;
  const int oy = off.valid() ? 0 : bounds.top;
  const RECT local{ox, oy, ox + w, oy + h};
  UiFill(target, local, backdrop);
  SetBkMode(target, TRANSPARENT);
  auto old_font = SelectObject(target, font);
  const COLORREF cap_edge = colors.border;
  const COLORREF cap_fill = colors.background;
  int x = local.left;
  struct Cap { RECT rect; std::wstring text; };
  std::vector<Cap> caps;
  std::vector<RECT> pluses;
  for (size_t start = 0; start < shortcut.size();) {
    const auto end = shortcut.find(L" + ", start);
    const auto key = shortcut.substr(start, end == std::wstring::npos ? end : end - start);
    SIZE size{};
    GetTextExtentPoint32W(target, key.c_str(), static_cast<int>(key.size()), &size);
    RECT cap{x, local.top + UiPx(1, dpi), std::min(local.right, x + size.cx + UiPx(16, dpi)), local.bottom - UiPx(1, dpi)};
    if (cap.right <= cap.left) break;
    caps.push_back({cap, key});
    if (end == std::wstring::npos) break;
    RECT plus{cap.right, local.top, cap.right + UiPx(16, dpi), local.bottom};
    pluses.push_back(plus);
    x = plus.right;
    start = end + 3;
  }
  if (off.valid()) {
    GdiFlush();
    auto canvas = off.canvas();
    for (const auto& cap : caps) {
      canvas.FillRoundRect(static_cast<float>(cap.rect.left), static_cast<float>(cap.rect.top),
                           static_cast<float>(cap.rect.right), static_cast<float>(cap.rect.bottom),
                           UiPxF(5.0f, dpi), cap_fill, true, cap_edge, std::max(1.0f, UiPxF(1.0f, dpi)));
    }
  }
  SetTextColor(target, colors.text);
  for (const auto& cap : caps) {
    RECT r = cap.rect;
    DrawTextW(target, cap.text.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  SetTextColor(target, colors.secondary);
  for (auto plus : pluses) {
    DrawTextW(target, L"+", 1, &plus, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
  }
  SelectObject(target, old_font);
  if (off.valid()) off.Commit(bounds.left, bounds.top);
}

inline void UiDrawTealCheckbox(HDC dc, const RECT& rc, HFONT font, UINT dpi, const UiColors& colors,
                               const std::wstring& caption, bool checked, bool enabled, bool hot,
                               bool pressed, bool focused, bool show_keys, COLORREF backdrop) {
  const int w = rc.right - rc.left, h = rc.bottom - rc.top;
  if (w <= 0 || h <= 0) return;
  UiOffscreen off(dc, w, h);
  HDC target = off.valid() ? off.dc() : dc;
  const int ox = off.valid() ? 0 : rc.left;
  const int oy = off.valid() ? 0 : rc.top;
  UiFill(target, {ox, oy, ox + w, oy + h}, backdrop);
  const int box_sz = UiPx(16, dpi);
  const int bx = ox + UiPx(2, dpi);
  const int by = oy + (h - box_sz) / 2;
  const COLORREF fill = !enabled ? colors.background
                      : checked ? (pressed ? colors.text : hot ? colors.selected_text : colors.accent)
                      : (hot ? colors.hover : backdrop);
  const COLORREF edge = !enabled ? colors.rule
                      : checked ? fill
                      : (hot || pressed || focused ? colors.accent : colors.border);
  if (off.valid()) {
    GdiFlush();
    auto canvas = off.canvas();
    if (focused && !colors.high_contrast) {
      const float pad = UiPxF(1.5f, dpi);
      canvas.StrokeRoundRect(static_cast<float>(bx) - pad, static_cast<float>(by) - pad,
                             static_cast<float>(bx + box_sz) + pad, static_cast<float>(by + box_sz) + pad,
                             UiPxF(5.5f, dpi), std::max(1.0f, UiPxF(1.2f, dpi)), colors.accent);
    }
    canvas.FillRoundRect(static_cast<float>(bx), static_cast<float>(by),
                         static_cast<float>(bx + box_sz), static_cast<float>(by + box_sz),
                         UiPxF(4.0f, dpi), fill, !checked || !enabled, edge, std::max(1.0f, UiPxF(1.2f, dpi)));
    if (checked) {
      const COLORREF mark = enabled ? UiContrastInk(fill) : colors.secondary;
      const float stroke = std::max(1.5f, UiPxF(1.8f, dpi));
      const float x1 = bx + box_sz * 0.23f, y1 = by + box_sz * 0.52f;
      const float x2 = bx + box_sz * 0.43f, y2 = by + box_sz * 0.72f;
      const float x3 = bx + box_sz * 0.78f, y3 = by + box_sz * 0.31f;
      canvas.DrawLine(x1, y1, x2, y2, stroke, mark);
      canvas.DrawLine(x2, y2, x3, y3, stroke, mark);
    }
  } else {
    RECT box{bx, by, bx + box_sz, by + box_sz};
    UiFill(target, box, fill);
    FrameRect(target, &box, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
  }
  SetBkMode(target, TRANSPARENT);
  SetTextColor(target, enabled ? colors.text : GetSysColor(COLOR_GRAYTEXT));
  auto old = SelectObject(target, font);
  RECT text{bx + box_sz + UiPx(8, dpi), oy, ox + w, oy + h};
  const auto display = UiDisplayCaption(caption, show_keys);
  DrawTextW(target, display.c_str(), -1, &text,
            DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS | (show_keys ? 0 : DT_HIDEPREFIX));
  if (focused && colors.high_contrast) {
    RECT focus_r = text;
    InflateRect(&focus_r, 0, -UiPx(2, dpi));
    DrawFocusRect(target, &focus_r);
  }
  SelectObject(target, old);
  if (off.valid()) off.Commit(rc.left, rc.top);
}

inline void UiDrawPrimaryButton(HDC dc, const RECT& rc, HFONT font, UINT dpi, const UiColors& colors,
                                const std::wstring& caption, bool hot, bool pressed, bool focused,
                                bool show_keys, COLORREF backdrop) {
  const int w = rc.right - rc.left, h = rc.bottom - rc.top;
  if (w <= 0 || h <= 0) return;
  UiOffscreen off(dc, w, h);
  HDC target = off.valid() ? off.dc() : dc;
  const int ox = off.valid() ? 0 : rc.left;
  const int oy = off.valid() ? 0 : rc.top;
  UiFill(target, {ox, oy, ox + w, oy + h}, backdrop);
  const COLORREF fill = pressed ? colors.text : hot ? colors.selected_text : colors.accent;
  const COLORREF ink = UiContrastInk(fill);
  if (off.valid()) {
    GdiFlush();
    auto canvas = off.canvas();
    canvas.FillRoundRect(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h),
                         UiPxF(6.0f, dpi), fill);
    if (focused && !colors.high_contrast) {
      const float inset = UiPxF(2.5f, dpi);
      canvas.StrokeRoundRect(inset, inset, static_cast<float>(w) - inset, static_cast<float>(h) - inset,
                             UiPxF(4.0f, dpi), std::max(1.0f, UiPxF(1.2f, dpi)), ink);
    }
  } else {
    UiFill(target, {ox, oy, ox + w, oy + h}, fill);
  }
  SetBkMode(target, TRANSPARENT);
  SetTextColor(target, ink);
  auto old = SelectObject(target, font);
  RECT text{ox, oy, ox + w, oy + h};
  const auto display = UiDisplayCaption(caption, show_keys);
  DrawTextW(target, display.c_str(), -1, &text,
            DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | (show_keys ? 0 : DT_HIDEPREFIX));
  if (focused && colors.high_contrast) {
    InflateRect(&text, -UiPx(4, dpi), -UiPx(4, dpi));
    DrawFocusRect(target, &text);
  }
  SelectObject(target, old);
  if (off.valid()) off.Commit(rc.left, rc.top);
}

inline void UiDrawSecondaryButton(HDC dc, const RECT& rc, HFONT font, UINT dpi, const UiColors& colors,
                                  const std::wstring& caption, bool enabled, bool hot, bool pressed,
                                  bool focused, bool show_keys, COLORREF backdrop) {
  const int w = rc.right - rc.left, h = rc.bottom - rc.top;
  if (w <= 0 || h <= 0) return;
  UiOffscreen off(dc, w, h);
  HDC target = off.valid() ? off.dc() : dc;
  const int ox = off.valid() ? 0 : rc.left;
  const int oy = off.valid() ? 0 : rc.top;
  UiFill(target, {ox, oy, ox + w, oy + h}, backdrop);
  const COLORREF fill = !enabled ? colors.background
                      : pressed ? colors.selected
                      : hot ? colors.hover
                      : backdrop;
  const COLORREF edge = !enabled ? colors.rule
                      : (focused || hot || pressed) ? colors.accent
                      : colors.border;
  if (off.valid()) {
    GdiFlush();
    auto canvas = off.canvas();
    const float stroke = focused && enabled ? std::max(1.25f, UiPxF(1.4f, dpi)) : std::max(1.0f, UiPxF(1.0f, dpi));
    canvas.FillRoundRect(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h),
                         UiPxF(6.0f, dpi), fill, true, edge, stroke);
  } else {
    UiFill(target, {ox, oy, ox + w, oy + h}, fill);
  }
  SetBkMode(target, TRANSPARENT);
  SetTextColor(target, enabled ? (pressed ? colors.selected_text : colors.text) : GetSysColor(COLOR_GRAYTEXT));
  auto old = SelectObject(target, font);
  RECT text{ox + UiPx(4, dpi), oy, ox + w - UiPx(4, dpi), oy + h};
  const auto display = UiDisplayCaption(caption, show_keys);
  DrawTextW(target, display.c_str(), -1, &text,
            DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | (show_keys ? 0 : DT_HIDEPREFIX));
  if (focused && colors.high_contrast) {
    InflateRect(&text, -UiPx(2, dpi), -UiPx(3, dpi));
    DrawFocusRect(target, &text);
  }
  SelectObject(target, old);
  if (off.valid()) off.Commit(rc.left, rc.top);
}
