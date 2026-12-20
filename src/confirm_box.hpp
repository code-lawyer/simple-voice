#pragma once

#include "place.hpp"
#include "session.hpp"
#include "settings.hpp"
#include "ui_theme.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string>
#include <algorithm>
#include <atomic>
#include <vector>

class ConfirmBox {
 public:
  using Hook = LRESULT (*)(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam, void* self);
  using ActionHandler = void (*)(void* user, int action);
  enum Action { ActionEdit = 0, ActionCopy = 1, ActionRestore = 2 };

  ~ConfirmBox();
  bool Create(HINSTANCE instance, Hook hook, void* self);
  void ShowText(const std::string& utf8, Rect caret, Rect window_client,
                Phase phase = Phase::Pending, bool error = false, bool uncertain = false,
                bool editable_error = false);
  void Hide();
  void SetSkin(UiSkin skin);
  void SetActivity(std::wstring activity);
  void SetRecordingProgress(int seconds);
  void SetAudioLevel(int level);
  void SetCanRestore(bool can_restore);
  void ShowNotice(std::wstring notice, ULONGLONG duration_ms = 1600);
  void SetActionHandler(ActionHandler handler, void* user) {
    action_handler_ = handler;
    action_user_ = user;
  }
  UiSkin skin() const { return skin_; }
  HWND hwnd() const { return hwnd_.load(std::memory_order_acquire); }
  std::wstring StatusText() const;
  std::wstring HintText() const;
  int ScrollPosition() const { return scroll_; }
  int ScrollLimit() const { return std::max(0, content_height_ - viewport_height_); }

 private:
  struct Chip {
    int action = 0;
    std::wstring label;
    RECT rect{};
  };

  std::atomic<HWND> hwnd_{nullptr};
  Hook hook_ = nullptr;
  void* hook_self_ = nullptr;
  ActionHandler action_handler_ = nullptr;
  void* action_user_ = nullptr;
  std::wstring text_;
  std::wstring activity_;
  std::wstring notice_;
  ULONGLONG notice_until_ = 0;
  Phase phase_ = Phase::Pending;
  int recording_seconds_ = 0;
  int audio_level_ = 0;
  float smoothed_level_ = 0.0f;
  bool can_restore_ = false;
  bool error_ = false;
  bool editable_error_ = false;
  bool uncertain_ = false;
  UINT dpi_ = 96;
  UINT font_dpi_ = 0;
  HFONT font_body_ = nullptr;
  HFONT font_status_ = nullptr;
  HFONT font_hint_ = nullptr;
  UiCachedDib backbuffer_;
  bool backbuffer_clean_ = false;
  int held_height_ = 0;
  ULONGLONG shrink_deadline_ = 0;
  ULONGLONG last_accessible_ms_ = 0;
  Rect caret_{};
  Rect window_{};
  int scroll_ = 0;
  int content_height_ = 0;
  int viewport_height_ = 0;
  int footer_height_ = 34;
  int line_height_ = 1;
  bool follow_end_ = true;
  bool dragging_scroll_ = false;
  int drag_y_ = 0;
  int drag_scroll_ = 0;
  int hover_chip_ = -1;
  std::vector<Chip> chips_;
  std::wstring accessible_text_;
  UiSkin skin_ = UiSkin::Titanium;
  bool skin_loaded_ = false;
  bool dwm_chrome_ = false;

  void EnsureFonts();
  void ReleaseFonts();
  RECT MeterRect(int width) const;
  std::wstring DisplayText() const;
  bool ShowInlineChips() const;
  void UpdateAccessibleName(bool force = false);
  void BuildChips(int width, int height);
  int HitChip(int x, int y) const;
  void Paint();
  void Layout();
  void Scroll(int position);
  RECT ScrollThumb() const;
  static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
};
