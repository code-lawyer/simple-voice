#pragma once
#include <string>

// Structural invariant guard: verifies that a 4B candidate preserves protected
// literals, numbers, negations, modality, and distinct entities while allowing
// verified self-corrections, homophone fixes, spoken-number ITN, and hotwords.
bool SafeCorrection(const std::string& source, const std::string& candidate,
                    const std::string& hints = {});
bool CanCorrect(const std::string& text);
// False when the only safe output is the original transcript.
bool MayChangeTranscript(const std::string& text);
std::string DictationPrompt(const std::string& text,const std::string& hints);
