#include "sherpa_recognizer.hpp"
#include "recording.hpp"

#include "recognition_text.hpp"
#include "inference_client.hpp"
#include "smart_correction.hpp"
#include "audio_segments.hpp"
#include "live_draft.hpp"
#include "utf8.hpp"
#include "windows_paths.hpp"

#include <algorithm>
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

class SherpaRecognizer : public Recognizer {
  struct OfflineJob {
    std::vector<std::int16_t> pcm;
    std::string text;
    std::string preview,correction;
    bool try_gpu=false,gpu=false;
    ULONGLONG decode_ms=0,correction_ms=0;
    std::size_t padding=0;
    bool ready=false, retry_short=false, recovered=false, mandarin=false;
  };
  using Job=std::shared_ptr<OfflineJob>;
 public:
  SherpaRecognizer(const ModelFiles& files,std::function<void(bool)> final_loaded,
                   const std::filesystem::path& models,bool built_in,bool smart_correction)
      : model_(files.model), qwen_(files.model == SpeechModel::Qwen3),
        pause_precompute_(files.model == SpeechModel::Qwen3 || files.model == SpeechModel::SenseVoice),
        smart_correction_(smart_correction) {
    streaming_model_=files.stream_encoder;streaming_decoder_=files.stream_decoder;
    streaming_joiner_=files.stream_joiner;streaming_tokens_=files.stream_tokens;
    final_model_=files.final_model;final_tokens_=files.final_tokens;
    final_encoder_=files.final_encoder;final_decoder_=files.final_decoder;
    punct_model_=files.punctuation;hotwords_=files.hotwords;
    if (!Bind(api_)) return;
    SherpaOnnxOnlineRecognizerConfig online{};
    std::memset(&online, 0, sizeof(online));
    online.feat_config.sample_rate = 16000;
    online.feat_config.feature_dim = 80;
    online.model_config.transducer.encoder=streaming_model_.c_str();
    online.model_config.transducer.decoder=streaming_decoder_.c_str();
    online.model_config.transducer.joiner=streaming_joiner_.c_str();
    online.model_config.tokens = streaming_tokens_.c_str();
    online.model_config.model_type = "zipformer";
    // Staggered streams share these sessions. A second intra-op thread costs
    // more CPU between small encoder calls and competes with background Qwen.
    online.model_config.num_threads = qwen_ ? 1 : 2;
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
    ready_=true;
    decode_thread_=std::thread([this,models,built_in,notify=std::move(final_loaded)] {
      // Warm the optional accelerator while the required CPU model loads.
      if(qwen_ && built_in)gpu_.Start(models,hotwords_);
      bool ok=false;
      try { ok=LoadFinalModel(); } catch(...) {}
      if(notify) notify(ok);
      if(ok && smart_correction_)polish_.Start(models,hotwords_);
      {
        std::lock_guard<std::mutex> lock(mu_);
        final_ready_=ok;
        final_load_done_=true;
      }
      work_.notify_all();
      if(ok) DecodeLoop();
    });
  }

