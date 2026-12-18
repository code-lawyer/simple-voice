#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>

// Audio arrival and signal are separate: a stream of zeroes is still a live
// device, but it must never be presented as successfully recognized speech.
class CaptureHealth {
 public:
  explicit CaptureHealth(std::uint64_t started):last_frame_(started) {}
  void Push(const std::int16_t* samples,std::size_t count,std::uint64_t now) {
    if(!samples || !count) return;
    received_=true; last_frame_=now;
    double energy=0;
    for(std::size_t i=0;i<count;++i) { const double sample=samples[i]; energy+=sample*sample; }
    const double rms=std::sqrt(energy/count);
    level_=std::clamp(static_cast<int>(rms/32768.0*400),0,100);
  }
  const char* Error(std::uint64_t now) const {
    if(now-last_frame_>=5000) return received_?"麦克风已断开":"麦克风无响应";
    return nullptr;
  }
  bool received() const { return received_; }
  int level() const { return level_; }
 private:
  std::uint64_t last_frame_;
  bool received_=false;
  int level_=0;
};
