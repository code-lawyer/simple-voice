#include "inference_backend.hpp"
#include "inference_assets.hpp"
#include "transcribe.h"
#include <algorithm>
#include <exception>
#include <fstream>
#include <vector>
#include <cstring>

namespace {
class Speech final:public InferenceBackend {
  HMODULE lib;
  IMPORT(lib,transcribe_init_backends);
  IMPORT(lib,transcribe_device_count);
  IMPORT(lib,transcribe_device_get);
  IMPORT(lib,transcribe_device_info_init);
  IMPORT(lib,transcribe_device_get_info);
  IMPORT(lib,transcribe_model_load_params_init);
  IMPORT(lib,transcribe_session_params_init);
  IMPORT(lib,transcribe_run_params_init);
  IMPORT(lib,transcribe_open);
  IMPORT(lib,transcribe_close);
  IMPORT(lib,transcribe_run);
  IMPORT(lib,transcribe_full_text);
  IMPORT(lib,transcribe_set_abort_callback);
  transcribe_session* session=nullptr;
  std::filesystem::path root;
  std::string model_name;
  volatile LONG* cancelled=nullptr;
  bool is_17b=false;
  bool in_probe=false;
  std::vector<std::string> vocabulary;
  std::vector<const char*> names;
  std::vector<std::pair<uint64_t,transcribe_device_t>> devices;

  static bool AbortCheck(void* userdata) {
    auto* self = static_cast<Speech*>(userdata);
    if (!self || self->in_probe || !self->cancelled) return false;
    return InterlockedCompareExchange(self->cancelled, 0, 0) != 0;
  }