 private:
  bool LoadFinalModel() {
    std::string provider="cpu";
    if(qwen_) {
      const auto directory=ExecutableDirectory();
      if(!directory.empty()) {
        const auto config=std::filesystem::path(directory)/L"qwen-cpu.conf";
        std::error_code ec;
        if(std::filesystem::is_regular_file(config,ec)) {
          // The worker runs in its own directory. An ASCII config path also
          // works for installations under a non-ASCII Windows user name.
          provider+=std::filesystem::equivalent(config.filename(),config,ec)?
              ":qwen-cpu.conf":":"+WideToUtf8(config.wstring());
        }
      }
    }
    SherpaOnnxOfflineRecognizerConfig offline{};
    std::memset(&offline, 0, sizeof(offline));
    offline.feat_config.sample_rate = 16000;
    offline.feat_config.feature_dim = 80;
    if(model_==SpeechModel::ChineseLegacy) {
      offline.model_config.zipformer_ctc.model=final_model_.c_str(); offline.model_config.tokens=final_tokens_.c_str();
    } else if(model_==SpeechModel::SenseVoice) {
      offline.model_config.sense_voice.model=final_model_.c_str();
      offline.model_config.sense_voice.language="auto";
      offline.model_config.sense_voice.use_itn=1;
      offline.model_config.tokens=final_tokens_.c_str();
    } else if(model_==SpeechModel::Whisper) {
      auto& w=offline.model_config.whisper;
      w.encoder=final_encoder_.c_str();w.decoder=final_decoder_.c_str();
      w.language="";w.task="transcribe";w.tail_paddings=-1;
      offline.model_config.tokens=final_tokens_.c_str();
    } else {
      auto& q=offline.model_config.qwen3_asr;
      q.conv_frontend=final_model_.c_str(); q.encoder=final_encoder_.c_str(); q.decoder=final_decoder_.c_str();
      q.tokenizer=final_tokens_.c_str(); q.max_total_len=1024; q.max_new_tokens=512;
      q.temperature=1e-6f; q.top_p=0.8f; q.seed=42; q.hotwords=hotwords_.c_str();
    }
    offline.model_config.num_threads = qwen_ && std::thread::hardware_concurrency() >= 8 ? 4 : 2;
    offline.model_config.provider = provider.c_str();
    offline.decoding_method = "greedy_search";
    offline_ = api_.create_offline(&offline);
    if (offline_ == nullptr) {
      Missing(final_model_);
      return false;
    }

    // Qwen already returns punctuation. Running a second punctuation model
    // produces duplicated full stops and commas; only CTC needs this stage.
    if(!punct_model_.empty()) {
      SherpaOnnxOfflinePunctuationConfig punct{};
      punct.model.ct_transformer = punct_model_.c_str();
      punct.model.num_threads = 1;
      punct.model.provider = "cpu";
      punct_ = api_.create_punct(&punct);
      if (punct_ == nullptr) { Missing(punct_model_);return false; }
    }
    return true;
  }

 public:
  ~SherpaRecognizer() override {
    {std::lock_guard<std::mutex> lock(mu_);stopping_=true;chunks_.clear();}
    work_.notify_all();
    if(decode_thread_.joinable())decode_thread_.join();
    DropDraftStreams();
    if (online_stream_ != nullptr && api_.destroy_online_stream != nullptr) api_.destroy_online_stream(online_stream_);
    if (online_ != nullptr && api_.destroy_online != nullptr) api_.destroy_online(online_);
    if (offline_ != nullptr && api_.destroy_offline != nullptr) api_.destroy_offline(offline_);
    if (punct_ != nullptr && api_.destroy_punct != nullptr) api_.destroy_punct(punct_);
    if (api_.module != nullptr) FreeLibrary(api_.module);
  }

  bool ready() const { return ready_; }
  bool WaitFinalLoad() {
    std::unique_lock<std::mutex> lock(mu_);
    work_.wait(lock,[this]{return final_load_done_;});
    return final_ready_;
  }
  bool FinalReady() const override {
    std::lock_guard<std::mutex> lock(mu_);
    return final_ready_;
  }

