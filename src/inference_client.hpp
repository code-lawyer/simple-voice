#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

enum class InferenceKind { Asr, Polish };

// One synchronous caller per peer. Startup is asynchronous, and no operation
// waits for startup. A timed-out reply must be discarded before reuse.
class InferenceClient {
 public:
  explicit InferenceClient(InferenceKind kind);
  ~InferenceClient();
  void Start(const std::filesystem::path& models, const std::string& hints) noexcept;
  bool BeginUtterance();
  bool Ready();
  bool Draining() const;
  void PrimeAfterIdle();
  std::string Decode(const std::vector<float>& wave);
  std::string Correct(const std::string& source,std::string& status,std::string* test_candidate=nullptr);
  std::string Request(const void* data,size_t bytes,unsigned timeout_ms);
  const std::string& Status() const { return status_; }
 private:
  struct Process;
  InferenceKind kind_;
  std::unique_ptr<Process> process_;
  std::filesystem::path models_;
  std::string hints_;
  unsigned failures_=0;
  std::uint64_t retry_at_=0;
  void Retire(const std::string& reason);
  void Launch() noexcept;
  std::string status_="unavailable";
};
