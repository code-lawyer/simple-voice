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
  transcribe_session* session=nullptr;
  std::filesystem::path root;
  std::vector<std::string> vocabulary;
  std::vector<const char*> names;
  std::vector<std::pair<uint64_t,transcribe_device_t>> devices;

  std::string Transcribe(const float* wave,int count,bool probe=false) {
    transcribe_run_params params;
    transcribe_run_params_init(&params);
    if(!probe && !names.empty()) {
      params.vocabulary=names.data();
      params.n_vocabulary=static_cast<int>(names.size());
    }
    if(transcribe_run(session,wave,count,&params)!=TRANSCRIBE_OK)throw std::runtime_error("asr-run");
    auto text=transcribe_full_text(session);
    return text?text:"";
  }
 public:
  Speech(const std::filesystem::path& directory,const std::string& hints)
      :lib(Library(directory,L"transcribe.dll")),root(directory) {
    if(transcribe_init_backends(root.u8string().c_str())!=TRANSCRIBE_OK)throw std::runtime_error("asr-init");
    for(int i=0;i<transcribe_device_count();++i) {
      auto device=transcribe_device_get(i);
      transcribe_device_info info;
      transcribe_device_info_init(&info);
      if(transcribe_device_get_info(device,&info)!=TRANSCRIBE_OK ||
         info.device_type!=TRANSCRIBE_DEVICE_TYPE_GPU || info.memory_free<1500ull*1024*1024)continue;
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
    if(session)return CheckAudio();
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
      if(transcribe_open((root/asr_files[0].name).u8string().c_str(),&load,&params,&session)!=TRANSCRIBE_OK)
        continue;
      try {return CheckAudio();}
      catch(...) {failure=std::current_exception();transcribe_close(session);session=nullptr;}
    }
    if(failure)std::rethrow_exception(failure);
    throw std::runtime_error("asr-model");
  }
  std::string CheckAudio() {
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
    for(int trial=0;trial<4;++trial) {
      const auto start=GetTickCount64();
      auto text=Transcribe(wave.data(),static_cast<int>(wave.size()),true);
      if(text.find("你好")==std::string::npos && text.find("Hello")==std::string::npos &&
         text.find("hello")==std::string::npos)throw std::runtime_error("probe-transcript");
      if(trial && GetTickCount64()-start<=500)return "gpu";
    }
    throw std::runtime_error("slow-asr");
  }
  std::string Run(const unsigned char* bytes,size_t length) override {
    if(!length || length%sizeof(float))return {};
    std::vector<float> wave(length/sizeof(float));
    std::memcpy(wave.data(),bytes,length);
    return Transcribe(wave.data(),static_cast<int>(wave.size()));
  }
};
}
Backend LoadSpeech(const std::filesystem::path& root,const std::string& hints) {
  return std::make_unique<Speech>(root,hints);
}
