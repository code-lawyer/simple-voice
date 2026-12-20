#include "inference_backend.hpp"
#include "inference_assets.hpp"
#include "smart_correction.hpp"
#include "llama.h"
#include <algorithm>
#include <exception>
#include <thread>
#include <vector>

namespace {
class Polish final:public InferenceBackend {
  HMODULE ggml,base,lib;
  IMPORT(ggml,ggml_backend_load_all_from_path);
  IMPORT(ggml,ggml_backend_dev_count);
  IMPORT(ggml,ggml_backend_dev_get);
  IMPORT(base,ggml_backend_dev_type);
  IMPORT(base,ggml_backend_dev_memory);
  IMPORT(lib,llama_backend_init);
  IMPORT(lib,llama_backend_free);
  IMPORT(lib,llama_model_default_params);
  IMPORT(lib,llama_model_load_from_file);
  IMPORT(lib,llama_model_get_vocab);
  IMPORT(lib,llama_model_free);
  IMPORT(lib,llama_context_default_params);
  IMPORT(lib,llama_init_from_model);
  IMPORT(lib,llama_get_memory);
  IMPORT(lib,llama_memory_clear);
  IMPORT(lib,llama_tokenize);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  IMPORT(lib,llama_decode);
#pragma GCC diagnostic pop
  IMPORT(lib,llama_get_logits_ith);
  IMPORT(lib,llama_vocab_n_tokens);
  IMPORT(lib,llama_vocab_is_eog);
  IMPORT(lib,llama_token_to_piece);
  IMPORT(lib,llama_free);
  llama_model* model=nullptr;
  llama_context* context=nullptr;
  const llama_vocab* vocab=nullptr;
  ggml_backend_dev_t devices[2]{};
  std::string names;
  volatile LONG* cancelled;
  std::filesystem::path model_path;
  std::vector<std::pair<size_t,ggml_backend_dev_t>> candidates;

  std::string Generate(const std::string& text,const std::string& hints,bool check_cancel=true) {
    const auto prompt=DictationPrompt(text,hints);
    // Keep prompt strictly inside cp.n_batch (1536) leaving >= 512 tokens in
    // n_ctx (2048) for generation; never submit a batch larger than cp.n_batch.
    std::vector<llama_token> tokens(1536);
    int n=llama_tokenize(vocab,prompt.data(),static_cast<int>(prompt.size()),tokens.data(),
                         static_cast<int>(tokens.size()),true,true);
    if(n<=0)return {};
    // Clear KV and recurrent state between utterances, including cancelled or
    // malformed generations. Never carry user text into the next prompt.
    llama_memory_clear(llama_get_memory(context),true);
    std::string out;
    const auto end=llama_vocab_n_tokens(vocab);
    for(int i=0;i<384;++i) {
      // Release the only correction channel at the next token boundary.
      // Never return a partial generation, even if it resembles valid text.
      if(check_cancel && cancelled && InterlockedCompareExchange(cancelled,0,0))return {};
      llama_batch batch{};
      batch.n_tokens=n;
      batch.token=tokens.data();
      if(llama_decode(context,batch)!=0)throw std::runtime_error("polish-decode");
      const float* logits=llama_get_logits_ith(context,-1);
      if(!logits || end<=0)return {};
      const auto token=static_cast<llama_token>(std::max_element(logits,logits+end)-logits);
      if(llama_vocab_is_eog(vocab,token))return out;
      char buf[256];
      const auto length=llama_token_to_piece(vocab,token,buf,sizeof(buf),0,true);
      if(length<=0 || length>static_cast<int>(sizeof(buf)))return {};
      out.append(buf,length);
      const auto close=out.find("</dictate>");
      if(close!=std::string::npos)return out.substr(0,close);
      if(out.size()>text.size()*3+96)return {};
      tokens[0]=token;
      n=1;
    }
    return {}; // never treat a length stop as a complete answer
  }
 public:
  Polish(const std::filesystem::path& root,const std::string& hints,volatile LONG* stop)
    :ggml(Library(root,L"ggml.dll")),base(Library(root,L"ggml-base.dll")),
     lib(Library(root,L"llama.dll")),names(hints),cancelled(stop) {
    ggml_backend_load_all_from_path(root.u8string().c_str());
    llama_backend_init();
    model_path=root/polish_files[0].name;
    for(size_t i=0;i<ggml_backend_dev_count();++i) {
      auto d=ggml_backend_dev_get(i);
      if(ggml_backend_dev_type(d)!=GGML_BACKEND_DEVICE_TYPE_GPU)continue;
      size_t available=0,total=0;
      ggml_backend_dev_memory(d,&available,&total);
      // Leave room for ASR even if the two processes start concurrently.
      if(available>=4300ull*1024*1024)candidates.emplace_back(available,d);
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](auto a,auto b){return a.first>b.first;});
    MEMORYSTATUSEX memory{sizeof(memory)};
    if(GlobalMemoryStatusEx(&memory) && memory.ullAvailPhys>=6ull*1024*1024*1024)
      candidates.emplace_back(0,nullptr);
    if(candidates.empty())throw std::runtime_error("insufficient-memory");
  }
  void Load(ggml_backend_dev_t device) {
    devices[0]=device;
    auto mp=llama_model_default_params();
    mp.n_gpu_layers=devices[0]?-1:0;
    mp.devices=devices;
    model=llama_model_load_from_file(model_path.u8string().c_str(),mp);
    if(!model)throw std::runtime_error("polish-model");
    vocab=llama_model_get_vocab(model);
    auto cp=llama_context_default_params();
    const int threads=std::clamp<int>(static_cast<int>(std::thread::hardware_concurrency()),2,6);
    cp.n_ctx=2048;cp.n_batch=1536;cp.n_threads=threads;cp.n_threads_batch=threads;
    context=llama_init_from_model(model,cp);
    if(!vocab || !context)throw std::runtime_error("polish-context");
  }
  void Release() {
    if(context)llama_free(context);
    if(model)llama_model_free(model);
    context=nullptr;model=nullptr;vocab=nullptr;
  }
  ~Polish() override {Release();llama_backend_free();}
  std::string Probe() override {
    std::exception_ptr failure;
    for(const auto& entry:candidates) {
      try {Load(entry.second);return CheckText();}
      catch(...) {failure=std::current_exception();Release();}
    }
    std::rethrow_exception(failure);
  }
  std::string CheckText() {
    const std::string input="请检查这个文件，先不要提交。";
    for(int trial=0;trial<4;++trial) {
      const auto start=GetTickCount64();
      auto result=Generate(input,{},false);
      if(!SafeCorrection(input,result))throw std::runtime_error("probe-content");
      if(trial && GetTickCount64()-start<=450)return devices[0]?"gpu":"cpu";
    }
    throw std::runtime_error("slow-polish");
  }
  std::string Run(const unsigned char* bytes,size_t length) override {
    if(length>480)return {};
    return Generate(std::string(reinterpret_cast<const char*>(bytes),length),names);
  }
};
}
Backend LoadPolish(const std::filesystem::path& root,const std::string& hints,volatile LONG* cancelled) {
  return std::make_unique<Polish>(root,hints,cancelled);
}