  bool AcceptAudio(const std::int16_t* samples, std::size_t count) override {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ready_ || finalizing_ || samples == nullptr || count == 0) return false;
    if(!FitsRecording(received_,count))throw std::runtime_error("录音已达到 10 分钟上限。");
    // Retry failed helpers only at the start of a recording. Neither the
    // audio callback nor manual stop waits for an accelerator to warm up.
    if(!received_ && final_load_done_) {
      use_gpu_=gpu_.BeginUtterance();
      if(use_gpu_)gpu_.PrimeAfterIdle();
      use_polish_=polish_.BeginUtterance() || polish_.Draining();
    }
    if(qwen_ && !received_) {
      static constexpr float lead[kRecordingSampleRate*240/1000]{};
      for(std::size_t i=0;i<draft_streams_.size();++i) {
        draft_streams_[i]=api_.create_online_stream(online_);
        if(draft_streams_[i])Feed(api_.accept_online,draft_streams_[i],lead,(i+1)*kRecordingSampleRate*120/1000);
      }
    }
    received_+=count;
    samples_.insert(samples_.end(), samples, samples + count);
    ToFloat(samples,count,stream_wave_);
    Feed(api_.accept_online, online_stream_, stream_wave_.data(), stream_wave_.size());
    std::string next=ReadDraft(online_stream_,true);
    if(qwen_) {
      std::array<std::wstring,LiveDraft::streams> updates{};
      updates[0]=Utf8ToWide(next);
      for(std::size_t i=0;i<draft_streams_.size();++i) {
        if(!draft_streams_[i])continue;
        Feed(api_.accept_online,draft_streams_[i],stream_wave_.data(),stream_wave_.size());
        updates[i+1]=Utf8ToWide(ReadDraft(draft_streams_[i]));
      }
      next=live_draft_.Update(updates)?WideToUtf8(live_draft_.text()):std::string{};
    }
    bool changed=false;
    if(!next.empty() && partial_!=next) {partial_=std::move(next);changed=true;}
    PrepareSegments();
    return changed;
  }

  std::string Partial() const override {
    std::lock_guard<std::mutex> lock(mu_);
    return partial_;
  }

  std::string Finalize(bool complete_capture) override {
    std::unique_lock<std::mutex> lock(mu_);
    DropDraftStreams();
    if (!ready_ || !received_) { warning_="empty"; return {}; }
    if(finalizing_)return partial_;
    finalizing_=true;
    if(!complete_capture)warning_=kIncompleteCaptureWarning;
    if(pause_.PendingCut())DropCandidate();
    const auto preview_end=pause_precompute_?pause_.PreviewEnd():0;
    if(!candidate_ && preview_end && pause_.QuietRemainder(samples_)) {
      candidate_=Schedule(preview_end,false,true);
      candidate_end_=preview_end;
    }
    if(candidate_ && pause_.QuietRemainder(samples_)) {
      // The microphone has sent only quiet frames since this exact boundary.
      // Keep the original PCM until offline decode actually returns a usable result.
      work_.wait(lock,[this]{return stopping_ || candidate_->ready || (final_load_done_ && !final_ready_);});
      if(candidate_->ready && !candidate_->text.empty()) {
        committed_.push_back(std::move(candidate_));
        samples_.clear();
      }
    }
    DropCandidate();
    if(!samples_.empty() && !(pause_precompute_ && !committed_.empty() && pause_.OnlyQuiet(samples_)))
      Commit(samples_.size(),qwen_ && received_<=kRecordingSampleRate*5/2);
    samples_.clear();
    work_.wait(lock,[this]{return stopping_ || (final_load_done_ && (!final_ready_ || (!decoding_ && chunks_.empty())));});
    if(!final_ready_) throw std::runtime_error("定稿模型加载失败，已保留当前草稿。");
    if(committed_.empty())return {};
    std::string text;
    bool incomplete=false;
    for(const auto& job:committed_) {
      if(job->recovered && complete_capture)warning_=kShortRetryWarning;
      if(job->text.empty()) {incomplete=true;continue;}
      if(!text.empty() && static_cast<unsigned char>(text.back())<128 &&
         static_cast<unsigned char>(job->text.front())<128 && text.back()!=' ')text+=' ';
      text+=job->text;
    }
    if(forced_ && complete_capture) warning_="forced-split";
    if(incomplete) warning_="missing-segment";
    original_=text;
    if (text.empty()) { warning_=kDraftOnlyWarning; return partial_; }
    const char* punctuated = punct_?api_.add_punct(punct_, text.c_str()):nullptr;
    if (punctuated != nullptr) {
      text = PreserveRecognizedContent(text, punctuated);
      api_.free_punct(punctuated);
    }
    std::string outcome="ineligible";
    ULONGLONG correction_ms=0,decode_ms=0;
    size_t accelerated=0;
    for(auto& job:committed_) {decode_ms+=job->decode_ms;accelerated+=job->gpu;}
    if(!smart_correction_) outcome="disabled";
    else if(warning_.empty() && !MayChangeTranscript(text))outcome="identity";
    else if(warning_.empty()) {
      const auto& only=committed_.front();
      if(committed_.size()==1 && only->text==text && !only->correction.empty()) {
        outcome=only->correction;
        correction_ms=only->correction_ms;
        text=only->preview;
      } else if(use_polish_) {
        const auto start=GetTickCount64();
        try {text=polish_.Correct(text,outcome);}
        catch(...) {outcome="failed";}
        correction_ms=GetTickCount64()-start;
      } else outcome=polish_.Status();
      if(outcome!="accepted" && outcome!="unchanged")warning_="uncorrected";
    }
    diagnostics_="asr="+std::to_string(accelerated)+"/"+std::to_string(committed_.size())+
      " gpu="+gpu_.Status()+" decode_ms="+std::to_string(decode_ms)+
      " polish="+polish_.Status()+" result="+outcome+" correction_ms="+std::to_string(correction_ms);
    partial_ = text;
    return text;
  }

  void Reset() override {
    std::unique_lock<std::mutex> lock(mu_);
    DropCandidate();
    work_.wait(lock,[this]{return stopping_ || (final_load_done_ && !final_ready_) || (!decoding_ && chunks_.empty());});
    if(final_load_done_ && !final_ready_) throw std::runtime_error("定稿模型加载失败，请重新准备。");
    // Sherpa's endpoint reset carries acoustic and decoder context into the
    // next segment. A new hotkey recording is an independent utterance.
    DropDraftStreams();
    live_draft_={};
    if (ready_ && received_) {
      const auto* next = api_.create_online_stream(online_);
      if (!next) throw std::runtime_error("无法创建新的语音草稿，请重新准备模型。");
      api_.destroy_online_stream(online_stream_);
      online_stream_ = next;
    }
    samples_.clear();
    partial_.clear();
    warning_.clear(); original_.clear();diagnostics_.clear();committed_.clear();received_=0;
    pause_={};confirmed_speech_=0;forced_=false;finalizing_=false;decoded_=false;
  }

  std::string Original() const override { std::lock_guard<std::mutex> lock(mu_); return original_; }
  std::string Diagnostics() const override { std::lock_guard<std::mutex> lock(mu_); return diagnostics_; }

  std::string TakeWarning() override {
    std::lock_guard<std::mutex> lock(mu_);
    std::string result; result.swap(warning_); return result;
  }

 private:
  std::string DecodeSegment(const std::vector<float>& wave,bool mandarin=false) {
    std::unique_ptr<const SherpaOnnxOfflineStream, decltype(api_.destroy_offline_stream)>
        stream(api_.create_offline_stream(offline_), api_.destroy_offline_stream);
    if (!stream) return {};
    if(mandarin) api_.set_offline_option(stream.get(),"language","Chinese");
    Feed(api_.accept_offline, stream.get(), wave.data(), wave.size());
    api_.decode_offline(offline_, stream.get());
    std::unique_ptr<const SherpaOnnxOfflineRecognizerResult, decltype(api_.destroy_offline_result)>
        result(api_.offline_result(stream.get()), api_.destroy_offline_result);
    return result && result->text ? result->text : "";
  }

  std::string RetryShortWord(std::vector<float>& wave) {
    constexpr auto lead=kRecordingSampleRate*80/1000;
    constexpr auto tail=kRecordingSampleRate*160/1000;
    const auto length=wave.size();
    wave.resize(length+2*tail,0.f);
    const auto first=DecodeSegment(wave);
    wave.resize(length);
    wave.insert(wave.begin(),lead,0.f);
    wave.resize(lead+length+tail,0.f);
    const auto second=DecodeSegment(wave);
    if(SameShortRecognition(first,second)) return first;
    if(first.empty() && second.empty()) return {};
    wave.resize(lead+length+2*tail,0.f);
    const auto third=DecodeSegment(wave);
    if(SameShortRecognition(first,third)) return first;
    if(SameShortRecognition(second,third)) return second;
    return {};
  }
  Job Schedule(std::size_t count,bool retry_short=false,bool at_pause=false) {
    auto job=std::make_shared<OfflineJob>();
    job->pcm.assign(samples_.begin(),samples_.begin()+count);
    // Qwen punctuation and number formatting depend on trailing context.
    // These zeros belong only to the offline candidate, never to capture or draft.
    // Never pad an acceleratable segment past segment_limit (15 s) or it would
    // miss the pre-warmed Vulkan canonical buckets.
    if(at_pause) {
      const std::size_t desired = count<2*kRecordingSampleRate ? kRecordingSampleRate*55/100 : SpeechPause::tail;
      job->padding = count < SpeechPause::segment_limit ? std::min(desired, SpeechPause::segment_limit - count) : 0;
    }
    job->retry_short=retry_short;
    job->try_gpu=qwen_ && SpeechPause::CanAccelerate(count);
    // Qwen normally generates the language tag one token at a time. For a
    // short, consistently Chinese draft, prefill that tag in the prompt.
    // Keep automatic language detection for names, mixed scripts and retries.
    if(qwen_ && hotwords_.empty() && committed_.empty() && count<SpeechPause::short_limit) {
      const auto draft=Utf8ToWide(partial_);
      job->mandarin=draft.size()>=5 && std::all_of(draft.begin(),draft.end(),
          [](wchar_t c){return c>=0x4e00 && c<=0x9fff;});
    }
    chunks_.push_back(job);work_.notify_all();
    return job;
  }
  void DropCandidate() {
    // A running job owns its copy and its result. Removing the session's
    // reference makes late results harmless if speech resumes or is cancelled.
    if(candidate_ && !chunks_.empty() && chunks_.back()==candidate_) chunks_.pop_back();
    candidate_.reset();candidate_end_=0;
  }
  void Commit(std::size_t count,bool retry_short=false,bool at_pause=false) {
    if(candidate_ && candidate_end_==count) {
      committed_.push_back(std::move(candidate_));
      candidate_end_=0;
      return;
    }
    DropCandidate();
    if(std::any_of(samples_.begin(),samples_.begin()+count,[](auto x){return x>8 || x< -8;}))
      committed_.push_back(Schedule(count,retry_short,at_pause));
  }
  void PrepareSegments() {
    for(;;) {
      const auto offset=received_-samples_.size();
      auto cut=pause_precompute_?pause_.Scan(samples_,confirmed_speech_>offset?confirmed_speech_-offset:0):0;
      bool at_pause=cut!=0;
      if(!cut && samples_.size()>SpeechPause::segment_limit) {
        cut=pause_precompute_?pause_.PreviewEnd():0;
        at_pause=cut!=0;
        if(!cut) {
          const auto part=SegmentAudio(samples_).front();
          cut=part.count;forced_|=part.forced;
        }
      }
      if(!cut)break;
      Commit(cut,false,at_pause);
      samples_.erase(samples_.begin(),samples_.begin()+cut);
      pause_={};
    }
    if(!pause_precompute_)return;
    // A cough or chair noise can end acoustic silence. Retain the full PCM
    // until two actual draft tokens fall on the far side of the pause.
    if(const auto pending=pause_.PendingCut()) {
      if(candidate_ && candidate_end_!=pending)DropCandidate();
      return;
    }
    const bool fast_offline=use_gpu_ || model_==SpeechModel::SenseVoice;
    const auto gated=fast_offline && committed_.empty()?pause_.GatedPreviewEnd(samples_):0;
    const auto early=committed_.empty()?pause_.ShortPreviewEnd():0;
    const auto end=gated?gated:early?early:pause_.PreviewEnd();
    if(candidate_ && candidate_end_!=end)DropCandidate();
    if(end && !candidate_ && final_ready_ && !decoding_ && chunks_.empty()) {
      // Keep the slower CPU Qwen decoder free for a resumed phrase.
      if(!fast_offline && (gated || end>=SpeechPause::early_limit) && !pause_.StablePause())return;
      candidate_=Schedule(end,false,true);
      std::size_t extra = 0;
      if(gated) extra = SpeechPause::tail-SpeechPause::frame;
      else if(early) extra = SpeechPause::tail-4*SpeechPause::frame;
      if(extra && end + candidate_->padding < SpeechPause::segment_limit)
        candidate_->padding = std::min(candidate_->padding + extra, SpeechPause::segment_limit - end);
      candidate_end_=end;
    }
  }
  void DecodeLoop() {
    std::vector<float> wave;
    for(;;) {
      std::vector<std::int16_t> samples;
      Job job;
      {std::unique_lock<std::mutex> lock(mu_);
        work_.wait(lock,[this]{return stopping_ || !chunks_.empty();});
        if(stopping_)return;
        // A cold recording may have begun before the GPU finished probing.
        // Select once at the first actual decode, then keep the same helpers.
        if(!decoded_) {
          use_gpu_=use_gpu_ || gpu_.Ready();
          use_polish_=use_polish_ || polish_.Ready();
          decoded_=true;
        }
        job=std::move(chunks_.front());chunks_.pop_front();decoding_=true;
        samples=std::move(job->pcm);
      }
      std::string text;
      bool recovered_short_word = false;
      const auto start=GetTickCount64();
      try {
        ToFloat(samples.data(),samples.size(),wave);
        if (!job->retry_short) std::vector<std::int16_t>().swap(samples);
        wave.resize(wave.size()+job->padding,0.0f);
        // The worker owns this exact segment until either backend succeeds.
        // The optional peer owns no queue and has no way to publish a late result.
        // The live draft may have missed a language switch or quoted term.
        if(use_gpu_ && job->try_gpu) {
          try {text=gpu_.Decode(wave);} catch(...) {text.clear();}
          if(HasUnknownSpeech(text))text.clear();
          job->gpu=!text.empty();
        }
        if(text.empty())text = DecodeSegment(wave,job->mandarin);
        if(text.empty() && job->mandarin) text=DecodeSegment(wave);
        std::size_t begin = 0, end = 0;
        if (text.empty() && job->retry_short && ShortVoicedRegion(samples, begin, end)) {
          // Retain the natural onset/tail. A long wait before pressing stop
          // should not drown out the acoustic evidence for a single word.
          constexpr auto margin=kRecordingSampleRate/10;
          if(wave.size()>kRecordingSampleRate) {
            end=std::min(wave.size(),end+margin);
            wave.resize(end);
            if(begin>margin) wave.erase(wave.begin(),wave.begin()+begin-margin);
          }
          text=RetryShortWord(wave);
          recovered_short_word=!text.empty();
        }
      } catch(...) {}
      {std::unique_lock<std::mutex> lock(mu_);
        job->text=std::move(text);job->recovered=recovered_short_word;job->ready=true;
        job->decode_ms=GetTickCount64()-start;
        // A pause candidate is immutable. Only this same job, if committed
        // alone and unchanged, may later supply the checked preview.
        if(smart_correction_ && use_polish_ && candidate_==job && committed_.empty() && !forced_ && warning_.empty() &&
           !pause_.PendingCut() && !job->recovered && MayChangeTranscript(job->text)) {
          const auto began=GetTickCount64();
          lock.unlock();
          try {job->preview=polish_.Correct(job->text,job->correction);}
          catch(...) {job->preview=job->text;job->correction="failed";}
          lock.lock();
          job->correction_ms=GetTickCount64()-began;
        }
        decoding_=false;
      }
      work_.notify_all();
    }
  }
  InferenceClient gpu_{InferenceKind::Asr},polish_{InferenceKind::Polish};
  bool use_gpu_=false,use_polish_=false,decoded_=false;
  std::string diagnostics_;
  std::string streaming_model_;
  std::string streaming_tokens_;
  std::string final_model_;
  std::string final_tokens_;
  std::string punct_model_;
  std::string streaming_decoder_,streaming_joiner_,final_encoder_,final_decoder_,original_,hotwords_;
  SherpaApi api_{};
  const SherpaOnnxOnlineRecognizer* online_ = nullptr;
  std::string ReadDraft(const SherpaOnnxOnlineStream* stream,bool primary=false) {
    if(!api_.online_ready(online_,stream))return {};
    do {api_.decode_online(online_,stream);} while(api_.online_ready(online_,stream));
    const auto* result=api_.online_result(online_,stream);
    if(!result)return {};
    if(primary && result->timestamps && result->count>=2) {
      const auto seconds=result->timestamps[result->count-2];
      if(seconds>=0 && seconds<=kMaxRecordingSeconds)
        confirmed_speech_=static_cast<std::size_t>(seconds*kRecordingSampleRate);
    }
    std::string text=result->text?result->text:"";
    api_.destroy_online_result(result);
    return text;
  }
  void DropDraftStreams() {
    for(auto& stream:draft_streams_) {
      if(stream)api_.destroy_online_stream(stream);
      stream=nullptr;
    }
  }
  const SherpaOnnxOnlineStream* online_stream_ = nullptr;
  std::array<const SherpaOnnxOnlineStream*,LiveDraft::streams-1> draft_streams_{};
  LiveDraft live_draft_;
  const SherpaOnnxOfflineRecognizer* offline_ = nullptr;
  const SherpaOnnxOfflinePunctuation* punct_ = nullptr;
  bool ready_ = false;
  bool final_load_done_=false,final_ready_=false;
  const SpeechModel model_;
  const bool qwen_;
  const bool pause_precompute_;
  const bool smart_correction_;
  mutable std::mutex mu_;
  std::vector<std::int16_t> samples_;
  std::vector<float> stream_wave_;
  std::string partial_;
  std::string warning_;
  std::condition_variable work_;
  std::deque<Job> chunks_;
  std::vector<Job> committed_;
  Job candidate_;
  SpeechPause pause_;
  std::size_t candidate_end_=0,confirmed_speech_=0;
  std::thread decode_thread_;
  size_t received_=0;
  bool stopping_=false,decoding_=false,finalizing_=false,forced_=false;
};

