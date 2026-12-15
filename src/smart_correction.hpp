#pragma once
#include <string>

// A candidate may only differ by a sequence of locally verifiable edits.
bool SafeCorrection(const std::string& source, const std::string& candidate);
bool CanCorrect(const std::string& text);
std::string DictationPrompt(const std::string& text,const std::string& hints);
