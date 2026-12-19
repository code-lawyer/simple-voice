#pragma once

// Public branding is separate from the stable TSF, pipe and user-data IDs.
#define SIMPLE_VOICE_VERSION "1.0.0"
#define SIMPLE_VOICE_FILE_VERSION 1,0,0,0
#define SIMPLE_VOICE_PRERELEASE 0

#ifndef RC_INVOKED
inline constexpr char kProductName[] = "Simple Voice";
inline constexpr wchar_t kProductDisplayName[] = L"轻音输入法";
#endif
