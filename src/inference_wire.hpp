#pragma once
#include <cstdint>

// Only the cancellation flag may change while the child owns the payload.
// All reads and writes of the flag use Win32 interlocked operations. The
// payload can change hands only at the request and completion events.
struct InferenceWire {
  std::uint32_t bytes;
  wchar_t directory[32768];
  char hints[2049];
  alignas(float) unsigned char payload[1024*1024*2];
  alignas(4) volatile long cancelled;
};
