#pragma once
#include "ui_theme.hpp"
#include "utf8.hpp"
#include <string>
#include <vector>

// Both the live popup and the settings sample draw in local strip coordinates
// with anti-aliased rounded pills and borders.
inline void PaintCandidateStrip(HDC dc, const RECT& client, UiSkin skin, UINT dpi,
                                const std::vector<RECT>& items, const std::vector<std::string>& words,
                                int highlight, int hover, UiCanvas* canvas = nullptr, bool dwm_chrome = false) {
  const auto colors = UiPalette(skin);
  UiSurface(dc, client, colors, dpi, canvas, dwm_chrome);
  const float pill_r = UiPxF(skin == UiSkin::Daylight ? 8.5f : 6.5f, dpi);
  if (canvas && canvas->valid()) {
    GdiFlush();
    for (std::size_t i = 0; i < items.size(); ++i) {
      const RECT& item = items[i];
      const bool selected = static_cast<int>(i) == highlight;
      const bool hovered = hover == static_cast<int>(i);
      if (selected || hovered) {
        const float hover_inset = (!selected && hovered) ? UiPxF(1.5f, dpi) : 0.0f;
        canvas->FillRoundRect(static_cast<float>(item.left) + hover_inset, static_cast<float>(item.top),
                              static_cast<float>(item.right) - hover_inset, static_cast<float>(item.bottom),
                              pill_r, selected ? colors.selected : colors.hover);
        if (selected && skin == UiSkin::Titanium && !colors.high_contrast) {
          const float bar_inset = UiPxF(7.0f, dpi);
          const float bar_h = std::max(1.5f, UiPxF(2.0f, dpi));
          const float bar_y = static_cast<float>(item.bottom) - UiPxF(2.5f, dpi);
          canvas->FillRoundRect(static_cast<float>(item.left) + bar_inset, bar_y - bar_h * 0.5f,
                                static_cast<float>(item.right) - bar_inset, bar_y + bar_h * 0.5f,
                                bar_h * 0.5f, colors.accent);
        }
      }
    }
    const RECT settings_pill{client.right - UiPx(48, dpi), UiPx(6, dpi),
                             client.right - UiPx(6, dpi), client.bottom - UiPx(6, dpi)};
    if (hover == 5) {
      canvas->FillRoundRect(static_cast<float>(settings_pill.left), static_cast<float>(settings_pill.top),
                            static_cast<float>(settings_pill.right), static_cast<float>(settings_pill.bottom),
                            pill_r, colors.hover);
    }
    const float rule_x = static_cast<float>(client.right - UiPx(52, dpi));
    const float rule_w = std::max(1.0f, UiPxF(1.0f, dpi));
    canvas->FillRoundRect(rule_x, static_cast<float>(UiPx(12, dpi)),
                          rule_x + rule_w, static_cast<float>(client.bottom - UiPx(12, dpi)),
                          rule_w * 0.5f, colors.rule);
  } else {
    for (std::size_t i = 0; i < items.size(); ++i) {
      const RECT& item = items[i];
      const bool selected = static_cast<int>(i) == highlight;
      if (selected || hover == static_cast<int>(i)) {
        HBRUSH brush = CreateSolidBrush(selected ? colors.selected : colors.hover);
        auto old_brush = SelectObject(dc, brush);
        auto old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        const int round = UiPx(skin == UiSkin::Daylight ? 17 : 13, dpi);
        RoundRect(dc, item.left, item.top, item.right, item.bottom, round, round);
        SelectObject(dc, old_pen); SelectObject(dc, old_brush); DeleteObject(brush);
        if (selected && skin == UiSkin::Titanium && !colors.high_contrast)
          UiFill(dc, {item.left + UiPx(6, dpi), item.bottom - UiPx(3, dpi),
                      item.right - UiPx(6, dpi), item.bottom - UiPx(1, dpi)}, colors.accent);
      }
    }
    const RECT settings_pill{client.right - UiPx(48, dpi), UiPx(6, dpi),
                             client.right - UiPx(6, dpi), client.bottom - UiPx(6, dpi)};
    if (hover == 5) {
      HBRUSH brush = CreateSolidBrush(colors.hover);
      auto old_brush = SelectObject(dc, brush);
      auto old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
      const int round = UiPx(skin == UiSkin::Daylight ? 17 : 13, dpi);
      RoundRect(dc, settings_pill.left, settings_pill.top, settings_pill.right, settings_pill.bottom, round, round);
      SelectObject(dc, old_pen); SelectObject(dc, old_brush); DeleteObject(brush);
    }
    UiFill(dc, {client.right - UiPx(52, dpi), UiPx(12, dpi),
                client.right - UiPx(52, dpi) + std::max(1, UiPx(1, dpi)), client.bottom - UiPx(12, dpi)}, colors.rule);
  }

  SetBkMode(dc, TRANSPARENT);
  HFONT font = UiFont(16, dpi);
  HFONT number = UiFont(12, dpi);
  auto old = SelectObject(dc, font);
  for (std::size_t i = 0; i < items.size(); ++i) {
    RECT item = items[i];
    const bool selected = static_cast<int>(i) == highlight;
    const bool highlight_ink = selected || (colors.high_contrast && hover == static_cast<int>(i));
    item.left += UiPx(8, dpi);
    item.right -= UiPx(5, dpi);
    SelectObject(dc, number);
    SetTextColor(dc, highlight_ink ? colors.selected_text : colors.secondary);
    RECT index_rect = item;
    index_rect.right = std::min(item.right, item.left + UiPx(15, dpi));
    index_rect.top += UiPx(1, dpi);
    DrawTextW(dc, std::to_wstring(i + 1).c_str(), -1, &index_rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, font);
    item.left = index_rect.right;
    SetTextColor(dc, highlight_ink ? colors.selected_text : colors.text);
    const auto label = Utf8ToWide(words[i]);
    DrawTextW(dc, label.c_str(), -1, &item, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  RECT settings{client.right - UiPx(50, dpi), UiPx(5, dpi), client.right - UiPx(4, dpi), client.bottom - UiPx(5, dpi)};
  SelectObject(dc, number);
  SetTextColor(dc, colors.high_contrast && hover == 5 ? colors.selected_text : colors.secondary);
  DrawTextW(dc, L"设置", -1, &settings, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
  SelectObject(dc, old);
  DeleteObject(number);
  DeleteObject(font);
}
