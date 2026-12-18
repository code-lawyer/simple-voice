#pragma once
#include <string>

// A candidate may only differ by a sequence of locally verifiable edits.
bool SafeCorrection(const std::string& source, const std::string& candidate);
bool CanCorrect(const std::string& text);
// False when the only safe output is the original transcript.
bool MayChangeTranscript(const std::string& text);
std::string DictationPrompt(const std::string& text,const std::string& hints);
