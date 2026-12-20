#include "confirm_box.hpp"
#include "ui_theme.hpp"
#include "recording.hpp"
#include "utf8.hpp"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <windowsx.h>

ConfirmBox::~ConfirmBox() {
  hook_ = nullptr;
  if (HWND window = hwnd()) DestroyWindow(window);
  ReleaseFonts();
  backbuffer_.Release();
}

void ConfirmBox::EnsureFonts() {
  if (font_dpi_ == dpi_ && font_body_ && font_status_ && font_hint_) return;
  ReleaseFonts();
  font_body_ = UiFont(16, dpi_);
  font_status_ = UiFont(13, dpi_);
  font_hint_ = UiFont(12, dpi_);
  font_dpi_ = dpi_;
}

void ConfirmBox::ReleaseFonts() {
  if (font_body_) { DeleteObject(font_body_); font_body_ = nullptr; }
  if (font_status_) { DeleteObject(font_status_); font_status_ = nullptr; }
  if (font_hint_) { DeleteObject(font_hint_); font_hint_ = nullptr; }
  font_dpi_ = 0;
}

RECT ConfirmBox::MeterRect(int width) const {
  const int pad = UiPx(16, dpi_);
  const int meter_w = UiPx(28, dpi_);
  return {std::max(0, width - pad - meter_w), UiPx(10, dpi_), width - pad + UiPx(2, dpi_), UiPx(34, dpi_)};
}

bool ConfirmBox::Create(HINSTANCE instance, Hook hook, void* self) {
  UiDpiScope awareness;
  if (!skin_loaded_) SetSkin(UiCurrentSkin());
  hook_ = hook;
  hook_self_ = self;
  WNDCLASSW klass{};
  klass.style = CS_DROPSHADOW;
  klass.lpfnWndProc = Proc;
  klass.hInstance = instance;
  klass.lpszClassName = L"VoiceImeConfirm";
  klass.hCursor = LoadCursor(nullptr, IDC_ARROW);
  RegisterClassW(&klass);
  HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
      klass.lpszClassName, L"语音输入", WS_POPUP,
      0, 0, 320, 112, nullptr, nullptr, instance, this);
  hwnd_.store(window, std::memory_order_release);
  if (window != nullptr) {
    dpi_ = UiDpi(window);
    const auto colors = UiPalette(skin_);
    dwm_chrome_ = UiApplyDwmChrome(window, colors);
  }
  return window != nullptr;
}

void ConfirmBox::ShowText(const std::string& utf8, Rect caret, Rect window_client, Phase phase, bool error, bool uncertain, bool editable_error) {
  HWND window = hwnd();
  if (window == nullptr) return;
  UiDpiScope coordinates;
  bool notice_expired = false;
  if (!notice_.empty() && GetTickCount64() >= notice_until_) {
    notice_.clear();
    notice_until_ = 0;
    notice_expired = true;
  }
  const auto next = Utf8ToWide(utf8);
  if (next == text_ && phase == phase_ && error == error_ && uncertain == uncertain_ && editable_error == editable_error_ &&
      SameRect(caret, caret_) && SameRect(window_client, window_) && IsWindowVisible(window)) {
    if (notice_expired) {
      UpdateAccessibleName(true);
      backbuffer_clean_ = false;
      InvalidateRect(window, nullptr, FALSE);
    } else if (phase_ == Phase::Listening && held_height_ > 0 && shrink_deadline_ > 0 &&
               GetTickCount64() >= shrink_deadline_) {
      Layout();
    }
    return;
  }
  const bool phase_changed = phase != phase_ || !IsWindowVisible(window);
  if (phase_changed) {
    scroll_ = 0;
    follow_end_ = true;
    hover_chip_ = -1;
    held_height_ = 0;
    shrink_deadline_ = 0;
    last_accessible_ms_ = 0;
  }
  text_ = next;
  phase_ = phase;
  error_ = error;
  editable_error_ = editable_error;
  uncertain_ = uncertain;
  caret_ = caret;
  window_ = window_client;
  Layout();
}

bool ConfirmBox::ShowInlineChips() const {
  return action_handler_ != nullptr && phase_ == Phase::Pending && !text_.empty() && (!error_ || editable_error_);
}

