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
  bool ready=false,discard_reply=false;
  ~Process() {
    if(child && WaitForSingleObject(child,0)==WAIT_TIMEOUT)TerminateProcess(child,1);
    if(wire)UnmapViewOfFile(wire);
    for(auto h:{mapping,request,done,child})if(h)CloseHandle(h);
  }
  bool Launch(const fs::path& dir,InferenceKind kind,const std::string& hints) {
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
    std::wstring command=L"\""+exe+(kind==InferenceKind::Asr?L"\" asr":L"\" polish");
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

InferenceClient::InferenceClient(InferenceKind kind):kind_(kind){}
InferenceClient::~InferenceClient()=default;
void InferenceClient::Start(const fs::path& models,const std::string& hints) noexcept {
  try {
    models_=models;hints_=hints;
    Launch();
  } catch(...) {process_.reset();}
}
void InferenceClient::Retire(const std::string& reason) {
  process_.reset();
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
    const auto folder=kind_==InferenceKind::Asr?asr_folder:polish_folder;
    auto dir=models_/folder;
    const auto exe=ExecutableDirectory();
    if(!fs::is_directory(dir) && !exe.empty())dir=fs::path(exe)/L"models"/folder;
    const auto shared=VoiceUserDataDirectory();
    if(!fs::is_directory(dir) && !shared.empty())dir=fs::path(shared)/L"models"/folder;
    if(!fs::is_directory(dir)) {Retire("unavailable");return;}
    auto instance=std::make_unique<Process>();
    if(!instance->Launch(fs::absolute(dir),kind_,hints_)) {Retire("launch-failed");return;}
    process_=std::move(instance);status_="warming";
  } catch(...) {Retire("launch-failed");}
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
    status_="gpu";failures_=0;
    return process_->ready=true;
  }
  const ULONGLONG ready_limit = (status_ == "priming") ? 5000 : 90000;
  if(wait==WAIT_TIMEOUT && GetTickCount64()-process_->started<ready_limit)return false;
  if(wait==WAIT_OBJECT_0) {
    status_=process_->Result();
    if(status_=="gpu" || status_=="cpu") {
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
  p.wire->bytes=0;
  p.started=now;
  p.ready=false;
  status_="priming";
  if(!SetEvent(p.request))Retire("crashed");
}
std::string InferenceClient::Request(const void* data,size_t bytes,unsigned timeout_ms) {
  if(!bytes || bytes>sizeof(InferenceWire::payload))return {};
  if(process_ && !process_->ready && status_=="priming") {
    // Allow a brief in-flight GPU wake ping to finish instead of immediately
    // falling back to a ~1.5 s CPU decode.
    const auto wait_prime=process_->Wait(std::min<unsigned>(timeout_ms,250));
    if(wait_prime==WAIT_OBJECT_0) {
      status_=process_->Result();
      if(status_=="gpu" || status_=="cpu") {
        process_->last_activity=GetTickCount64();
        process_->ready=true;
      } else Retire(status_);
    } else if(wait_prime!=WAIT_TIMEOUT) {
      Retire("probe-failed");
    }
  }
  if(!Ready())return {};
  auto& p=*process_;
  InterlockedExchange(&p.wire->cancelled,0);
  std::memcpy(p.wire->payload,data,bytes);
  p.wire->bytes=static_cast<std::uint32_t>(bytes);
  const auto wait=SetEvent(p.request)?p.Wait(timeout_ms):WAIT_FAILED;
  if(wait==WAIT_TIMEOUT && kind_==InferenceKind::Polish && status_=="gpu") {
    // Stop at the next token boundary without reloading the entire 4B model.
    InterlockedExchange(&p.wire->cancelled,1);
    p.discard_reply=true;p.ready=false;p.started=GetTickCount64();
    status_="timeout";
    return {};
  }
  if(wait==WAIT_OBJECT_0) {
    if(p.wire->bytes>sizeof(p.wire->payload)) {Retire("corrupt");return {};}
    failures_=0;
    p.last_activity=GetTickCount64();return p.Result();
  }
  Retire(wait==WAIT_TIMEOUT?"timeout":"crashed");
  return {};
}
std::string InferenceClient::Decode(const std::vector<float>& wave) {
  auto text=Request(wave.data(),wave.size()*sizeof(float),wave.size()<=80000?1500:3500);
  return CanCorrect(text)?text:std::string{};
}
std::string InferenceClient::Correct(const std::string& source,std::string& status,std::string* test_candidate) {
  status="ineligible";
  if(!CanCorrect(source))return source;
  if(!Ready()) {status=status_;return source;}
  // Longer phrases, especially those containing spoken numbers, may
  // require many decode tokens. All parts share one deadline.
  const auto deadline=GetTickCount64()+(CodePointCount(source)<=30?500:1500);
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
    auto candidate=Request(part.data(),part.size(),static_cast<unsigned>(deadline-now));
    if(test_candidate)*test_candidate+=candidate;
    if(candidate.empty()) {status=process_ && !Draining()?"invalid":status_;return source;}
    if(SafeCorrection(part,candidate,hints_))output+=candidate;
    else {rejected=true;output+=part;}
    pos+=size;
  }
  if(!SafeCorrection(source,output,hints_)) {status="protected";return source;}
  status=output!=source?"accepted":rejected?"protected":"unchanged";
  return output;
}
