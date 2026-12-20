#include "sherpa_recognizer.hpp"
#include "recording.hpp"

#include "recognition_text.hpp"
#include "inference_client.hpp"
#include "smart_correction.hpp"
#include "audio_segments.hpp"
#include "utf8.hpp"
#include "windows_paths.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <thread>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <stdexcept>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#if VOICEIME_HAS_SHERPA
#include "sherpa-onnx/c-api/c-api.h"
#endif

namespace {

void Missing(const std::string& path) { std::fprintf(stderr, "missing models: %s\n", path.c_str()); }

#if VOICEIME_HAS_SHERPA

template <typename T>
T LoadFn(HMODULE module, const char* name) {
  return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

struct SherpaApi {
  HMODULE module = nullptr;
  const SherpaOnnxOnlineRecognizer* (*create_online)(const SherpaOnnxOnlineRecognizerConfig*) = nullptr;
  void (*destroy_online)(const SherpaOnnxOnlineRecognizer*) = nullptr;
  const SherpaOnnxOnlineStream* (*create_online_stream)(const SherpaOnnxOnlineRecognizer*) = nullptr;
  void (*destroy_online_stream)(const SherpaOnnxOnlineStream*) = nullptr;
  void (*accept_online)(const SherpaOnnxOnlineStream*, int32_t, const float*, int32_t) = nullptr;
  int32_t (*online_ready)(const SherpaOnnxOnlineRecognizer*, const SherpaOnnxOnlineStream*) = nullptr;
  void (*decode_online)(const SherpaOnnxOnlineRecognizer*, const SherpaOnnxOnlineStream*) = nullptr;
  const SherpaOnnxOnlineRecognizerResult* (*online_result)(const SherpaOnnxOnlineRecognizer*,
                                                           const SherpaOnnxOnlineStream*) = nullptr;
  void (*destroy_online_result)(const SherpaOnnxOnlineRecognizerResult*) = nullptr;
  const SherpaOnnxOfflineRecognizer* (*create_offline)(const SherpaOnnxOfflineRecognizerConfig*) = nullptr;
  void (*destroy_offline)(const SherpaOnnxOfflineRecognizer*) = nullptr;
  const SherpaOnnxOfflineStream* (*create_offline_stream)(const SherpaOnnxOfflineRecognizer*) = nullptr;
  void (*destroy_offline_stream)(const SherpaOnnxOfflineStream*) = nullptr;
  decltype(&SherpaOnnxOfflineStreamSetOption) set_offline_option = nullptr;
  void (*accept_offline)(const SherpaOnnxOfflineStream*, int32_t, const float*, int32_t) = nullptr;
  void (*decode_offline)(const SherpaOnnxOfflineRecognizer*, const SherpaOnnxOfflineStream*) = nullptr;
  const SherpaOnnxOfflineRecognizerResult* (*offline_result)(const SherpaOnnxOfflineStream*) = nullptr;
  void (*destroy_offline_result)(const SherpaOnnxOfflineRecognizerResult*) = nullptr;
  const SherpaOnnxOfflinePunctuation* (*create_punct)(const SherpaOnnxOfflinePunctuationConfig*) = nullptr;
  void (*destroy_punct)(const SherpaOnnxOfflinePunctuation*) = nullptr;
  const char* (*add_punct)(const SherpaOnnxOfflinePunctuation*, const char*) = nullptr;
  void (*free_punct)(const char*) = nullptr;
};

HMODULE LoadSherpaDll(const std::wstring& path) {
  if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return nullptr;
  std::error_code ec;
  const auto full=std::filesystem::absolute(path,ec);
  if(ec) return nullptr;
  // System32 ships an older onnxruntime.dll. Load from the DLL's own directory
  // so v2.0.1 gets the runtime that was packaged with it.
  return LoadLibraryExW(full.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
}

bool Bind(SherpaApi& api) {
  const auto exe_dir=ExecutableDirectory();
  if(exe_dir.empty()) return false;
  const std::wstring sdk =
      L"third_party\\sherpa-onnx\\sherpa-onnx-v2.0.1-win-x64-shared-MD-Release\\lib\\sherpa-onnx-c-api.dll";
  const std::wstring candidates[] = {
      exe_dir + L"\\sherpa-onnx-c-api.dll",
      sdk,
      exe_dir + L"\\..\\" + sdk,
  };
  for (const std::wstring& path : candidates) {
    api.module = LoadSherpaDll(path);
    if (api.module != nullptr) break;
  }
  if (api.module == nullptr) {
    Missing("sherpa-onnx-c-api.dll");
    return false;
  }
#define BIND(field, name)                                          \
  api.field = LoadFn<decltype(api.field)>(api.module, name);      \
  if (api.field == nullptr) {                                      \
    Missing(name);                                                 \
    return false;                                                  \
  }
  BIND(create_online, "SherpaOnnxCreateOnlineRecognizer");
  BIND(destroy_online, "SherpaOnnxDestroyOnlineRecognizer");
  BIND(create_online_stream, "SherpaOnnxCreateOnlineStream");
  BIND(destroy_online_stream, "SherpaOnnxDestroyOnlineStream");
  BIND(accept_online, "SherpaOnnxOnlineStreamAcceptWaveform");
  BIND(online_ready, "SherpaOnnxIsOnlineStreamReady");
  BIND(decode_online, "SherpaOnnxDecodeOnlineStream");
  BIND(online_result, "SherpaOnnxGetOnlineStreamResult");
  BIND(destroy_online_result, "SherpaOnnxDestroyOnlineRecognizerResult");
  BIND(create_offline, "SherpaOnnxCreateOfflineRecognizer");
  BIND(destroy_offline, "SherpaOnnxDestroyOfflineRecognizer");
  BIND(create_offline_stream, "SherpaOnnxCreateOfflineStream");
  BIND(destroy_offline_stream, "SherpaOnnxDestroyOfflineStream");
  BIND(set_offline_option, "SherpaOnnxOfflineStreamSetOption");
  BIND(accept_offline, "SherpaOnnxAcceptWaveformOffline");
  BIND(decode_offline, "SherpaOnnxDecodeOfflineStream");
  BIND(offline_result, "SherpaOnnxGetOfflineStreamResult");
  BIND(destroy_offline_result, "SherpaOnnxDestroyOfflineRecognizerResult");
  BIND(create_punct, "SherpaOnnxCreateOfflinePunctuation");
  BIND(destroy_punct, "SherpaOnnxDestroyOfflinePunctuation");
  BIND(add_punct, "SherpaOfflinePunctuationAddPunct");
  BIND(free_punct, "SherpaOfflinePunctuationFreeText");
#undef BIND
  return true;
}

void ToFloat(const std::int16_t* samples, std::size_t count,std::vector<float>& out) {
  out.resize(count);
  for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<float>(samples[i]) / 32768.0f;
}

template <typename Stream, typename Accept>
void Feed(Accept accept, const Stream* stream, const float* samples, std::size_t count) {
  std::size_t offset = 0;
  while (offset < count) {
    const std::size_t chunk = std::min<std::size_t>(count - offset, static_cast<std::size_t>(16000 * 30));
    accept(stream, 16000, samples + offset, static_cast<int32_t>(chunk));
    offset += chunk;
  }
}

void AppendSegmentText(std::string& out, const std::string& segment) {
  if (segment.empty()) return;
  if (!out.empty() && static_cast<unsigned char>(out.back()) < 128 &&
      static_cast<unsigned char>(segment.front()) < 128 && out.back() != ' ' && segment.front() != ' ') {
    out += ' ';
  }
  out += segment;
}

// Qwen3-ASR treats every live preview chunk as a complete utterance and appends
// a terminal full stop. Strip that tentative period while speech is ongoing.
std::string StripLiveTrailingPeriod(const std::string& utf8) {
  std::string out = utf8;
  while (!out.empty() && out.back() == ' ') out.pop_back();
  static constexpr const char kCnPeriod[] = "\xE3\x80\x82"; // "。"
  if (out.size() >= 3 && out.compare(out.size() - 3, 3, kCnPeriod) == 0) {
    out.resize(out.size() - 3);
  } else if (!out.empty() && out.back() == '.' && (out.size() < 2 || out[out.size() - 2] != '.')) {
    out.pop_back();
  }
  return out;
}

// Trim a short duplicate seam (e.g. 1-6 matching chars) when appending fresh
// Zipformer syllables after a GPU Qwen3-ASR live snapshot. Case-insensitive for
// ASCII so ALL-CAPS Zipformer English merges cleanly with cased Qwen3 output.
std::string StripSeamOverlap(const std::string& base_utf8, const std::string& tail_utf8) {
  if (base_utf8.empty() || tail_utf8.empty()) return tail_utf8;
  const auto base_w = Utf8ToWide(base_utf8);
  const auto tail_w = Utf8ToWide(tail_utf8);
  auto is_punct = [](wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'，' || c == L'。' || c == L'、' ||
           c == L'！' || c == L'？' || c == L',' || c == L'.' || c == L'!' || c == L'?';
  };
  auto fold = [](wchar_t c) -> wchar_t {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
  };
  std::wstring base_clean;
  for (auto it = base_w.rbegin(); it != base_w.rend() && base_clean.size() < 8; ++it) {
    if (!is_punct(*it)) base_clean.push_back(fold(*it));
  }
  std::reverse(base_clean.begin(), base_clean.end());
  size_t tail_start = 0;
  while (tail_start < tail_w.size() && is_punct(tail_w[tail_start])) ++tail_start;
  const std::wstring_view tail_view(tail_w.data() + tail_start, tail_w.size() - tail_start);
  const size_t max_k = std::min<size_t>({base_clean.size(), tail_view.size(), 6});
  for (size_t k = max_k; k >= 1; --k) {
    if (k < tail_view.size() && tail_view[k] >= 0xDC00 && tail_view[k] <= 0xDFFF) continue;
    bool match = true;
    for (size_t i = 0; i < k; ++i) {
      if (base_clean[base_clean.size() - k + i] != fold(tail_view[i])) {
        match = false;
        break;
      }
    }
    if (match) return WideToUtf8(std::wstring(tail_view.substr(k)));
  }
  return tail_utf8;
}

std::string CleanStreamToken(const char* raw) {
  if (!raw || !*raw) return {};
  std::string s(raw);
  // SentencePiece word boundary U+2581 ("▁") -> ASCII space
  static constexpr const char kSp[] = "\xE2\x96\x81";
  for (size_t pos = 0; (pos = s.find(kSp, pos)) != std::string::npos;) {
    s.replace(pos, 3, " ");
    pos += 1;
  }
  return s;
}

class SherpaRecognizer : public Recognizer {
  struct OfflineJob {
    std::vector<std::int16_t> pcm;
    std::string text;
    std::string provisional_text;
    bool try_gpu = false, gpu = false;
    bool live_preview = false;
    ULONGLONG decode_ms = 0;
    std::size_t padding = 0;
    std::size_t snap_samples = 0, snap_stream_len = 0, snap_last_sound = 0;
    float snap_end_sec = 0.0f;
    std::uint64_t segment_epoch = 0;
    std::atomic<bool> aborted{false};
    bool ready = false, retry_short = false, recovered = false, mandarin = false;
  };
  using Job = std::shared_ptr<OfflineJob>;

 public:
  SherpaRecognizer(const ModelFiles& files, std::function<void(bool)> final_loaded,
                   const std::filesystem::path& models, bool built_in, bool smart_correction)
      : model_(files.model),
        qwen_(files.model == SpeechModel::Qwen3),
        pause_precompute_(files.model == SpeechModel::Qwen3 || files.model == SpeechModel::SenseVoice),
        smart_correction_(smart_correction),
        split_silence_(files.model == SpeechModel::Qwen3 ? kRecordingSampleRate * 6 / 5 : SpeechPause::split_silence),
        pause_(split_silence_) {
    streaming_model_ = files.stream_encoder;
    streaming_decoder_ = files.stream_decoder;
    streaming_joiner_ = files.stream_joiner;
    streaming_tokens_ = files.stream_tokens;
    final_model_ = files.final_model;
    final_tokens_ = files.final_tokens;
    final_encoder_ = files.final_encoder;
    final_decoder_ = files.final_decoder;
    punct_model_ = files.punctuation;
    hotwords_ = files.hotwords;
    if (!Bind(api_)) return;

    SherpaOnnxOnlineRecognizerConfig online{};
    std::memset(&online, 0, sizeof(online));
    online.feat_config.sample_rate = 16000;
    online.feat_config.feature_dim = 80;
    online.model_config.transducer.encoder = streaming_model_.c_str();
    online.model_config.transducer.decoder = streaming_decoder_.c_str();
    online.model_config.transducer.joiner = streaming_joiner_.c_str();
    online.model_config.tokens = streaming_tokens_.c_str();
    online.model_config.model_type = "zipformer";
    // Single 2-thread online stream cuts CPU usage by ~3.5x and peak packet stalls
    // by >2x compared to 3 staggered 1-thread streams, while GPU Qwen3 rolling live
    // preview provides high-accuracy refinement on screen every ~650 ms.
    online.model_config.num_threads = 2;
    online.model_config.provider = "cpu";
    online.decoding_method = "greedy_search";
    online.enable_endpoint = 0;
    online_ = api_.create_online(&online);
    if (online_ == nullptr) {
      Missing(streaming_model_);
      return;
    }
    online_stream_ = api_.create_online_stream(online_);
    if (online_stream_ == nullptr) {
      Missing(streaming_model_);
      return;
    }
    ready_ = true;
    decode_thread_ = std::thread([this, models, built_in, notify = std::move(final_loaded)] {
      bool ok = false;
      if (qwen_ && built_in) {
        gpu_.Start(models, hotwords_);
        // Wait briefly for the discrete GPU accelerator (1.7B, or automatic 0.6B fallback)
        // to verify. When GPU is ready, skip eagerly loading the 941 MB CPU ONNX fallback
        // (saving ~1 GB RAM and ~5 s startup); it loads lazily only if GPU fails.
        const auto deadline = GetTickCount64() + 45000;
        while (!stopping_.load(std::memory_order_acquire) && GetTickCount64() < deadline) {
          if (gpu_.Ready()) { ok = true; break; }
          if (gpu_.Status() != "warming") break;
          Sleep(20);
        }
        if (!ok && !stopping_.load(std::memory_order_acquire)) {
          try { ok = LoadFinalModel(); } catch (...) {}
        }
      } else {
        try { ok = LoadFinalModel(); } catch (...) {}
      }
      if (notify && !stopping_.load(std::memory_order_acquire)) notify(ok);
      if (ok && smart_correction_ && !stopping_.load(std::memory_order_acquire)) polish_.Start(models, hotwords_);
      {
        std::lock_guard<std::mutex> lock(mu_);
        final_ready_ = ok;
        final_load_done_ = true;
      }
      work_.notify_all();
      if (ok) DecodeLoop();
    });
  }

 private:
  bool LoadFinalModel() {
    if (offline_ != nullptr) return true;
    std::string provider = "cpu";
    if (qwen_) {
      const auto directory = ExecutableDirectory();
      if (!directory.empty()) {
        const auto config = std::filesystem::path(directory) / L"qwen-cpu.conf";
        std::error_code ec;
        if (std::filesystem::is_regular_file(config, ec)) {
          provider += std::filesystem::equivalent(config.filename(), config, ec)
                          ? ":qwen-cpu.conf"
                          : ":" + WideToUtf8(config.wstring());
        }
      }
    }
    SherpaOnnxOfflineRecognizerConfig offline{};
    std::memset(&offline, 0, sizeof(offline));
    offline.feat_config.sample_rate = 16000;
    offline.feat_config.feature_dim = 80;
    if (model_ == SpeechModel::ChineseLegacy) {
      offline.model_config.zipformer_ctc.model = final_model_.c_str();
      offline.model_config.tokens = final_tokens_.c_str();
    } else if (model_ == SpeechModel::SenseVoice) {
      offline.model_config.sense_voice.model = final_model_.c_str();
      offline.model_config.sense_voice.language = "auto";
      offline.model_config.sense_voice.use_itn = 1;
      offline.model_config.tokens = final_tokens_.c_str();
    } else if (model_ == SpeechModel::Whisper) {
      auto& w = offline.model_config.whisper;
      w.encoder = final_encoder_.c_str();
      w.decoder = final_decoder_.c_str();
      w.language = "";
      w.task = "transcribe";
      w.tail_paddings = -1;
      offline.model_config.tokens = final_tokens_.c_str();
    } else {
      auto& q = offline.model_config.qwen3_asr;
      q.conv_frontend = final_model_.c_str();
      q.encoder = final_encoder_.c_str();
      q.decoder = final_decoder_.c_str();
      q.tokenizer = final_tokens_.c_str();
      q.max_total_len = 1024;
      q.max_new_tokens = 512;
      q.temperature = 1e-6f;
      q.top_p = 0.8f;
      q.seed = 42;
      q.hotwords = hotwords_.c_str();
    }
    offline.model_config.num_threads = qwen_ && std::thread::hardware_concurrency() >= 8 ? 4 : 2;
    offline.model_config.provider = provider.c_str();
    offline.decoding_method = "greedy_search";
    offline_ = api_.create_offline(&offline);
    if (offline_ == nullptr) {
      Missing(final_model_);
      return false;
    }

    // Qwen already returns punctuation. Only legacy CTC uses the separate punctuator.
    if (!punct_model_.empty() && punct_ == nullptr) {
      SherpaOnnxOfflinePunctuationConfig punct{};
      punct.model.ct_transformer = punct_model_.c_str();
      punct.model.num_threads = 1;
      punct.model.provider = "cpu";
      punct_ = api_.create_punct(&punct);
      if (punct_ == nullptr) {
        Missing(punct_model_);
        return false;
      }
    }
    return true;
  }

  bool EnsureCpuOffline() {
    if (offline_ != nullptr) return true;
    try { return LoadFinalModel(); } catch (...) { return false; }
  }

 public:
  ~SherpaRecognizer() override {
    {
      std::lock_guard<std::mutex> lock(mu_);
      stopping_.store(true, std::memory_order_release);
      if (active_live_job_) active_live_job_->aborted.store(true, std::memory_order_release);
      chunks_.clear();
    }
    polish_cancelled_.store(true, std::memory_order_release);
    gpu_.CancelInFlight();
    polish_.CancelInFlight();
    work_.notify_all();
    if (decode_thread_.joinable()) decode_thread_.join();
    if (online_stream_ != nullptr && api_.destroy_online_stream != nullptr) api_.destroy_online_stream(online_stream_);
    if (online_ != nullptr && api_.destroy_online != nullptr) api_.destroy_online(online_);
    if (offline_ != nullptr && api_.destroy_offline != nullptr) api_.destroy_offline(offline_);
    if (punct_ != nullptr && api_.destroy_punct != nullptr) api_.destroy_punct(punct_);
    if (api_.module != nullptr) FreeLibrary(api_.module);
  }

  bool ready() const { return ready_; }
  bool WaitFinalLoad() {
    std::unique_lock<std::mutex> lock(mu_);
    work_.wait(lock, [this] { return final_load_done_; });
    return final_ready_;
  }
  bool FinalReady() const override {
    std::lock_guard<std::mutex> lock(mu_);
    return final_ready_;
  }

  bool AcceptAudio(const std::int16_t* samples, std::size_t count) override {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ready_ || finalizing_ || samples == nullptr || count == 0) return false;
    if (!FitsRecording(received_, count)) throw std::runtime_error("录音已达到 10 分钟上限。");
    if (!received_ && final_load_done_) {
      use_gpu_ = gpu_.BeginUtterance();
      if (use_gpu_) gpu_.PrimeAfterIdle();
      use_polish_ = polish_.BeginUtterance() || polish_.Draining();
    }
    received_ += count;
    samples_.insert(samples_.end(), samples, samples + count);
    ToFloat(samples, count, stream_wave_);
    Feed(api_.accept_online, online_stream_, stream_wave_.data(), stream_wave_.size());
    const std::string raw = ReadDraft(online_stream_);
    if (!raw.empty()) {
      const auto wide = Utf8ToWide(raw);
      if (wide != stream_text_) stream_text_ = wide;
    }
    PrepareSegments();
    ComposePartialLocked();
    const bool changed = partial_dirty_;
    partial_dirty_ = false;
    return changed;
  }

  std::string Partial() const override {
    std::lock_guard<std::mutex> lock(mu_);
    return partial_;
  }

  std::string Finalize(bool complete_capture) override {
    return FinalizeCore(complete_capture, true);
  }

  std::string FinalizeSpeech(bool complete_capture) override {
    return FinalizeCore(complete_capture, false);
  }

  std::string PolishLast(bool* changed) override {
    if (changed) *changed = false;
    std::string source;
    bool can_run = false;
    {
      std::lock_guard<std::mutex> lock(mu_);
      source = pending_polish_text_;
      if (!smart_correction_ || !pending_polish_eligible_ || source.empty() ||
          polish_cancelled_.load(std::memory_order_acquire) || !MayChangeTranscript(source)) {
        return partial_;
      }
      can_run = use_polish_ || polish_.BeginUtterance() || polish_.Draining();
    }
    std::string outcome = "unavailable";
    ULONGLONG correction_ms = 0;
    std::string result = source;
    if (can_run && !polish_cancelled_.load(std::memory_order_acquire)) {
      const auto start = GetTickCount64();
      try {
        result = polish_.Correct(source, outcome, nullptr, 1500, &polish_cancelled_);
      } catch (...) {
        outcome = "failed";
        result = source;
      }
      correction_ms = GetTickCount64() - start;
    } else if (polish_cancelled_.load(std::memory_order_acquire)) {
      outcome = "cancelled";
    } else {
      outcome = polish_.Status();
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (source != pending_polish_text_) return partial_;
    const bool improved = (outcome == "accepted") && !result.empty() && result != source;
    if (changed) *changed = improved;
    if (improved) partial_ = result;
    diagnostics_ = "asr=" + std::to_string(last_accelerated_) + "/" + std::to_string(last_segments_) +
                   " gpu=" + gpu_.Status() + " decode_ms=" + std::to_string(last_decode_ms_) +
                   " polish=" + polish_.Status() + " result=" + outcome +
                   " correction_ms=" + std::to_string(correction_ms);
    return partial_;
  }

  void CancelPolish() override {
    polish_cancelled_.store(true, std::memory_order_release);
    polish_.CancelInFlight();
  }

  void Reset() override {
    polish_cancelled_.store(true, std::memory_order_release);
    polish_.CancelInFlight();
    std::unique_lock<std::mutex> lock(mu_);
    if (active_live_job_) active_live_job_->aborted.store(true, std::memory_order_release);
    if (decoding_) gpu_.CancelInFlight();
    DropCandidate();
    DropLivePreview();
    work_.wait(lock, [this] { return stopping_.load(std::memory_order_acquire) || (final_load_done_ && !final_ready_) || (!decoding_ && chunks_.empty()); });
    if (final_load_done_ && !final_ready_) throw std::runtime_error("定稿模型加载失败，请重新准备。");
    if (ready_ && received_) {
      const auto* next = api_.create_online_stream(online_);
      if (!next) throw std::runtime_error("无法创建新的语音草稿，请重新准备模型。");
      api_.destroy_online_stream(online_stream_);
      online_stream_ = next;
    }
    samples_.clear();
    stream_text_.clear();
    stream_tokens_.clear();
    seg_stream_start_ = 0;
    seg_start_sec_ = 0.0f;
    last_live_done_ms_ = 0;
    last_live_dur_ms_ = 0;
    partial_.clear();
    partial_dirty_ = false;
    pending_polish_text_.clear();
    pending_polish_eligible_ = false;
    polish_cancelled_.store(false, std::memory_order_release);
    warning_.clear();
    original_.clear();
    diagnostics_.clear();
    committed_.clear();
    received_ = 0;
    pause_ = SpeechPause(split_silence_);
    confirmed_speech_ = 0;
    forced_ = false;
    finalizing_ = false;
    decoded_ = false;
    ++segment_epoch_;
  }

  std::string Original() const override { std::lock_guard<std::mutex> lock(mu_); return original_; }
  std::string Diagnostics() const override { std::lock_guard<std::mutex> lock(mu_); return diagnostics_; }

  std::string TakeWarning() override {
    std::lock_guard<std::mutex> lock(mu_);
    std::string result;
    result.swap(warning_);
    return result;
  }

 private:
  void DropLivePreview() {
    live_gpu_text_.clear();
    live_gpu_samples_ = 0;
    live_gpu_last_sound_ = 0;
    live_gpu_stream_len_ = 0;
    live_gpu_end_sec_ = 0.0f;
    last_live_sound_ = 0;
    last_live_done_ms_ = 0;
    live_gpu_job_.reset();
    // Remove any queued (not yet running) live preview job.
    chunks_.erase(std::remove_if(chunks_.begin(), chunks_.end(),
                                 [](const Job& j) { return j && j->live_preview; }),
                  chunks_.end());
  }

  std::string StreamTailAfter(float cutoff_sec) const {
    if (stream_tokens_.empty()) return {};
    std::string tail;
    for (const auto& [ts, tok] : stream_tokens_) {
      if (ts > cutoff_sec) tail += tok;
    }
    while (!tail.empty() && tail.front() == ' ') tail.erase(tail.begin());
    return tail;
  }

  std::string ActiveSegmentDraftLocked() const {
    if (!live_gpu_text_.empty()) {
      std::string active = live_gpu_text_;
      std::string tail;
      if (!stream_tokens_.empty()) {
        tail = StreamTailAfter(live_gpu_end_sec_ + 0.04f);
      } else if (stream_text_.size() > live_gpu_stream_len_) {
        tail = WideToUtf8(stream_text_.substr(live_gpu_stream_len_));
      }
      tail = StripSeamOverlap(active, tail);
      if (!tail.empty()) AppendSegmentText(active, tail);
      return active;
    }
    if (!stream_tokens_.empty() && seg_start_sec_ > 0.0f) return StreamTailAfter(seg_start_sec_);
    if (stream_text_.size() > seg_stream_start_) return WideToUtf8(stream_text_.substr(seg_stream_start_));
    return {};
  }

  void ComposePartialLocked() {
    std::string out;
    for (const auto& job : committed_) {
      if (!job) continue;
      const std::string& seg = job->ready ? job->text : job->provisional_text;
      if (!seg.empty()) AppendSegmentText(out, seg);
    }
    AppendSegmentText(out, ActiveSegmentDraftLocked());
    if (!out.empty() && out != partial_) {
      partial_ = std::move(out);
      partial_dirty_ = true;
    }
  }

  std::string FinalizeCore(bool complete_capture, bool run_polish) {
    std::unique_lock<std::mutex> lock(mu_);
    if (!ready_ || !received_) { warning_ = "empty"; return {}; }
    if (finalizing_) return partial_;
    finalizing_ = true;
    pending_polish_eligible_ = false;
    polish_cancelled_.store(false, std::memory_order_release);
    if (!complete_capture) warning_ = kIncompleteCaptureWarning;
    // Drop queued live previews. If a live preview from the CURRENT epoch is
    // ALREADY in flight and covers every voiced sample in samples_, let it
    // finish and promote it instead of aborting and re-decoding from scratch.
    chunks_.erase(std::remove_if(chunks_.begin(), chunks_.end(),
                                 [](const Job& j) { return j && j->live_preview; }),
                  chunks_.end());
    if (decoding_ && live_job_active_) {
      const bool active_covers_all = active_live_epoch_ == segment_epoch_ &&
                                     active_live_snap_samples_ > 0 &&
                                     pause_.LastSound() <= active_live_snap_samples_ &&
                                     pause_.QuietSlice(samples_, active_live_snap_samples_);
      if (!active_covers_all) {
        if (active_live_job_) active_live_job_->aborted.store(true, std::memory_order_release);
        gpu_.CancelInFlight();
      }
      work_.wait(lock, [this] { return stopping_.load(std::memory_order_acquire) || !live_job_active_; });
    }
    if (pause_.PendingCut()) DropCandidate();

    // Zero-wait reuse: if the most recent GPU live preview already covers every
    // voiced frame in samples_ (only quiet frames arrived since), promote it!
    const bool reuse_live = live_gpu_job_ && live_gpu_job_->ready && !live_gpu_job_->text.empty() &&
                            live_gpu_samples_ > 0 && pause_.LastSound() <= live_gpu_samples_ &&
                            pause_.QuietSlice(samples_, live_gpu_samples_);
    if (reuse_live) {
      committed_.push_back(live_gpu_job_);
      samples_.clear();
      DropCandidate();
    } else {
      const auto preview_end = pause_precompute_ ? pause_.PreviewEnd() : 0;
      if (!candidate_ && preview_end && pause_.QuietRemainder(samples_)) {
        candidate_ = Schedule(preview_end, false, true);
        candidate_end_ = preview_end;
      }
      if (candidate_ && pause_.QuietRemainder(samples_)) {
        work_.wait(lock, [this] { return stopping_.load(std::memory_order_acquire) || candidate_->ready || (final_load_done_ && !final_ready_); });
        if (candidate_->ready && !candidate_->text.empty()) {
          committed_.push_back(std::move(candidate_));
          samples_.clear();
        }
      }
      DropCandidate();
      if (!samples_.empty() && !(pause_precompute_ && !committed_.empty() && pause_.OnlyQuiet(samples_))) {
        Commit(samples_.size(), qwen_ && received_ <= kRecordingSampleRate * 5 / 2);
      }
      samples_.clear();
    }
    work_.wait(lock, [this] { return stopping_.load(std::memory_order_acquire) || (final_load_done_ && (!final_ready_ || (!decoding_ && chunks_.empty()))); });
    if (!final_ready_) throw std::runtime_error("定稿模型加载失败，已保留当前草稿。");
    if (committed_.empty()) return {};

    std::string text;
    bool incomplete = false;
    for (const auto& job : committed_) {
      if (job->recovered && complete_capture) warning_ = kShortRetryWarning;
      if (job->text.empty()) { incomplete = true; continue; }
      AppendSegmentText(text, job->text);
    }
    if (forced_ && complete_capture) warning_ = "forced-split";
    if (incomplete) warning_ = "missing-segment";
    original_ = text;
    if (text.empty()) { warning_ = kDraftOnlyWarning; return partial_; }
    const char* punctuated = punct_ ? api_.add_punct(punct_, text.c_str()) : nullptr;
    if (punctuated != nullptr) {
      text = PreserveRecognizedContent(text, punctuated);
      api_.free_punct(punctuated);
    }
    ULONGLONG decode_ms = 0;
    std::size_t accelerated = 0;
    for (auto& job : committed_) {
      decode_ms += job->decode_ms;
      accelerated += job->gpu;
    }
    last_decode_ms_ = decode_ms;
    last_accelerated_ = accelerated;
    last_segments_ = committed_.size();
    pending_polish_text_ = text;

    std::string outcome = "ineligible";
    ULONGLONG correction_ms = 0;
    if (!smart_correction_) {
      outcome = "disabled";
    } else if (warning_.empty() && !MayChangeTranscript(text)) {
      outcome = "identity";
    } else if (warning_.empty()) {
      if (!run_polish) {
        pending_polish_eligible_ = true;
        outcome = "deferred";
      } else if (use_polish_ || polish_.BeginUtterance() || polish_.Draining()) {
        const auto start = GetTickCount64();
        lock.unlock();
        try { text = polish_.Correct(text, outcome, nullptr, 1500); }
        catch (...) { outcome = "failed"; }
        lock.lock();
        correction_ms = GetTickCount64() - start;
        if (outcome != "accepted" && outcome != "unchanged") warning_ = "uncorrected";
      } else {
        outcome = polish_.Status();
        warning_ = "uncorrected";
      }
    }
    diagnostics_ = "asr=" + std::to_string(accelerated) + "/" + std::to_string(committed_.size()) +
                   " gpu=" + gpu_.Status() + " decode_ms=" + std::to_string(decode_ms) +
                   " polish=" + polish_.Status() + " result=" + outcome +
                   " correction_ms=" + std::to_string(correction_ms);
    partial_ = text;
    return text;
  }

  std::string DecodeSegment(const std::vector<float>& wave, bool mandarin = false) {
    if (!EnsureCpuOffline()) return {};
    std::unique_ptr<const SherpaOnnxOfflineStream, decltype(api_.destroy_offline_stream)>
        stream(api_.create_offline_stream(offline_), api_.destroy_offline_stream);
    if (!stream) return {};
    if (mandarin) api_.set_offline_option(stream.get(), "language", "Chinese");
    Feed(api_.accept_offline, stream.get(), wave.data(), wave.size());
    api_.decode_offline(offline_, stream.get());
    std::unique_ptr<const SherpaOnnxOfflineRecognizerResult, decltype(api_.destroy_offline_result)>
        result(api_.offline_result(stream.get()), api_.destroy_offline_result);
    return result && result->text ? result->text : "";
  }

  std::string RetryShortWord(std::vector<float>& wave) {
    constexpr auto lead = kRecordingSampleRate * 80 / 1000;
    constexpr auto tail = kRecordingSampleRate * 160 / 1000;
    const auto length = wave.size();
    wave.resize(length + 2 * tail, 0.f);
    const auto first = DecodeSegment(wave);
    wave.resize(length);
    wave.insert(wave.begin(), lead, 0.f);
    wave.resize(lead + length + tail, 0.f);
    const auto second = DecodeSegment(wave);
    if (SameShortRecognition(first, second)) return first;
    if (first.empty() && second.empty()) return {};
    wave.resize(lead + length + 2 * tail, 0.f);
    const auto third = DecodeSegment(wave);
    if (SameShortRecognition(first, third)) return first;
    if (SameShortRecognition(second, third)) return second;
    return {};
  }

  Job Schedule(std::size_t count, bool retry_short = false, bool at_pause = false, bool live_preview = false) {
    auto job = std::make_shared<OfflineJob>();
    job->pcm.assign(samples_.begin(), samples_.begin() + count);
    if (at_pause) {
      const std::size_t desired = count < 2 * kRecordingSampleRate ? kRecordingSampleRate * 55 / 100 : SpeechPause::tail;
      job->padding = count < SpeechPause::segment_limit ? std::min(desired, SpeechPause::segment_limit - count) : 0;
    }
    job->retry_short = retry_short;
    job->live_preview = live_preview;
    job->snap_samples = count;
    job->snap_stream_len = stream_text_.size();
    job->snap_last_sound = pause_.LastSound();
    job->snap_end_sec = static_cast<float>(received_ - samples_.size() + count) /
                        static_cast<float>(kRecordingSampleRate);
    job->segment_epoch = segment_epoch_;
    job->try_gpu = qwen_ && SpeechPause::CanAccelerate(count);
    if (!live_preview && qwen_ && hotwords_.empty() && committed_.empty() && count < SpeechPause::short_limit) {
      const auto draft = Utf8ToWide(partial_);
      job->mandarin = draft.size() >= 5 && std::all_of(draft.begin(), draft.end(),
          [](wchar_t c) { return c >= 0x4e00 && c <= 0x9fff; });
    }
    chunks_.push_back(job);
    work_.notify_all();
    return job;
  }

  void DropCandidate() {
    if (candidate_ && !chunks_.empty() && chunks_.back() == candidate_) chunks_.pop_back();
    candidate_.reset();
    candidate_end_ = 0;
  }

  void Commit(std::size_t count, bool retry_short = false, bool at_pause = false) {
    if (candidate_ && candidate_end_ == count) {
      committed_.push_back(std::move(candidate_));
      candidate_end_ = 0;
      return;
    }
    if (live_gpu_job_ && live_gpu_job_->ready && !live_gpu_job_->text.empty() &&
        live_gpu_samples_ > 0 && live_gpu_samples_ <= count &&
        pause_.QuietSlice(samples_, live_gpu_samples_, count)) {
      committed_.push_back(live_gpu_job_);
      DropCandidate();
      return;
    }
    DropCandidate();
    if (std::any_of(samples_.begin(), samples_.begin() + count, [](auto x) { return x > 8 || x < -8; })) {
      auto job = Schedule(count, retry_short, at_pause);
      job->provisional_text = ActiveSegmentDraftLocked();
      committed_.push_back(std::move(job));
    }
  }

  void PrepareSegments() {
    for (;;) {
      const auto offset = received_ - samples_.size();
      auto cut = pause_precompute_ ? pause_.Scan(samples_, confirmed_speech_ > offset ? confirmed_speech_ - offset : 0) : 0;
      bool at_pause = cut != 0;
      if (!cut && samples_.size() > SpeechPause::segment_limit) {
        if (pause_precompute_) {
          const auto pending = pause_.PendingCut();
          if (pending > 0 && pending <= samples_.size()) cut = pending;
          else cut = pause_.PreviewEnd();
        }
        at_pause = cut != 0;
        if (!cut) {
          const auto part = SegmentAudio(samples_).front();
          cut = part.count;
          forced_ |= part.forced;
        }
      }
      if (!cut) break;
      if (live_job_active_ && active_live_job_) {
        active_live_job_->aborted.store(true, std::memory_order_release);
        gpu_.CancelInFlight();
      }
      Commit(cut, false, at_pause);
      samples_.erase(samples_.begin(), samples_.begin() + cut);
      seg_stream_start_ = stream_text_.size();
      seg_start_sec_ = static_cast<float>(received_ - samples_.size()) / static_cast<float>(kRecordingSampleRate);
      DropLivePreview();
      ++segment_epoch_;
      pause_ = SpeechPause(split_silence_);
    }
    if (!pause_precompute_ || !final_ready_ || decoding_ || !chunks_.empty()) return;
    if (const auto pending = pause_.PendingCut()) {
      if (candidate_ && candidate_end_ != pending) DropCandidate();
      return;
    }

    // Flagship GPU Rolling Live Preview: asynchronously refresh the active segment
    // on GPU Qwen3-ASR (1.7B / 0.6B) while speaking, with adaptive backpressure.
    // Never runs 4B Polish or CPU fallback mid-speech!
    if (qwen_ && use_gpu_) {
      if (samples_.size() <= SpeechPause::segment_limit && pause_.HasSound()) {
        const auto now = GetTickCount64();
        const ULONGLONG cadence = std::max<ULONGLONG>(550, last_live_dur_ms_ * 3);
        const auto last_sound = pause_.LastSound();
        const bool pause_snap = pause_.QuietTailSamples() >= kRecordingSampleRate * 35 / 100 &&
                                samples_.size() >= kRecordingSampleRate &&
                                last_sound > live_gpu_last_sound_;
        const bool rolling_due = samples_.size() >= kRecordingSampleRate * 11 / 10 &&
                                 last_sound >= last_live_sound_ + kRecordingSampleRate * 65 / 100 &&
                                 (last_live_done_ms_ == 0 || now - last_live_done_ms_ >= cadence);
        if (pause_snap || rolling_due) {
          last_live_sound_ = last_sound;
          Schedule(samples_.size(), false, pause_snap, true);
        }
      }
      return;
    }

    // CPU-only / SenseVoice pause precomputation (only on genuine stable pauses).
    const bool fast_offline = model_ == SpeechModel::SenseVoice;
    const auto gated = fast_offline && committed_.empty() ? pause_.GatedPreviewEnd(samples_) : 0;
    const auto early = committed_.empty() ? pause_.ShortPreviewEnd() : 0;
    const auto end = gated ? gated : early ? early : pause_.PreviewEnd();
    if (candidate_ && candidate_end_ != end) DropCandidate();
    if (end && !candidate_) {
      if (!fast_offline && (gated || end >= SpeechPause::early_limit) && !pause_.StablePause()) return;
      candidate_ = Schedule(end, false, true, false);
      std::size_t extra = 0;
      if (gated) extra = SpeechPause::tail - SpeechPause::frame;
      else if (early) extra = SpeechPause::tail - 4 * SpeechPause::frame;
      if (extra && end + candidate_->padding < SpeechPause::segment_limit) {
        candidate_->padding = std::min(candidate_->padding + extra, SpeechPause::segment_limit - end);
      }
      candidate_end_ = end;
    }
  }

  void DecodeLoop() {
    std::vector<float> wave;
    for (;;) {
      std::vector<std::int16_t> samples;
      Job job;
      {
        std::unique_lock<std::mutex> lock(mu_);
        work_.wait(lock, [this] { return stopping_.load(std::memory_order_acquire) || !chunks_.empty(); });
        if (stopping_.load(std::memory_order_acquire)) return;
        if (!decoded_) {
          use_gpu_ = use_gpu_ || gpu_.Ready();
          use_polish_ = use_polish_ || polish_.Ready();
          decoded_ = true;
        }
        job = std::move(chunks_.front());
        chunks_.pop_front();
        decoding_ = true;
        live_job_active_ = job->live_preview;
        active_live_snap_samples_ = job->live_preview ? job->snap_samples : 0;
        active_live_epoch_ = job->live_preview ? job->segment_epoch : 0;
        active_live_job_ = job->live_preview ? job : nullptr;
        samples = std::move(job->pcm);
      }
      std::string text;
      bool recovered_short_word = false;
      bool gpu_ok = false;
      bool gpu_lost = false;
      const auto start = GetTickCount64();
      try {
        ToFloat(samples.data(), samples.size(), wave);
        if (!job->retry_short) std::vector<std::int16_t>().swap(samples);
        wave.resize(wave.size() + job->padding, 0.0f);
        if (use_gpu_ && job->try_gpu) {
          const auto* abort_flag = job->live_preview ? &job->aborted : nullptr;
          try { text = gpu_.Decode(wave, &gpu_ok, abort_flag); } catch (...) { text.clear(); gpu_ok = false; }
          if (HasUnknownSpeech(text)) { text.clear(); gpu_ok = false; }
          job->gpu = gpu_ok && !text.empty();
          if (!gpu_ok && (!abort_flag || !abort_flag->load(std::memory_order_acquire)) && !gpu_.Ready()) {
            gpu_lost = true;
          }
        }
        // Live previews are strictly GPU-only; never burn CPU threads mid-speech!
        // Committed jobs only fall back to CPU if GPU actually failed/unavailable,
        // NOT when GPU cleanly transcribed a quiet segment as empty "".
        if (!job->live_preview && !gpu_ok) {
          text = DecodeSegment(wave, job->mandarin);
          if (text.empty() && job->mandarin) text = DecodeSegment(wave);
        }
        std::size_t begin = 0, end = 0;
        if (!job->live_preview && text.empty() && job->retry_short && ShortVoicedRegion(samples, begin, end)) {
          constexpr auto margin = kRecordingSampleRate / 10;
          if (wave.size() > kRecordingSampleRate) {
            end = std::min(wave.size(), end + margin);
            wave.resize(end);
            if (begin > margin) wave.erase(wave.begin(), wave.begin() + begin - margin);
          }
          text = RetryShortWord(wave);
          recovered_short_word = !text.empty();
        }
      } catch (...) {}

      {
        std::unique_lock<std::mutex> lock(mu_);
        if (gpu_lost) use_gpu_ = false;
        const auto elapsed = GetTickCount64() - start;
        job->decode_ms = elapsed;
        if (job->live_preview) {
          last_live_done_ms_ = GetTickCount64();
          last_live_dur_ms_ = elapsed;
          if (gpu_ok && !text.empty() && !HasUnknownSpeech(text) &&
              job->segment_epoch == segment_epoch_) {
            job->text = text;
            job->ready = true;
            live_gpu_text_ = StripLiveTrailingPeriod(text);
            live_gpu_samples_ = job->snap_samples;
            live_gpu_last_sound_ = job->snap_last_sound;
            live_gpu_stream_len_ = job->snap_stream_len;
            live_gpu_end_sec_ = job->snap_end_sec;
            live_gpu_job_ = job;
            if (!finalizing_) ComposePartialLocked();
          }
          live_job_active_ = false;
          active_live_snap_samples_ = 0;
          active_live_epoch_ = 0;
          active_live_job_.reset();
        } else {
          job->text = std::move(text);
          job->recovered = recovered_short_word;
          job->ready = true;
          if (!finalizing_) ComposePartialLocked();
        }
        decoding_ = false;
      }
      work_.notify_all();
    }
  }

  std::string ReadDraft(const SherpaOnnxOnlineStream* stream) {
    if (!api_.online_ready(online_, stream)) return {};
    do { api_.decode_online(online_, stream); } while (api_.online_ready(online_, stream));
    const auto* result = api_.online_result(online_, stream);
    if (!result) return {};
    if (result->timestamps && result->count >= 2) {
      const auto seconds = result->timestamps[result->count - 2];
      if (seconds >= 0 && seconds <= kMaxRecordingSeconds)
        confirmed_speech_ = static_cast<std::size_t>(seconds * kRecordingSampleRate);
    }
    if (result->timestamps && result->tokens_arr && result->count > 0) {
      stream_tokens_.clear();
      stream_tokens_.reserve(static_cast<std::size_t>(result->count));
      for (int32_t i = 0; i < result->count; ++i) {
        auto tok = CleanStreamToken(result->tokens_arr[i]);
        if (!tok.empty()) stream_tokens_.emplace_back(result->timestamps[i], std::move(tok));
      }
    }
    std::string text = result->text ? result->text : "";
    api_.destroy_online_result(result);
    return text;
  }

  InferenceClient gpu_{InferenceKind::Asr}, polish_{InferenceKind::Polish};
  bool use_gpu_ = false, use_polish_ = false, decoded_ = false;
  std::string diagnostics_;
  std::string streaming_model_;
  std::string streaming_tokens_;
  std::string final_model_;
  std::string final_tokens_;
  std::string punct_model_;
  std::string streaming_decoder_, streaming_joiner_, final_encoder_, final_decoder_, original_, hotwords_;
  SherpaApi api_{};
  const SherpaOnnxOnlineRecognizer* online_ = nullptr;
  const SherpaOnnxOnlineStream* online_stream_ = nullptr;
  const SherpaOnnxOfflineRecognizer* offline_ = nullptr;
  const SherpaOnnxOfflinePunctuation* punct_ = nullptr;
  bool ready_ = false;
  bool final_load_done_ = false, final_ready_ = false;
  const SpeechModel model_;
  const bool qwen_;
  const bool pause_precompute_;
  const bool smart_correction_;
  const std::size_t split_silence_;
  mutable std::mutex mu_;
  std::vector<std::int16_t> samples_;
  std::vector<float> stream_wave_;
  std::wstring stream_text_;
  std::vector<std::pair<float, std::string>> stream_tokens_;
  std::size_t seg_stream_start_ = 0;
  float seg_start_sec_ = 0.0f;
  std::string partial_;
  bool partial_dirty_ = false;
  std::string live_gpu_text_;
  std::size_t live_gpu_samples_ = 0, live_gpu_last_sound_ = 0, live_gpu_stream_len_ = 0, last_live_sound_ = 0;
  std::size_t active_live_snap_samples_ = 0;
  std::uint64_t active_live_epoch_ = 0;
  float live_gpu_end_sec_ = 0.0f;
  ULONGLONG last_live_done_ms_ = 0, last_live_dur_ms_ = 0;
  Job live_gpu_job_, active_live_job_;
  std::uint64_t segment_epoch_ = 0;
  std::string pending_polish_text_;
  bool pending_polish_eligible_ = false;
  std::atomic<bool> polish_cancelled_{false};
  ULONGLONG last_decode_ms_ = 0;
  std::size_t last_accelerated_ = 0, last_segments_ = 0;
  std::string warning_;
  std::condition_variable work_;
  std::deque<Job> chunks_;
  std::vector<Job> committed_;
  Job candidate_;
  SpeechPause pause_;
  std::size_t candidate_end_ = 0, confirmed_speech_ = 0;
  std::thread decode_thread_;
  size_t received_ = 0;
  std::atomic<bool> stopping_{false};
  bool decoding_ = false, live_job_active_ = false, finalizing_ = false, forced_ = false;
};

#endif

}  // namespace

std::unique_ptr<Recognizer> MakeSherpaRecognizer(const std::string& model_dir,
    const ModelSettings& settings, std::string* error, ModelStartup startup, std::function<void(bool)> final_loaded) {
  ModelFiles files;
  std::string reason;
  if (!ResolveModelFiles(model_dir, settings, files, reason)) { if (error) *error = reason; return nullptr; }
#if VOICEIME_HAS_SHERPA
  const auto& directory = settings.directories[static_cast<int>(settings.model)];
  const auto managed = VoiceUserDataDirectory() + L"\\models\\" + Utf8ToWide(SpeechModelFolder(settings.model));
  const bool built_in = directory.empty() ||
      CompareStringOrdinal(directory.c_str(), -1, managed.c_str(), -1, TRUE) == CSTR_EQUAL;
  auto recognizer = std::make_unique<SherpaRecognizer>(files, std::move(final_loaded), Utf8ToWide(model_dir), built_in, settings.smart_correction);
  if (!recognizer->ready() || (startup == ModelStartup::Full && !recognizer->WaitFinalLoad())) {
    if (error) *error = "模型未能加载，请检查文件是否匹配此型号。";
    return nullptr;
  }
  if (error) error->clear();
  return recognizer;
#else
  if (error) *error = "安装包缺少语音运行时，请修复安装。";
  Missing("sherpa-onnx headers were not present at build time");
  return nullptr;
#endif
}