void ConfirmBox::UpdateAccessibleName(bool force) {
  HWND window = hwnd();
  if (!window) return;
  const auto now = GetTickCount64();
  if (!force && phase_ == Phase::Listening && last_accessible_ms_ > 0 && now - last_accessible_ms_ < 300) {
    return;
  }
  const auto hint = HintText();
  const auto accessible = StatusText() + L"：" + DisplayText() + (hint.empty() ? L"" : L"\n" + hint);
  if (accessible != accessible_text_) {
    accessible_text_ = accessible;
    last_accessible_ms_ = now;
    SetWindowTextW(window, accessible.c_str());
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, window, OBJID_WINDOW, CHILDID_SELF);
  }
}

void ConfirmBox::BuildChips(int width, int height) {
  chips_.clear();
  if (!ShowInlineChips()) return;
  const int pad = UiPx(16, dpi_);
  const int chip_h = UiPx(22, dpi_);
  const int chip_w = UiPx(38, dpi_);
  const int gap = UiPx(5, dpi_);
  const int bottom_offset = ScrollLimit() > 0 ? UiPx(26, dpi_) : UiPx(8, dpi_);
  const int y1 = height - bottom_offset;
  const int y0 = y1 - chip_h;
  int right = width - pad;
  auto push_chip = [&](int action, const wchar_t* label) {
    RECT r{right - chip_w, y0, right, y1};
    chips_.push_back({action, label, r});
    right = r.left - gap;
  };
  if (can_restore_) push_chip(ActionRestore, L"原文");
  push_chip(ActionCopy, L"复制");
  push_chip(ActionEdit, L"编辑");
}

int ConfirmBox::HitChip(int x, int y) const {
  const POINT pt{x, y};
  for (std::size_t i = 0; i < chips_.size(); ++i) {
    if (PtInRect(&chips_[i].rect, pt)) return static_cast<int>(i);
  }
  return -1;
}

