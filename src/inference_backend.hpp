#pragma once
#include <filesystem>
#include <string>
#include <memory>
#include <stdexcept>
#include <windows.h>

class InferenceBackend {
 public:
  virtual ~InferenceBackend()=default;
  virtual std::string Run(const unsigned char* bytes,size_t length)=0;
  virtual std::string Probe()=0;
};
using Backend=std::unique_ptr<InferenceBackend>;
Backend LoadSpeech(const std::filesystem::path& directory,const std::string& hints,
                   volatile LONG* cancelled,bool is_17b=false);
Backend LoadPolish(const std::filesystem::path& directory,const std::string& hints,volatile LONG* cancelled);

inline HMODULE Library(const std::filesystem::path& directory,const wchar_t* file) {
  auto module=LoadLibraryExW((directory/file).c_str(),nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  if(!module)throw std::runtime_error("library");
  return module;
}
template<typename T> T Function(HMODULE module,const char* symbol) {
  auto ptr=GetProcAddress(module,symbol);
  if(!ptr)throw std::runtime_error(symbol);
  return reinterpret_cast<T>(ptr);
}
#define IMPORT(module,name) decltype(&::name) name=Function<decltype(&::name)>(module,#name)