#endif

}  // namespace

std::unique_ptr<Recognizer> MakeSherpaRecognizer(const std::string& model_dir,
    const ModelSettings& settings,std::string* error,ModelStartup startup,std::function<void(bool)> final_loaded) {
  ModelFiles files;std::string reason;
  if(!ResolveModelFiles(model_dir,settings,files,reason)) {if(error)*error=reason;return nullptr;}
#if VOICEIME_HAS_SHERPA
  const auto& directory=settings.directories[static_cast<int>(settings.model)];
  const auto managed=VoiceUserDataDirectory()+L"\\models\\"+Utf8ToWide(SpeechModelFolder(settings.model));
  const bool built_in=directory.empty() ||
      CompareStringOrdinal(directory.c_str(),-1,managed.c_str(),-1,TRUE)==CSTR_EQUAL;
  auto recognizer=std::make_unique<SherpaRecognizer>(files,std::move(final_loaded),Utf8ToWide(model_dir),built_in,settings.smart_correction);
  if(!recognizer->ready() || (startup==ModelStartup::Full && !recognizer->WaitFinalLoad())) {
    if(error)*error="模型未能加载，请检查文件是否匹配此型号。";return nullptr;
  }
  if(error)error->clear();return recognizer;
#else
  if(error)*error="安装包缺少语音运行时，请修复安装。";
  Missing("sherpa-onnx headers were not present at build time"); return nullptr;
#endif
}
