#include "inference_assets.hpp"
#include "inference_backend.hpp"
#include "inference_wire.hpp"
#include "windows_paths.hpp"
#include "utf8.hpp"
#include <bcrypt.h>
#include <dxgi.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace fs=std::filesystem;
namespace {
unsigned Capacity() {
  unsigned flags=0;
  MEMORYSTATUSEX memory{sizeof(memory)};
  if(GlobalMemoryStatusEx(&memory) && memory.ullAvailPhys>=6ull*1024*1024*1024)flags|=2;
  IDXGIFactory1* factory=nullptr;
  if(SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),reinterpret_cast<void**>(&factory)))) {
    IDXGIAdapter1* adapter=nullptr;
    for(UINT i=0;factory->EnumAdapters1(i,&adapter)==S_OK;++i) {
      DXGI_ADAPTER_DESC1 info{};
      if(SUCCEEDED(adapter->GetDesc1(&info)) && !(info.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)) {
        if(info.DedicatedVideoMemory>=1500ull*1024*1024)flags|=1;
        if(info.DedicatedVideoMemory>=2600ull*1024*1024)flags|=4;
        if(info.DedicatedVideoMemory>=4300ull*1024*1024)flags|=2;
      }
      adapter->Release();
    }
    factory->Release();
  }
  return flags;
}
// Keep each read lock through model use. Do not trust a manifest beside the
// downloaded files. ggml discovers plug-ins, so reject extra DLLs as well.
// Large read-only weight files (>= 64 MiB) may reuse a user-private verification
// stamp keyed by NTFS file identity (volume, file index, size, mtime) and the
// compile-time SHA-256 digest; executable DLLs are always hashed on every start.
class VerifiedFiles {
 public:
  ~VerifiedFiles() { for(auto handle:files_)CloseHandle(handle); }
  template<size_t N> void Verify(const fs::path& root,const Resource (&resources)[N],
                                 const wchar_t* cache_name,bool allow_cache) {
    const auto cache_path=CachePath(cache_name);
    auto cache=allow_cache?LoadCache(cache_path):std::map<std::string,std::string>{};
    bool cache_dirty=false;
    std::set<fs::path> allowed;
    for(const auto& file:resources) {
      auto path=root/file.name;
      allowed.insert(path);
      auto handle=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
      if(handle==INVALID_HANDLE_VALUE)throw std::runtime_error("file");
      files_.push_back(handle);
      BY_HANDLE_FILE_INFORMATION info{};
      if(!GetFileInformationByHandle(handle,&info) || (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("integrity");
      const uint64_t size=(static_cast<uint64_t>(info.nFileSizeHigh)<<32)|info.nFileSizeLow;
      const bool cacheable=size>=64ull*1024*1024 && _wcsicmp(path.extension().c_str(),L".dll")!=0;
      const std::string stamp=cacheable?Stamp(path,info,file.sha):std::string{};
      if(cacheable && allow_cache) {
        const auto it=cache.find(file.name);
        if(it!=cache.end() && it->second==stamp)continue;
      }
      if(Digest(handle)!=file.sha)throw std::runtime_error("integrity");
      if(cacheable) {
        cache[file.name]=stamp;
        cache_dirty=true;
      }
    }
    for(const auto& f:fs::directory_iterator(root))
      if(!_wcsicmp(f.path().extension().c_str(),L".dll") && !allowed.count(f.path()))
        throw std::runtime_error("unexpected-library");
    if(cache_dirty && !cache_path.empty())SaveCache(cache_path,cache);
  }
 private:
  std::vector<HANDLE> files_;
  static fs::path CachePath(const wchar_t* name) {
    if(!name || !*name)return {};
    const auto dir=VoiceUserDataDirectory();
    if(dir.empty())return {};
    return fs::path(dir)/name;
  }
  static std::string Stamp(const fs::path& path,const BY_HANDLE_FILE_INFORMATION& info,const char* sha) {
    std::ostringstream out;
    out<<info.dwVolumeSerialNumber<<'|'<<info.nFileIndexHigh<<':'<<info.nFileIndexLow<<'|'
       <<info.nFileSizeHigh<<':'<<info.nFileSizeLow<<'|'
       <<info.ftLastWriteTime.dwHighDateTime<<':'<<info.ftLastWriteTime.dwLowDateTime<<'|'
       <<sha<<'|'<<WideToUtf8(path.wstring());
    return out.str();
  }
  static std::map<std::string,std::string> LoadCache(const fs::path& path) {
    std::map<std::string,std::string> entries;
    if(path.empty())return entries;
    std::ifstream in(path,std::ios::binary);
    std::string line;
    while(std::getline(in,line)) {
      if(!line.empty() && line.back()=='\r')line.pop_back();
      const auto tab=line.find('\t');
      if(tab!=std::string::npos)entries[line.substr(0,tab)]=line.substr(tab+1);
    }
    return entries;
  }
  static void SaveCache(const fs::path& path,const std::map<std::string,std::string>& entries) {
    std::error_code ec;
    fs::create_directories(path.parent_path(),ec);
    if(ec)return;
    const auto temp=path.wstring()+L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    {
      std::ofstream out(fs::path(temp),std::ios::binary|std::ios::trunc);
      if(!out)return;
      for(const auto& kv:entries) out<<kv.first<<'\t'<<kv.second<<'\n';
      out.flush();
      if(!out)return;
    }
    if(!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))DeleteFileW(temp.c_str());
  }
  static std::string Digest(HANDLE file) {
    std::vector<unsigned char> buffer(1024*1024);
    BCRYPT_ALG_HANDLE algorithm=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    unsigned char bytes[32]{};
    bool ok=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0 &&
            BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0;
    while(ok) {
      DWORD length=0;
      ok=ReadFile(file,buffer.data(),static_cast<DWORD>(buffer.size()),&length,nullptr)!=FALSE;
      if(!length || !ok)break;
      ok=BCryptHashData(hash,buffer.data(),length,0)>=0;
    }
    if(ok)ok=BCryptFinishHash(hash,bytes,sizeof(bytes),0)>=0;
    if(hash)BCryptDestroyHash(hash);
    if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);
    if(!ok)return {};
    const char hex[]="0123456789abcdef";
    std::string result;
    for(auto b:bytes) {result+=hex[b>>4];result+=hex[b&15];}
    return result;
  }
};
}

