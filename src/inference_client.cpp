#include "inference_client.hpp"
#include "inference_wire.hpp"
#include "inference_assets.hpp"
#include "smart_correction.hpp"
#include "windows_paths.hpp"
#include "utf8.hpp"
#include <algorithm>
#include <cstring>

namespace fs=std::filesystem;

struct InferenceClient::Process {
  HANDLE mapping=nullptr,request=nullptr,done=nullptr,child=nullptr;
  InferenceWire* wire=nullptr;
  ULONGLONG started=GetTickCount64();
  ULONGLONG last_activity=started;
  bool ready=false,discard_reply=false,in_flight=false;
  ~Process() {
    if(child && WaitForSingleObject(child,0)==WAIT_TIMEOUT)TerminateProcess(child,1);
    if(wire)UnmapViewOfFile(wire);
    for(auto h:{mapping,request,done,child})if(h)CloseHandle(h);
  }
  bool Launch(const fs::path& dir,InferenceKind kind,const std::string& hints,bool is_17b=false) {
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(InferenceWire),nullptr);
    request=CreateEventW(&sa,FALSE,FALSE,nullptr);
    done=CreateEventW(&sa,FALSE,FALSE,nullptr);
    if(!mapping || !request || !done)return false;
    wire=static_cast<InferenceWire*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(InferenceWire)));
    if(!wire || dir.native().size()>=std::size(wire->directory) || hints.size()>=sizeof(wire->hints))return false;
    std::copy(dir.native().begin(),dir.native().end(),wire->directory);
    std::copy(hints.begin(),hints.end(),wire->hints);
    const auto parent=ExecutableDirectory();
    if(parent.empty())return false;
    const auto exe=parent+L"\\voiceime_inference.exe";
    const wchar_t* mode = kind==InferenceKind::Polish ? L"\" polish" : (is_17b ? L"\" asr17b" : L"\" asr");
    std::wstring command=L"\""+exe+mode;
    HANDLE inherited[]={mapping,request,done};
    for(auto h:inherited)command+=L" "+std::to_wstring(reinterpret_cast<uintptr_t>(h));
    SIZE_T size=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&size);
    std::vector<unsigned char> buffer(size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb=sizeof(startup);
    startup.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if(!InitializeProcThreadAttributeList(startup.lpAttributeList,1,0,&size))return false;
    PROCESS_INFORMATION pi{};
    const bool ok=UpdateProcThreadAttribute(startup.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited,sizeof(inherited),nullptr,nullptr) &&
        CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,
          EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW,nullptr,parent.c_str(),&startup.StartupInfo,&pi);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if(!ok)return false;
    CloseHandle(pi.hThread);
    child=pi.hProcess;
    return true;
  }
  DWORD Wait(DWORD timeout) const {
    const HANDLE handles[]={done,child};
    return WaitForMultipleObjects(2,handles,FALSE,timeout);
  }
  std::string Result() const {
    if(wire->bytes>sizeof(wire->payload))return {};
    return {reinterpret_cast<const char*>(wire->payload),wire->bytes};
  }
};

static bool IsReadyStatus(const std::string& s) {
  return s == "gpu" || s == "gpu-1.7b" || s == "cpu";
}

static bool IsCapabilityFailure(const std::string& reason) {
  return reason == "no-discrete-device" || reason == "slow-asr" || reason == "asr-model" ||
         reason == "asr-init" || reason == "file" || reason == "library" ||
         reason == "integrity" || reason == "unexpected-library" || reason == "probe" ||
         reason == "probe-audio" || reason == "probe-transcript";
}