  static constexpr size_t kCanonicalBuckets[] = {
      16000 * 2 + 8000,  // 2.5 s (40,000 samples)
      16000 * 5,         // 5.0 s (80,000 samples)
      16000 * 10,        // 10.0 s (160,000 samples)
      16000 * 15,        // 15.0 s (240,000 samples)
  };
  static size_t CanonicalBucket(size_t count) {
    for (size_t b : kCanonicalBuckets) {
      if (count <= b) return b;
    }
    return count;
  }
  std::string Transcribe(const float* wave,int count,bool probe=false) {
    // Snap every utterance up to one of 4 canonical bucket lengths by trailing
    // zero-padding so ggml-vulkan never encounters an unseen encoder tensor
    // shape (each distinct 1-second length otherwise triggers a 9-16 s Vulkan
    // pipeline compilation stall and mid-utterance timeout).
    const size_t raw_count = count > 0 ? static_cast<size_t>(count) : 0;
    const size_t bucket = CanonicalBucket(raw_count);
    std::vector<float> padded;
    const float* data = wave;
    int samples = count;
    if (bucket > raw_count) {
      padded.assign(bucket, 0.0f);
      if (raw_count) std::memcpy(padded.data(), wave, raw_count * sizeof(float));
      data = padded.data();
      samples = static_cast<int>(bucket);
    }
    transcribe_run_params params;
    transcribe_run_params_init(&params);
    if(!probe && !names.empty()) {
      params.vocabulary=names.data();
      params.n_vocabulary=static_cast<int>(names.size());
    }
    const auto status=transcribe_run(session,data,samples,&params);
    if(status==TRANSCRIBE_ERR_ABORTED) return {};
    if(status!=TRANSCRIBE_OK)throw std::runtime_error("asr-run");
    auto text=transcribe_full_text(session);
    return text?text:"";
  }
 public:
  Speech(const std::filesystem::path& directory,const std::string& hints,volatile LONG* stop,bool flagship_17b)
      :lib(Library(directory,L"transcribe.dll")),root(directory),
       model_name(flagship_17b?asr_17b_files[0].name:asr_files[0].name),
       cancelled(stop),is_17b(flagship_17b) {
    if(transcribe_init_backends(root.u8string().c_str())!=TRANSCRIBE_OK)throw std::runtime_error("asr-init");
    const uint64_t min_vram=(is_17b?2400ull:1500ull)*1024*1024;
    for(int i=0;i<transcribe_device_count();++i) {
      auto device=transcribe_device_get(i);
      transcribe_device_info info;
      transcribe_device_info_init(&info);
      if(transcribe_device_get_info(device,&info)!=TRANSCRIBE_OK ||
         info.device_type!=TRANSCRIBE_DEVICE_TYPE_GPU || info.memory_free<min_vram)continue;
      devices.emplace_back(info.memory_free,device);
    }
    if(devices.empty())throw std::runtime_error("no-discrete-device");
    std::stable_sort(devices.begin(),devices.end(),[](auto a,auto b){return a.first>b.first;});
    for(size_t i=0;i<hints.size();) {
      const auto comma=hints.find(", ",i);
      vocabulary.push_back(hints.substr(i,comma-i));
      if(comma==std::string::npos)break;
      i=comma+2;
    }
    for(auto& term:vocabulary)names.push_back(term.c_str());
  }
  ~Speech() override {if(session)transcribe_close(session);}
  std::string Probe() override {
    if(session)return WakeSession();
    std::exception_ptr failure;
    for(const auto& entry:devices) {
      transcribe_model_load_params load;
      transcribe_model_load_params_init(&load);
      load.backend=TRANSCRIBE_BACKEND_VULKAN;
      load.device=entry.second;
      transcribe_session_params params;
      transcribe_session_params_init(&params);
      params.n_threads=4;
      params.n_ctx=2048;
      if(transcribe_open((root/model_name).u8string().c_str(),&load,&params,&session)!=TRANSCRIBE_OK)
        continue;
      if(cancelled) transcribe_set_abort_callback(session, &Speech::AbortCheck, this);
      try {return CheckAudio();}
      catch(...) {failure=std::current_exception();transcribe_close(session);session=nullptr;}
    }
    if(failure)std::rethrow_exception(failure);
    throw std::runtime_error("asr-model");
  }
  std::string WakeSession() {
    // Single lightweight GPU wake pass; never kill a verified session on brief
    // background contention during an idle wake ping.
    struct ProbeGuard { bool& flag; ~ProbeGuard() { flag = false; } } guard{in_probe};
    in_probe = true;
    std::ifstream input(root/"probe.pcm",std::ios::binary);
    std::vector<int16_t> pcm(16000*2);
    input.read(reinterpret_cast<char*>(pcm.data()),pcm.size()*sizeof(int16_t));
    pcm.resize(input.gcount()/sizeof(int16_t));
    if(pcm.empty())return is_17b ? "gpu-1.7b" : "gpu";
    std::vector<float> wave(pcm.size());
    for(size_t i=0;i<pcm.size();++i)wave[i]=pcm[i]/32768.f;
    try { Transcribe(wave.data(),static_cast<int>(wave.size()),true); } catch(...) {}
    return is_17b ? "gpu-1.7b" : "gpu";
  }
  std::string CheckAudio() {
    struct ProbeGuard { bool& flag; ~ProbeGuard() { flag = false; } } guard{in_probe};
    in_probe = true;
    // Generated locally during preparation by Windows speech synthesis.
    std::ifstream input(root/"probe.pcm",std::ios::binary);
    std::vector<int16_t> pcm(16000*5);
    input.read(reinterpret_cast<char*>(pcm.data()),pcm.size()*sizeof(int16_t));
    pcm.resize(input.gcount()/sizeof(int16_t));
    if(pcm.empty())throw std::runtime_error("probe-audio");
    std::vector<float> wave;
    for(auto s:pcm)wave.push_back(s/32768.f);
    // On a driver cache miss the other helper may still be compiling shaders.
    // Require a correct and fast repeat, with two bounded retries.
    bool fast=false;
    const ULONGLONG speed_limit = is_17b ? 800 : 500;
    for(int trial=0;trial<4;++trial) {
      const auto start=GetTickCount64();
      auto text=Transcribe(wave.data(),static_cast<int>(wave.size()),true);
      if(text.find("你好")==std::string::npos && text.find("Hello")==std::string::npos &&
         text.find("hello")==std::string::npos)throw std::runtime_error("probe-transcript");
      if(trial && GetTickCount64()-start<=speed_limit) { fast=true; break; }
    }
    if(!fast)throw std::runtime_error("slow-asr");
    // Pre-warm all remaining canonical Vulkan encoder compute buckets during
    // background startup so no arbitrary utterance length (0-15 s) ever hits an
    // uncompiled pipeline or mid-utterance timeout fallback (including 2.5 s
    // even if probe.pcm itself exceeded 2.5 s).
    const size_t warmed = CanonicalBucket(wave.size());
    for (const size_t bucket_samples : kCanonicalBuckets) {
      if (bucket_samples == warmed) continue;
      std::vector<float> padded(bucket_samples, 0.0f);
      const size_t copy_n = std::min(wave.size(), bucket_samples);
      std::copy(wave.begin(), wave.begin() + copy_n, padded.begin());
      try { Transcribe(padded.data(), static_cast<int>(padded.size()), true); } catch(...) {}
    }
    return is_17b ? "gpu-1.7b" : "gpu";
  }
  std::string Run(const unsigned char* bytes,size_t length) override {
    if(!length || length%sizeof(float))return {};
    std::vector<float> wave(length/sizeof(float));
    std::memcpy(wave.data(),bytes,length);
    return Transcribe(wave.data(),static_cast<int>(wave.size()));
  }
};
}
Backend LoadSpeech(const std::filesystem::path& root,const std::string& hints,volatile LONG* cancelled,bool is_17b) {
  return std::make_unique<Speech>(root,hints,cancelled,is_17b);
}
