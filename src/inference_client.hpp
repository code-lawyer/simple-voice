#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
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
  void CancelInFlight() noexcept;
  std::string Decode(const std::vector<float>& wave, bool* succeeded = nullptr);
  std::string Correct(const std::string& source,std::string& status,std::string* test_candidate=nullptr,
                      unsigned min_deadline_ms=0);
  std::string Request(const void* data,size_t bytes,unsigned timeout_ms,bool* succeeded=nullptr);
  const std::string& Status() const { return status_; }
 private:
  struct Process;
  InferenceKind kind_;
  mutable std::mutex cancel_mu_;
  std::unique_ptr<Process> process_;
  std::filesystem::path models_;
  std::string hints_;
  bool prefer_17b_=true;
  bool active_17b_=false;
  unsigned failures_=0;
  std::uint64_t retry_at_=0;
  void Retire(const std::string& reason);
  void Launch() noexcept;
  std::string status_="unavailable";
};