InferenceClient::InferenceClient(InferenceKind kind):kind_(kind){}
InferenceClient::~InferenceClient() {
  std::unique_ptr<Process> owned;
  {
    std::lock_guard<std::mutex> lock(cancel_mu_);
    owned = std::move(process_);
  }
}
bool InferenceClient::HasModelPack(const char* folder) const {
  std::error_code ec;
  const auto exe = ExecutableDirectory();
  const auto shared = VoiceUserDataDirectory();
  if (!models_.empty() && fs::is_directory(models_ / folder, ec)) return true;
  if (!exe.empty() && fs::is_directory(fs::path(exe) / L"models" / folder, ec)) return true;
  if (!shared.empty() && fs::is_directory(fs::path(shared) / L"models" / folder, ec)) return true;
  return false;
}
void InferenceClient::Start(const fs::path& models,const std::string& hints) noexcept {
  try {
    models_=models;hints_=hints;
    Launch();
  } catch(...) {
    std::unique_ptr<Process> owned;
    std::lock_guard<std::mutex> lock(cancel_mu_);
    owned = std::move(process_);
  }
}
void InferenceClient::Retire(const std::string& reason) {
  const bool was_17b = kind_ == InferenceKind::Asr && active_17b_ && prefer_17b_;
  {
    std::unique_ptr<Process> owned;
    std::lock_guard<std::mutex> lock(cancel_mu_);
    owned = std::move(process_);
  }
  active_17b_ = false;
  // Only demote from 1.7B to 0.6B on hardware/model capability failures when
  // a 0.6B pack actually exists on disk; transient failures retry 1.7B.
  const bool fallback_from_17b = was_17b && IsCapabilityFailure(reason) && HasModelPack(asr_folder);
  if (fallback_from_17b) {
    prefer_17b_ = false;
    failures_ = 0;
    retry_at_ = 0;
    Launch();
    return;
  }
  status_=reason;
  // Retry only at an utterance boundary. Repeated failures are spaced out,
  // including when idle release is disabled.
  constexpr unsigned backoff[]={1000,10000,60000,300000};
  retry_at_=GetTickCount64()+backoff[failures_];
  if(failures_+1<std::size(backoff))++failures_;
}
bool InferenceClient::BeginUtterance() {
  if(!process_ && retry_at_ && GetTickCount64()>=retry_at_)Launch();
  return Ready();
}
void InferenceClient::Launch() noexcept {
  try {
    const auto exe=ExecutableDirectory();
    const auto shared=VoiceUserDataDirectory();
    std::vector<fs::path> roots;
    if (!models_.empty()) roots.push_back(models_);
    if (!exe.empty()) roots.push_back(fs::path(exe) / L"models");
    if (!shared.empty()) roots.push_back(fs::path(shared) / L"models");
    fs::path dir;
    bool is_17b = false;
    for (const auto& r : roots) {
      if (kind_ == InferenceKind::Asr) {
        if (prefer_17b_ && fs::is_directory(r / asr_17b_folder)) {
          dir = r / asr_17b_folder;
          is_17b = true;
          break;
        }
        if (fs::is_directory(r / asr_folder)) {
          dir = r / asr_folder;
          break;
        }
        if (!prefer_17b_ && fs::is_directory(r / asr_17b_folder)) {
          dir = r / asr_17b_folder;
          is_17b = true;
          break;
        }
      } else if (fs::is_directory(r / polish_folder)) {
        dir = r / polish_folder;
        break;
      }
    }
    if(dir.empty()) {Retire("unavailable");return;}
    auto instance=std::make_unique<Process>();
    if(!instance->Launch(fs::absolute(dir),kind_,hints_,is_17b)) {Retire("launch-failed");return;}
    {
      std::lock_guard<std::mutex> lock(cancel_mu_);
      process_=std::move(instance);
    }
    active_17b_=is_17b;
    status_="warming";
  } catch(...) {Retire("launch-failed");}
}
void InferenceClient::CancelInFlight() noexcept {
  std::lock_guard<std::mutex> lock(cancel_mu_);
  if (process_ && process_->wire && process_->in_flight) {
    InterlockedExchange(&process_->wire->cancelled, 1);
  }
}
bool InferenceClient::Draining() const {return process_ && process_->discard_reply;}
bool InferenceClient::Ready() {
  if(!process_)return false;
  if(process_->ready && WaitForSingleObject(process_->child,0)==WAIT_TIMEOUT)return true;
  const auto wait=process_->Wait(0);
  if(process_->discard_reply) {
    // Never read the obsolete payload or wait for it on a new utterance.
    // Reuse the loaded model only once it acknowledges cancellation.
    if(wait==WAIT_TIMEOUT && GetTickCount64()-process_->started<500)return false;
    if(wait!=WAIT_OBJECT_0) {Retire(wait==WAIT_TIMEOUT?"timeout":"crashed");return false;}
    process_->discard_reply=false;
    process_->last_activity=GetTickCount64();
    status_=active_17b_?"gpu-1.7b":"gpu";failures_=0;
    return process_->ready=true;
  }
  const ULONGLONG ready_limit = (status_ == "priming") ? 5000 : 90000;
  if(wait==WAIT_TIMEOUT && GetTickCount64()-process_->started<ready_limit)return false;
  if(wait==WAIT_OBJECT_0) {
    status_=process_->Result();
    if(IsReadyStatus(status_)) {
      process_->last_activity=GetTickCount64();
      return process_->ready=true;
    }
  }
  if(wait!=WAIT_OBJECT_0)status_=wait==WAIT_TIMEOUT?"warmup-timeout":"probe-failed";
  Retire(status_);return false;
}
void InferenceClient::PrimeAfterIdle() {
  if(kind_!=InferenceKind::Asr || !Ready())return;
  auto& p=*process_;
  const auto now=GetTickCount64();
  // Only ping after genuine deep GPU sleep (>= 2 minutes idle), not every 3 s.
  if(now-p.last_activity<120000)return;
  // Wake a sleeping GPU with one lightweight local calibration signal while
  // the CPU is already taking dictation.
  InterlockedExchange(&p.wire->cancelled, 0);
  p.wire->bytes=0;
  p.started=now;
  p.ready=false;
  status_="priming";
  if(!SetEvent(p.request))Retire("crashed");
}
std::string InferenceClient::Request(const void* data,size_t bytes,unsigned timeout_ms,bool* succeeded,
                                     const std::atomic<bool>* external_cancel) {
  if(succeeded)*succeeded=false;
  if(!bytes || bytes>sizeof(InferenceWire::payload))return {};
  if(external_cancel && external_cancel->load(std::memory_order_acquire))return {};
  if(process_ && !process_->ready && status_=="priming") {
    // Allow a brief in-flight GPU wake ping to finish instead of immediately
    // falling back to a ~1.5 s CPU decode.
    const auto wait_prime=process_->Wait(std::min<unsigned>(timeout_ms,250));
    if(wait_prime==WAIT_OBJECT_0) {
      status_=process_->Result();
      if(IsReadyStatus(status_)) {
        process_->last_activity=GetTickCount64();
        process_->ready=true;
      } else Retire(status_);
    } else if(wait_prime!=WAIT_TIMEOUT) {
      Retire("probe-failed");
    }
  }
  if(!Ready())return {};
  auto& p=*process_;
  {
    std::lock_guard<std::mutex> lock(cancel_mu_);
    if(external_cancel && external_cancel->load(std::memory_order_acquire))return {};
    InterlockedExchange(&p.wire->cancelled,0);
    p.in_flight=true;
  }
  std::memcpy(p.wire->payload,data,bytes);
  p.wire->bytes=static_cast<std::uint32_t>(bytes);
  const auto wait=SetEvent(p.request)?p.Wait(timeout_ms):WAIT_FAILED;
  {
    std::lock_guard<std::mutex> lock(cancel_mu_);
    p.in_flight=false;
  }
  if(wait==WAIT_TIMEOUT && kind_==InferenceKind::Polish && (status_=="gpu" || status_=="gpu-1.7b")) {
    // Stop at the next token boundary without reloading the entire 4B model.
    InterlockedExchange(&p.wire->cancelled,1);
    p.discard_reply=true;p.ready=false;p.started=GetTickCount64();
    status_="timeout";
    return {};
  }
  if(wait==WAIT_OBJECT_0) {
    if(p.wire->bytes>sizeof(p.wire->payload)) {Retire("corrupt");return {};}
    failures_=0;
    p.last_activity=GetTickCount64();
    const bool aborted = InterlockedCompareExchange(&p.wire->cancelled, 0, 0) != 0;
    if(succeeded)*succeeded=!aborted;
    return aborted ? std::string{} : p.Result();
  }
  Retire(wait==WAIT_TIMEOUT?"timeout":"crashed");
  return {};
}
std::string InferenceClient::Decode(const std::vector<float>& wave,bool* succeeded,
                                    const std::atomic<bool>* external_cancel) {
  bool ok=false;
  const unsigned timeout = wave.size()<=80000 ? (active_17b_ ? 2500u : 1500u) : (active_17b_ ? 5000u : 3500u);
  auto text=Request(wave.data(),wave.size()*sizeof(float),timeout,&ok,external_cancel);
  if(!ok) {
    if(succeeded)*succeeded=false;
    return {};
  }
  if(text.find_first_not_of(" \r\n\t")==std::string::npos) {
    if(succeeded)*succeeded=true;
    return {};
  }
  if(!CanCorrect(text)) {
    if(succeeded)*succeeded=false;
    return {};
  }
  if(succeeded)*succeeded=true;
  return text;
}
std::string InferenceClient::Correct(const std::string& source,std::string& status,std::string* test_candidate,
                                     unsigned min_deadline_ms,const std::atomic<bool>* external_cancel) {
  status="ineligible";
  if(!CanCorrect(source))return source;
  if(!Ready()) {status=status_;return source;}
  // Longer phrases, especially those containing spoken numbers, may
  // require many decode tokens. All parts share one deadline.
  const unsigned base_budget = CodePointCount(source)<=30 ? 500u : 1500u;
  const auto deadline=GetTickCount64()+std::max(base_budget, min_deadline_ms);
  std::string output;
  bool rejected=false;
  for(size_t pos=0;pos<source.size();) {
    auto remaining=source.size()-pos;
    size_t size=remaining;
    if(remaining>480) {
      size=0;
      for(auto sep:{"。","！","？","\n"}) {
        auto idx=source.rfind(sep,pos+476);
        if(idx!=std::string::npos && idx>=pos)size=std::max(size,idx-pos+std::strlen(sep));
      }
      if(!size) {status="boundary";return source;}
    }
    const auto part=source.substr(pos,size);
    const auto now=GetTickCount64();
    if(now>=deadline) {status="timeout";return source;}
    bool part_ok=false;
    auto candidate=Request(part.data(),part.size(),static_cast<unsigned>(deadline-now),&part_ok,external_cancel);
    if(test_candidate)*test_candidate+=candidate;
    if(!part_ok) {
      status=IsReadyStatus(status_) ? "cancelled" : status_;
      return source;
    }
    if(candidate.empty()) {status=process_ && !Draining()?"invalid":status_;return source;}
    if(SafeCorrection(part,candidate,hints_))output+=candidate;
    else {rejected=true;output+=part;}
    pos+=size;
  }
  if(!SafeCorrection(source,output,hints_)) {status="protected";return source;}
  status=output!=source?"accepted":rejected?"protected":"unchanged";
  return output;
}