int wmain(int argc,wchar_t** argv) {
  SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
  if(argc==2 && !wcscmp(argv[1],L"capacity")) {std::printf("%u\n",Capacity());return 0;}
  if((argc!=5 && argc!=3) ||
     (wcscmp(argv[1],L"asr") && wcscmp(argv[1],L"asr17b") && wcscmp(argv[1],L"polish")))return 2;
  const bool asr17b=!wcscmp(argv[1],L"asr17b");
  const bool asr=asr17b || !wcscmp(argv[1],L"asr");
  const auto handle=[](const wchar_t* s){return reinterpret_cast<HANDLE>(wcstoull(s,nullptr,10));};
  InferenceWire* wire=nullptr;
  if(argc==5) {
    wire=static_cast<InferenceWire*>(MapViewOfFile(handle(argv[2]),FILE_MAP_WRITE,0,0,sizeof(InferenceWire)));
    if(!wire || wire->directory[std::size(wire->directory)-1] || wire->hints[sizeof(wire->hints)-1])return 2;
  }
  try {
    auto root=fs::absolute(wire?wire->directory:argv[2]).lexically_normal();
    if(!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS) ||
       !AddDllDirectory(root.c_str()))return 3;
    SetEnvironmentVariableW(L"GGML_BACKEND_PATH",nullptr);
    VerifiedFiles files;
    if(asr17b)files.Verify(root,asr_17b_files,L"inference-verify-asr17b.cache",wire!=nullptr);
    else if(asr)files.Verify(root,asr_files,L"inference-verify-asr.cache",wire!=nullptr);
    else files.Verify(root,polish_files,L"inference-verify-polish.cache",wire!=nullptr);
    const std::string hints=wire?wire->hints:"";
    auto backend=asr?LoadSpeech(root,hints,wire?&wire->cancelled:nullptr,asr17b)
                    :LoadPolish(root,hints,wire?&wire->cancelled:nullptr);
    auto response=backend->Probe();
    if(response.empty())throw std::runtime_error("probe");
    if(!wire) {std::printf("verified %s\n",response.c_str());return 0;}
    for(;;) {
      if(response.size()>sizeof(wire->payload))return 4;
      std::memcpy(wire->payload,response.data(),response.size());
      wire->bytes=static_cast<uint32_t>(response.size());
      if(!SetEvent(handle(argv[4])) || WaitForSingleObject(handle(argv[3]),INFINITE)!=WAIT_OBJECT_0 ||
         wire->bytes>sizeof(wire->payload) || (!wire->bytes && !asr))return 4;
      response=wire->bytes?backend->Run(wire->payload,wire->bytes):backend->Probe();
    }
  } catch(const std::exception& e) {
    if(!wire)std::fprintf(stderr,"Local inference unavailable: %s\n",e.what());
    else {
      // A stage name is safe to report. Never send exception text or paths.
      const std::string_view message(e.what());
      for(const char* reason:{"file","library","integrity","unexpected-library","no-discrete-device",
                            "insufficient-memory","asr-init","asr-model","asr-run","polish-model","polish-context",
                            "polish-decode","probe","probe-audio","probe-transcript","probe-content","slow-asr","slow-polish"}) {
        if(message==reason) {std::memcpy(wire->payload,reason,message.size());wire->bytes=message.size();SetEvent(handle(argv[4]));break;}
      }
    }
    return 5;
  }
}