void ConfirmBox::Layout() {
  HWND window = hwnd();
  if (window == nullptr) return;
  UiDpiScope coordinates;
  const bool at_end = scroll_ > 0 && scroll_ == ScrollLimit();
  const auto work = UiWorkArea(PlaceBox(caret_, window_, 1, 1, 16));
  const int pad = UiPx(16, dpi_);
  const int width = std::min(UiPx(380, dpi_), work.w);
  const int max_height = std::min(UiPx(320, dpi_), work.h);
  EnsureFonts();
  HDC dc = GetDC(window);
  const auto hint = HintText();
  const bool chips_shown = ShowInlineChips();
  const int chips_reserve = chips_shown ? UiPx(can_restore_ ? 132 : 89, dpi_) : 0;
  if (hint.empty()) {
    footer_height_ = UiPx(12, dpi_);
  } else {
    auto old_hint = SelectObject(dc, font_hint_);
    RECT hint_bounds{0, 0, std::max(1, width - pad * 2 - chips_reserve), 0};
    DrawTextW(dc, hint.c_str(), -1, &hint_bounds, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old_hint);
    footer_height_ = std::max(UiPx(chips_shown ? 24 : 16, dpi_), static_cast<int>(hint_bounds.bottom)) + UiPx(20, dpi_);
  }
  int chrome = UiPx(44, dpi_) + footer_height_;
  const auto old = SelectObject(dc, font_body_);
  TEXTMETRICW metrics{};
  GetTextMetricsW(dc, &metrics);
  line_height_ = std::max(1L, metrics.tmHeight);
  RECT measure{0, 0, std::max(1, width - pad * 2), 0};
  const auto display = DisplayText();
  DrawTextW(dc, display.c_str(), static_cast<int>(display.size()), &measure, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
  SelectObject(dc, old);
  ReleaseDC(window, dc);
  content_height_ = std::max(UiPx(25, dpi_), static_cast<int>(measure.bottom));
  if (content_height_ + chrome > max_height) {
    footer_height_ += UiPx(20, dpi_);
    chrome += UiPx(20, dpi_);
  }
  int height = std::min(content_height_ + chrome, max_height);
  if (content_height_ + chrome > max_height)
    height = chrome + std::max(1, (max_height - chrome) / line_height_) * line_height_;
  height = std::min(height, max_height);
  // While actively listening, grow immediately on wrap but hold height for
  // 600 ms before shrinking so live text adjustments never bounce vertically.
  if (phase_ == Phase::Listening) {
    const auto now = GetTickCount64();
    if (height >= held_height_) {
      held_height_ = height;
      shrink_deadline_ = 0;
    } else if (shrink_deadline_ == 0) {
      shrink_deadline_ = now + 600;
      height = std::min(held_height_, max_height);
    } else if (now < shrink_deadline_) {
      height = std::min(held_height_, max_height);
    } else {
      held_height_ = height;
      shrink_deadline_ = 0;
    }
  } else {
    held_height_ = 0;
    shrink_deadline_ = 0;
  }
  viewport_height_ = std::max(1, height - chrome);
  const bool auto_follow = (phase_ == Phase::Listening && follow_end_) || at_end;
  scroll_ = auto_follow ? ScrollLimit() : std::clamp(scroll_, 0, ScrollLimit());
  if (scroll_ != ScrollLimit()) scroll_ = scroll_ / line_height_ * line_height_;
  BuildChips(width, height);
  const auto placed = PlacePopup(caret_, window_, work, width, height, UiPx(6, dpi_), UiPx(16, dpi_));
  const auto colors = UiPalette(skin_);
  UiPlaceWindow(window, placed, dpi_, colors.radius, &colors, dwm_chrome_);
  UpdateAccessibleName(phase_ != Phase::Listening);
  backbuffer_clean_ = false;
  InvalidateRect(window, nullptr, FALSE);
}

void ConfirmBox::Scroll(int position) {
  int next = std::clamp(position, 0, ScrollLimit());
  if (next != ScrollLimit()) next = next / line_height_ * line_height_;
  follow_end_ = (next == ScrollLimit());
  if (next == scroll_) return;
  scroll_ = next;
  backbuffer_clean_ = false;
  if (HWND window = hwnd()) InvalidateRect(window, nullptr, FALSE);
}

RECT ConfirmBox::ScrollThumb() const {
  RECT client{};
  if (HWND window = hwnd()) GetClientRect(window, &client);
  const int height = std::min(viewport_height_, std::max(UiPx(24, dpi_),
      MulDiv(viewport_height_, viewport_height_, std::max(1, content_height_))));
  const int top = UiPx(44, dpi_) + MulDiv(scroll_, viewport_height_ - height, std::max(1, ScrollLimit()));
  return {client.right - UiPx(8, dpi_), top, client.right - UiPx(4, dpi_), top + height};
}

void ConfirmBox::Hide() {
  HWND window = hwnd();
  if (dragging_scroll_) {
    dragging_scroll_ = false;
    if (window && GetCapture() == window) ReleaseCapture();
  }
  hover_chip_ = -1;
  held_height_ = 0;
  shrink_deadline_ = 0;
  last_accessible_ms_ = 0;
  smoothed_level_ = 0.0f;
  audio_level_ = 0;
  backbuffer_clean_ = false;
  backbuffer_.Release();
  notice_.clear();
  notice_until_ = 0;
  if (window && IsWindowVisible(window)) ShowWindow(window, SW_HIDE);
}

void ConfirmBox::SetSkin(UiSkin skin) {
  skin_loaded_ = true;
  if (skin_ == skin) return;
  skin_ = skin;
  backbuffer_clean_ = false;
  HWND window = hwnd();
  if (!window) return;
  UiDpiScope coordinates;
  const auto colors = UiPalette(skin_);
  dwm_chrome_ = UiApplyDwmChrome(window, colors);
  UiRoundWindow(window, dpi_, colors.radius, &colors);
  InvalidateRect(window, nullptr, FALSE);
}

std::wstring ConfirmBox::DisplayText() const {
  if (!text_.empty()) return text_;
  if (phase_ == Phase::Listening) return L"请开始说话";
  if (phase_ == Phase::Finalizing) return L"…";
  if (phase_ == Phase::Stopped) return L"待转写";
  return L"未识别到语音";
}

std::wstring ConfirmBox::StatusText() const {
  if (!notice_.empty() && GetTickCount64() < notice_until_) return notice_;
  if (!activity_.empty()) return activity_;
  if (error_) return editable_error_ ? L"待编辑" : L"语音暂不可用";
  if (uncertain_) return L"写入结果待核实";
  if (phase_ == Phase::Committing) return L"正在写入正文";
  if (phase_ == Phase::Listening) {
    wchar_t elapsed[64]{};
    swprintf(elapsed, 64, L"%ls · %02d:%02d / %02d:00",
        recording_seconds_ >= kMaxRecordingSeconds - 30 ? L"即将到时" : L"正在听",
        recording_seconds_ / 60, recording_seconds_ % 60, kMaxRecordingSeconds / 60);
    return elapsed;
  }
  if (phase_ == Phase::Stopped) return L"已到 10 分钟上限";
  if (phase_ == Phase::Finalizing) return L"正在转写";
  return text_.empty() ? L"录音已结束" : L"待确认";
}

std::wstring ConfirmBox::HintText() const {
  if (error_) return editable_error_ ? L"右键编辑 · Esc 取消" : L"右键设置 · Esc 关闭";
  if (uncertain_) return L"Enter 重试 · Esc 关闭";
  if (phase_ == Phase::Committing) return {};
  if (phase_ == Phase::Listening) return L"Enter 停录 · Esc 取消";
  if (phase_ == Phase::Stopped) return L"Enter 转写 · Esc 取消";
  if (phase_ == Phase::Finalizing) return L"Esc 取消";
  if (text_.empty()) return L"Esc 关闭";
  return L"Enter 写入 · 右键编辑 / 复制 · Esc 取消";
}

void ConfirmBox::SetRecordingProgress(int seconds) {
  seconds = std::clamp(seconds, 0, kMaxRecordingSeconds);
  if (recording_seconds_ == seconds) return;
  recording_seconds_ = seconds;
  HWND window = hwnd();
  if (window && phase_ == Phase::Listening && IsWindowVisible(window)) {
    backbuffer_clean_ = false;
    InvalidateRect(window, nullptr, FALSE);
  }
}

void ConfirmBox::SetAudioLevel(int level) {
  level = std::clamp(level, 0, 100);
  const float target = static_cast<float>(level);
  const float alpha = target > smoothed_level_ ? 0.55f : 0.30f;
  smoothed_level_ = smoothed_level_ + (target - smoothed_level_) * alpha;
  const int next = static_cast<int>(smoothed_level_ + 0.5f);
  if (audio_level_ == next) return;
  audio_level_ = next;
  HWND window = hwnd();
  if (window && phase_ == Phase::Listening && IsWindowVisible(window)) {
    RECT client{};
    GetClientRect(window, &client);
    const RECT meter = MeterRect(client.right);
    InvalidateRect(window, &meter, FALSE);
  }
}

void ConfirmBox::SetCanRestore(bool can_restore) {
  if (can_restore_ == can_restore) return;
  can_restore_ = can_restore;
  HWND window = hwnd();
  if (window && IsWindowVisible(window)) Layout();
}

void ConfirmBox::ShowNotice(std::wstring notice, ULONGLONG duration_ms) {
  notice_ = std::move(notice);
  notice_until_ = notice_.empty() ? 0 : GetTickCount64() + duration_ms;
  HWND window = hwnd();
  if (window) {
    UpdateAccessibleName(true);
    backbuffer_clean_ = false;
    if (IsWindowVisible(window)) InvalidateRect(window, nullptr, FALSE);
  }
}

void ConfirmBox::SetActivity(std::wstring activity) {
  if (activity_ == activity) return;
  activity_ = std::move(activity);
  HWND window = hwnd();
  if (window) {
    UpdateAccessibleName(true);
    backbuffer_clean_ = false;
    if (IsWindowVisible(window)) InvalidateRect(window, nullptr, FALSE);
  }
}

void ConfirmBox::Paint() {
  HWND window = hwnd();
  if (!window) return;
  UiDpiScope coordinates;
  EnsureFonts();
  UiPaintFrame frame(window, &backbuffer_);
  HDC dc = frame.dc();
  auto canvas = frame.canvas();
  const RECT client = frame.rect();
  const RECT dirty = frame.dirty();
  const auto colors = UiPalette(skin_);
  const int pad = UiPx(16, dpi_);
  const bool dark = skin_ == UiSkin::DeepSpace;
  const bool limit_warn = !error_ && !uncertain_ && phase_ == Phase::Listening &&
                          recording_seconds_ >= kMaxRecordingSeconds - 30;
  const COLORREF warn_color = colors.high_contrast ? colors.accent : (dark ? RGB(242, 184, 75) : RGB(180, 98, 12));
  const COLORREF err_color = colors.high_contrast ? colors.accent : (dark ? RGB(242, 120, 120) : RGB(186, 48, 48));
  const auto icon_color = error_ ? err_color : (uncertain_ || limit_warn) ? warn_color : colors.accent;

  auto draw_meter = [&] {
    if (!canvas.valid()) return;
    static constexpr float kWeights[4] = {0.48f, 1.0f, 0.78f, 0.56f};
    const float bar_w = std::max(2.0f, UiPxF(2.4f, dpi_));
    const float gap = UiPxF(2.8f, dpi_);
    const float total_w = 4.0f * bar_w + 3.0f * gap;
    const float start_x = static_cast<float>(client.right - pad) - total_w;
    const float mid_y = UiPxF(21.0f, dpi_);
    const float norm = std::clamp(static_cast<float>(audio_level_) / 75.0f, 0.0f, 1.0f);
    const float min_h = UiPxF(3.5f, dpi_);
    const float max_h = UiPxF(13.5f, dpi_);
    for (int i = 0; i < 4; ++i) {
      const float h = min_h + (max_h - min_h) * norm * kWeights[i];
      const float bx = start_x + i * (bar_w + gap);
      canvas.FillRoundRect(bx, mid_y - h * 0.5f, bx + bar_w, mid_y + h * 0.5f,
                           bar_w * 0.5f, norm > 0.05f ? icon_color : colors.secondary);
    }
  };

  // Ultra-fast partial repaint for live 12.5 Hz audio meter ticks: skips border,
  // icon, and body text redraws completely (~0.02 ms per tick).
  const RECT meter_bounds = MeterRect(client.right);
  const bool meter_only = frame.reused() && backbuffer_clean_ && phase_ == Phase::Listening && !error_ &&
                          dirty.left >= meter_bounds.left && dirty.top >= meter_bounds.top &&
                          dirty.right <= meter_bounds.right && dirty.bottom <= meter_bounds.bottom;
  if (meter_only) {
    UiFill(dc, meter_bounds, colors.background);
    GdiFlush();
    draw_meter();
    return;
  }

  UiSurface(dc, client, colors, dpi_, &canvas, dwm_chrome_);
  SetBkMode(dc, TRANSPARENT);
  const auto hint = HintText();
  const bool has_footer = !hint.empty() || ScrollLimit() > 0;

  if (skin_ == UiSkin::Titanium)
    UiFill(dc, {pad, UiPx(38, dpi_), client.right - pad, UiPx(38, dpi_) + std::max(1, UiPx(1, dpi_))}, colors.rule);
  if (skin_ != UiSkin::Daylight && has_footer)
    UiFill(dc, {pad, client.bottom - footer_height_ + UiPx(5, dpi_), client.right - pad,
                client.bottom - footer_height_ + UiPx(5, dpi_) + std::max(1, UiPx(1, dpi_))}, colors.rule);

  const float stroke = std::max(1.35f, UiPxF(1.55f, dpi_));
  const float ix = static_cast<float>(pad);
  const float iy = UiPxF(13.0f, dpi_);

  if (canvas.valid()) {
    GdiFlush();
    if (skin_ == UiSkin::Daylight) {
      canvas.FillRoundRect(ix - UiPxF(4.0f, dpi_), UiPxF(8.0f, dpi_),
                           ix + UiPxF(21.0f, dpi_), UiPxF(33.0f, dpi_),
                           UiPxF(7.5f, dpi_), colors.icon_background);
    }
    if (error_) {
      // Crisp anti-aliased alert circle with exclamation mark
      const float cx = ix + UiPxF(8.5f, dpi_), cy = iy + UiPxF(8.2f, dpi_), r = UiPxF(7.2f, dpi_);
      canvas.StrokeRoundRect(cx - r, cy - r, cx + r, cy + r, r, stroke * 0.95f, icon_color);
      canvas.DrawLine(cx, cy - UiPxF(3.8f, dpi_), cx, cy + UiPxF(0.6f, dpi_), stroke, icon_color);
      canvas.FillCircle(cx, cy + UiPxF(3.5f, dpi_), std::max(1.0f, UiPxF(1.05f, dpi_)), icon_color);
    } else if (uncertain_) {
      // Crisp anti-aliased caution triangle with exclamation mark
      const float cx = ix + UiPxF(8.5f, dpi_);
      const float top_y = iy + UiPxF(1.4f, dpi_), bot_y = iy + UiPxF(15.2f, dpi_), half_w = UiPxF(7.6f, dpi_);
      canvas.DrawLine(cx, top_y, cx - half_w, bot_y, stroke * 0.95f, icon_color);
      canvas.DrawLine(cx, top_y, cx + half_w, bot_y, stroke * 0.95f, icon_color);
      canvas.DrawLine(cx - half_w, bot_y, cx + half_w, bot_y, stroke * 0.95f, icon_color);
      canvas.DrawLine(cx, iy + UiPxF(6.2f, dpi_), cx, iy + UiPxF(10.0f, dpi_), stroke * 0.95f, icon_color);
      canvas.FillCircle(cx, iy + UiPxF(12.6f, dpi_), std::max(1.0f, UiPxF(1.0f, dpi_)), icon_color);
    } else if (phase_ == Phase::Pending && !text_.empty()) {
      const float x1 = ix + UiPxF(2.5f, dpi_), y1 = iy + UiPxF(8.2f, dpi_);
      const float x2 = ix + UiPxF(6.5f, dpi_), y2 = iy + UiPxF(12.2f, dpi_);
      const float x3 = ix + UiPxF(14.5f, dpi_), y3 = iy + UiPxF(3.8f, dpi_);
      canvas.DrawLine(x1, y1, x2, y2, stroke, icon_color);
      canvas.DrawLine(x2, y2, x3, y3, stroke, icon_color);
    } else if (phase_ == Phase::Finalizing || phase_ == Phase::Committing) {
      const float r = UiPxF(2.1f, dpi_);
      const float ty1 = iy + UiPxF(5.0f, dpi_), ty2 = iy + UiPxF(12.5f, dpi_);
      canvas.DrawLine(ix + UiPxF(1.0f, dpi_), ty1, ix + UiPxF(15.5f, dpi_), ty1, stroke * 0.9f, icon_color);
      canvas.DrawLine(ix + UiPxF(1.0f, dpi_), ty2, ix + UiPxF(15.5f, dpi_), ty2, stroke * 0.9f, icon_color);
      canvas.FillCircle(ix + UiPxF(5.5f, dpi_), ty1, r, icon_color);
      canvas.FillCircle(ix + UiPxF(11.5f, dpi_), ty2, r, icon_color);
    } else {
      // Smooth anti-aliased microphone icon
      const float cx = ix + UiPxF(8.5f, dpi_);
      canvas.StrokeRoundRect(cx - UiPxF(2.8f, dpi_), iy + UiPxF(0.8f, dpi_),
                             cx + UiPxF(2.8f, dpi_), iy + UiPxF(9.6f, dpi_),
                             UiPxF(2.8f, dpi_), stroke, icon_color);
      canvas.DrawLowerArc(cx, iy + UiPxF(7.8f, dpi_), UiPxF(5.6f, dpi_), stroke, icon_color);
      canvas.DrawLine(cx, iy + UiPxF(13.4f, dpi_), cx, iy + UiPxF(16.4f, dpi_), stroke, icon_color);
      canvas.DrawLine(cx - UiPxF(3.2f, dpi_), iy + UiPxF(16.4f, dpi_),
                      cx + UiPxF(3.2f, dpi_), iy + UiPxF(16.4f, dpi_), stroke, icon_color);
    }

    if (phase_ == Phase::Listening && !error_) {
      draw_meter();
    } else {
      const float dot_r = UiPxF(3.0f, dpi_);
      const float dot_cx = static_cast<float>(client.right - pad) - dot_r;
      const float dot_cy = UiPxF(21.0f, dpi_);
      if (skin_ == UiSkin::Titanium) {
        canvas.FillRoundRect(dot_cx - dot_r, dot_cy - dot_r, dot_cx + dot_r, dot_cy + dot_r,
                             UiPxF(1.2f, dpi_), icon_color);
      } else {
        canvas.FillCircle(dot_cx, dot_cy, dot_r, icon_color);
      }
    }

    if (ScrollLimit() > 0) {
      const auto thumb = ScrollThumb();
      canvas.FillRoundRect(static_cast<float>(thumb.left), static_cast<float>(thumb.top),
                           static_cast<float>(thumb.right), static_cast<float>(thumb.bottom),
                           UiPxF(2.0f, dpi_), colors.secondary);
    }

    for (std::size_t i = 0; i < chips_.size(); ++i) {
      const auto& chip = chips_[i];
      const bool hovered = static_cast<int>(i) == hover_chip_;
      const COLORREF bg = hovered ? colors.selected : colors.hover;
      const COLORREF edge = hovered ? colors.accent : colors.rule;
      canvas.FillRoundRect(static_cast<float>(chip.rect.left), static_cast<float>(chip.rect.top),
                           static_cast<float>(chip.rect.right), static_cast<float>(chip.rect.bottom),
                           UiPxF(5.0f, dpi_), bg, true, edge, std::max(1.0f, UiPxF(1.0f, dpi_)));
    }
  }

  auto old = SelectObject(dc, font_status_);
  SetTextColor(dc, (error_ || uncertain_ || limit_warn) ? icon_color : colors.secondary);
  const auto status = StatusText();
  const int right_reserve = phase_ == Phase::Listening && !error_ ? UiPx(28, dpi_) : UiPx(14, dpi_);
  RECT top{pad + UiPx(28, dpi_), UiPx(11, dpi_), client.right - pad - right_reserve, UiPx(33, dpi_)};
  DrawTextW(dc, status.c_str(), -1, &top, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(dc, old);

  const int saved = SaveDC(dc);
  RECT body{pad, UiPx(44, dpi_), client.right - pad, client.bottom - footer_height_};
  IntersectClipRect(dc, body.left, body.top, body.right, body.bottom);
  body.top -= scroll_;
  body.bottom = body.top + content_height_;
  SelectObject(dc, font_body_);
  SetTextColor(dc, text_.empty() ? colors.secondary : colors.text);
  const auto display = DisplayText();
  DrawTextW(dc, display.c_str(), static_cast<int>(display.size()), &body, DT_WORDBREAK | DT_NOPREFIX);
  RestoreDC(dc, saved);

  if (has_footer) {
    old = SelectObject(dc, font_hint_);
    SetTextColor(dc, colors.secondary);
    const int chips_reserve = !chips_.empty() ? (client.right - pad - chips_.back().rect.left + UiPx(6, dpi_)) : 0;
    if (!hint.empty()) {
      RECT footer{pad, client.bottom - footer_height_ + UiPx(11, dpi_),
                  client.right - pad - chips_reserve, client.bottom - UiPx(ScrollLimit() > 0 ? 28 : 8, dpi_)};
      DrawTextW(dc, hint.c_str(), -1, &footer, DT_WORDBREAK | DT_NOPREFIX);
    }
    for (std::size_t i = 0; i < chips_.size(); ++i) {
      RECT chip_text = chips_[i].rect;
      const bool hovered = static_cast<int>(i) == hover_chip_;
      SetTextColor(dc, hovered ? colors.selected_text : colors.text);
      DrawTextW(dc, chips_[i].label.c_str(), -1, &chip_text, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    }
    if (ScrollLimit() > 0) {
      SetTextColor(dc, colors.secondary);
      RECT scroll_hint{pad, client.bottom - UiPx(26, dpi_), client.right - pad, client.bottom - UiPx(8, dpi_)};
      DrawTextW(dc, scroll_ == ScrollLimit() ? L"已到末尾" : L"滚轮查看全文", -1, &scroll_hint,
                DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    SelectObject(dc, old);
  }
  backbuffer_clean_ = true;
}

LRESULT CALLBACK ConfirmBox::Proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
  auto* self = reinterpret_cast<ConfirmBox*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    self = static_cast<ConfirmBox*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->hwnd_.store(hwnd, std::memory_order_release);
  }
  if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
  if (self != nullptr) {
    if (message == UiSkinChangedMessage()) { self->SetSkin(UiCurrentSkin()); return 0; }
    if (message == WM_PAINT) { self->Paint(); return 0; }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_DPICHANGED) {
      self->dpi_ = HIWORD(wp);
      self->held_height_ = 0;
      self->shrink_deadline_ = 0;
      self->backbuffer_clean_ = false;
      if (IsWindowVisible(hwnd)) self->Layout();
      if (self->hook_) self->hook_(hwnd, message, wp, lp, self->hook_self_);
      return 0;
    }
    if (message == WM_DISPLAYCHANGE) {
      self->held_height_ = 0;
      self->shrink_deadline_ = 0;
      self->backbuffer_clean_ = false;
      if (IsWindowVisible(hwnd)) self->Layout();
      if (self->hook_) self->hook_(hwnd, message, wp, lp, self->hook_self_);
      return 0;
    }
    if (message == WM_SETTINGCHANGE || message == WM_THEMECHANGED) {
      const auto colors = UiPalette(self->skin_);
      self->dwm_chrome_ = UiApplyDwmChrome(hwnd, colors);
      UiRoundWindow(hwnd, self->dpi_, colors.radius, &colors);
      self->backbuffer_clean_ = false;
      InvalidateRect(hwnd, nullptr, FALSE);
      if (self->hook_) self->hook_(hwnd, message, wp, lp, self->hook_self_);
      return 0;
    }
    if (message == WM_MOUSEWHEEL) {
      self->Scroll(self->scroll_ - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA * self->line_height_ * 3);
      return 0;
    }
    if (message == WM_LBUTTONDOWN && self->ScrollLimit() > 0) {
      RECT client{}; GetClientRect(hwnd, &client);
      const POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      const auto thumb = self->ScrollThumb();
      if (point.x >= client.right - UiPx(16, self->dpi_) && point.y >= UiPx(44, self->dpi_) &&
          point.y < client.bottom - self->footer_height_) {
        if (point.y >= thumb.top && point.y < thumb.bottom) {
          self->dragging_scroll_ = true; self->drag_y_ = point.y; self->drag_scroll_ = self->scroll_; SetCapture(hwnd);
        } else self->Scroll(self->scroll_ + (point.y < thumb.top ? -1 : 1) * self->viewport_height_);
        return 0;
      }
    }
    if (message == WM_MOUSEMOVE) {
      if (self->dragging_scroll_) {
        const auto thumb = self->ScrollThumb();
        const int travel = self->viewport_height_ - (thumb.bottom - thumb.top);
        self->Scroll(self->drag_scroll_ + MulDiv(GET_Y_LPARAM(lp) - self->drag_y_, self->ScrollLimit(), std::max(1, travel)));
        return 0;
      }
      const int hit = self->HitChip(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
      if (hit != self->hover_chip_) {
        self->hover_chip_ = hit;
        self->backbuffer_clean_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      if (!self->chips_.empty()) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
      }
      return 0;
    }
    if (message == WM_MOUSELEAVE) {
      if (self->hover_chip_ != -1) {
        self->hover_chip_ = -1;
        self->backbuffer_clean_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    if (message == WM_LBUTTONUP) {
      if (self->dragging_scroll_) {
        self->dragging_scroll_ = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
      }
      const int hit = self->HitChip(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
      if (hit >= 0 && hit < static_cast<int>(self->chips_.size()) && self->action_handler_) {
        self->action_handler_(self->action_user_, self->chips_[hit].action);
        return 0;
      }
    }
    if (message == WM_CAPTURECHANGED) self->dragging_scroll_ = false;
    if (message == WM_VSCROLL) {
      int next = self->scroll_;
      switch (LOWORD(wp)) {
        case SB_LINEUP: next -= self->line_height_; break;
        case SB_LINEDOWN: next += self->line_height_; break;
        case SB_PAGEUP: next -= self->viewport_height_; break;
        case SB_PAGEDOWN: next += self->viewport_height_; break;
        case SB_TOP: next = 0; break;
        case SB_BOTTOM: next = self->content_height_; break;
      }
      self->Scroll(next); return 0;
    }
    if (message == WM_NCDESTROY) self->hwnd_.store(nullptr, std::memory_order_release);
    if (self->hook_ != nullptr && message != WM_NCCREATE) return self->hook_(hwnd, message, wp, lp, self->hook_self_);
  }
  return DefWindowProcW(hwnd, message, wp, lp);
}
