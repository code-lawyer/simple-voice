#pragma once
#include <algorithm>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <limits>
#include <cmath>

struct AudioSegment { std::size_t offset,count; bool forced; };
// Positions are relative to the current uncommitted Qwen segment. Analyze each
// complete 20 ms frame once, independent of microphone packet boundaries.
class SpeechPause {
 public:
  static constexpr std::size_t rate=16000,frame=rate/50,tail=rate/5;
  static constexpr std::size_t early_limit=7*rate/2,short_limit=6*rate;
  static constexpr std::size_t split_silence=rate*3/5,segment_limit=15*rate;
  explicit SpeechPause(std::size_t min_split_silence = split_silence) : min_split_silence_(min_split_silence) {}
  // GPU and CPU receive the same bounded segment, including the final segment
  // of a longer recording. The shorter limit only applies to early silence.
  static constexpr bool CanAccelerate(std::size_t samples) {
    return samples && samples<=segment_limit;
  }

  static bool Quiet(const std::int16_t* data,std::size_t count) {
    std::int64_t energy=0;
    for(std::size_t i=0;i<count;++i) {
      const int v=data[i];
      if(v>200 || v< -200) return false;
      energy+=v*v;
    }
    return energy<=static_cast<std::int64_t>(count)*45*45;
  }

  // Adaptive ambient-noise floor for real microphones (-45 to -33 dBFS room
  // noise). Digital-silence fixtures stay governed by classic Quiet().
  bool IsQuietFrame(const std::int16_t* data,std::size_t count,bool update_stats) {
    if(count==0) return true;
    std::int64_t energy=0;
    int peak=0;
    for(std::size_t i=0;i<count;++i) {
      const int v=data[i]<0 ? -static_cast<int>(data[i]) : static_cast<int>(data[i]);
      if(v>peak) peak=v;
      energy+=static_cast<std::int64_t>(v)*v;
    }
    const double rms=std::sqrt(static_cast<double>(energy)/static_cast<double>(count));
    const bool digital_quiet=(peak<=200 && rms<=45.0);
    if(update_stats) {
      if(rms>max_rms_) max_rms_=rms;
      if(rms>=800.0) {
        speech_peak_rms_=speech_peak_rms_==0.0 ? rms : std::max(rms, speech_peak_rms_*0.985 + rms*0.015);
      }
      // Track ambient floor without letting loud-speech fricatives/dips pull it up.
      const bool below_speech=(speech_peak_rms_==0.0 || rms<speech_peak_rms_*0.30);
      const bool near_floor=(noise_frames_<3 || rms<=noise_rms_*1.65 + 25.0);
      if(!digital_quiet && rms<=700.0 && below_speech && near_floor) {
        if(!noise_frames_) noise_rms_=rms;
        else noise_rms_=rms<noise_rms_ ? (noise_rms_*0.6 + rms*0.4) : (noise_rms_*0.94 + rms*0.06);
        ++noise_frames_;
      }
    }
    if(digital_quiet) return true;
    if(noise_frames_>=3 && speech_peak_rms_>=800.0 && noise_rms_>45.0 && noise_rms_<=700.0 &&
       speech_peak_rms_>=noise_rms_*2.8) {
      const double rms_limit=std::min(750.0, noise_rms_*1.85 + 35.0);
      const double peak_limit=std::min(2200.0, noise_rms_*5.0 + 180.0);
      if(rms<=rms_limit && rms<=speech_peak_rms_*0.26 && peak<=peak_limit) return true;
    }
    return false;
  }

  std::size_t Scan(const std::vector<std::int16_t>& pcm,std::size_t confirmed_speech) {
    while(cursor_+frame<=std::min(pcm.size(),segment_limit)) {
      if(!IsQuietFrame(pcm.data()+cursor_,frame,true)) {
        // A resumed phrase confirms the earlier pause. Give short phrases and
        // brief hesitations their full joint context until the actual stop.
        if(!pending_cut_ && last_sound_>=short_limit && cursor_-last_sound_>=min_split_silence_) {
          pending_cut_=last_sound_+tail;
          resumed_at_=cursor_;
        }
        last_sound_=cursor_+frame;
      }
      cursor_+=frame;
    }
    return pending_cut_ && confirmed_speech>=resumed_at_ ? pending_cut_ : 0;
  }

  std::size_t PendingCut() const { return pending_cut_; }
  // Only enqueue a long provisional decode after an actual pause. Near
  // the segment cap wait for the selected cut. Manual stop bypasses this.
  bool StablePause() const {
    return !pending_cut_ && last_sound_ && cursor_>=last_sound_+split_silence &&
           cursor_+split_silence<segment_limit;
  }
  std::size_t PreviewEnd() const {
    return !pending_cut_ && last_sound_ && last_sound_+tail>=rate && cursor_>=last_sound_+tail ? last_sound_+tail : 0;
  }
  // A device with a noise gate may send literal zeros. Only those samples
  // can be substituted by padding without hiding a faint consonant. Recheck
  // through the entire normal tail, including a partially received frame.
  std::size_t GatedPreviewEnd(const std::vector<std::int16_t>& pcm) const {
    if(pending_cut_ || last_sound_<rate || cursor_<last_sound_+frame ||
       last_sound_+tail>segment_limit)return 0;
    const auto end=std::min(pcm.size(),last_sound_+tail);
    return std::all_of(pcm.begin()+last_sound_,pcm.begin()+end,[](auto x){return x==0;})
           ? last_sound_+frame : 0;
  }
  // Keep the regular 200 ms of captured tail for long phrases. Replacing
  // a faint ending with zeros too early can drop a final digit.
  std::size_t ShortPreviewEnd() const {
    constexpr auto quiet=4*frame;
    return !pending_cut_ && last_sound_>=rate*5/2 && last_sound_+quiet<early_limit &&
           cursor_>=last_sound_+quiet ? last_sound_+quiet : 0;
  }
  bool HasSound() const { return last_sound_ > 0; }
  std::size_t LastSound() const { return last_sound_; }
  std::size_t QuietTailSamples() const { return last_sound_ && cursor_ > last_sound_ ? cursor_ - last_sound_ : 0; }
  bool QuietSlice(const std::vector<std::int16_t>& pcm, std::size_t from,
                  std::size_t to = std::numeric_limits<std::size_t>::max()) {
    const std::size_t limit = std::min(pcm.size(), to);
    if (from >= limit) return true;
    for (std::size_t pos = from; pos < limit; pos += frame) {
      const auto n = std::min(frame, limit - pos);
      if (!IsQuietFrame(pcm.data() + pos, n, false)) return false;
    }
    return true;
  }
  bool QuietRemainder(const std::vector<std::int16_t>& pcm) {
    return cursor_==pcm.size() || IsQuietFrame(pcm.data()+cursor_,pcm.size()-cursor_,false);
  }
  bool OnlyQuiet(const std::vector<std::int16_t>& pcm) {
    if(!last_sound_ && QuietRemainder(pcm)) return true;
    // Suppress steady ambient-only room noise recordings that never had speech.
    if(noise_frames_>=5 && speech_peak_rms_==0.0 && max_rms_<=700.0 &&
       max_rms_<=noise_rms_*1.6 + 35.0) return true;
    return false;
  }
 private:
  std::size_t min_split_silence_=split_silence;
  std::size_t cursor_=0,last_sound_=0,pending_cut_=0,resumed_at_=0;
  double noise_rms_=0.0, speech_peak_rms_=0.0, max_rms_=0.0;
  unsigned noise_frames_=0;
};

// A second decode can guess a word in clicks or fan noise. Require sustained
// energy and a few frames with a repeating vocal pitch before retrying.
inline bool ShortVoicedRegion(const std::vector<std::int16_t>& pcm, std::size_t& first, std::size_t& end) {
  constexpr auto frame = SpeechPause::frame;
  constexpr auto rate = SpeechPause::rate;
  if (pcm.size() > rate*5/2) return false;
  first=pcm.size(); end=0;
  unsigned active=0, voiced=0;
  for (std::size_t pos=0;pos+frame<=pcm.size();pos+=frame) {
    const auto* samples=pcm.data()+pos;
    if (SpeechPause::Quiet(samples,frame)) continue;
    first=std::min(first,pos); end=pos+frame; ++active;
    if (voiced>=2) continue;
    double mean=0;
    for(std::size_t i=0;i<frame;++i) mean+=samples[i];
    mean/=frame;
    for (std::size_t lag=32;lag<=160;lag+=2) {
      double a=0,b=0,cross=0;
      for (std::size_t i=lag;i<frame;i+=2) {
        const auto x=samples[i]-mean,y=samples[i-lag]-mean;
        a+=x*x; b+=y*y; cross+=x*y;
      }
      if (a>0 && b>0 && cross>0 && cross*cross>0.45*a*b) { ++voiced; break; }
    }
  }
  return active>=3 && voiced>=2 && end-first<=rate;
}
// Each sample belongs to exactly one segment. Short bounded segments avoid
// long-form ASR omissions; cuts prefer the quietest 20 ms in the last 5 s.
inline std::vector<AudioSegment> SegmentAudio(const std::vector<std::int16_t>& samples) {
  constexpr std::size_t rate=SpeechPause::rate,limit=SpeechPause::segment_limit,window=rate/50,step=rate/100;
  std::vector<AudioSegment> result;
  for(std::size_t start=0;start<samples.size();) {
    std::size_t end=std::min(start+limit,samples.size()); bool forced=false;
    if(end<samples.size()) {
      // At the duration cap prefer the middle of an actual pause to a
      // single low-energy frame inside a digit, acronym or name.
      std::size_t quiet=0,longest=0,center=0;
      for(std::size_t pos=start+10*rate;pos+window<=end;pos+=window) {
        quiet=SpeechPause::Quiet(samples.data()+pos,window)?quiet+window:0;
        if(quiet>=rate*12/100 && quiet>=longest) { longest=quiet; center=pos+window-quiet/2; }
      }
      if(center) {
        result.push_back({start,center-start,false}); start=center; continue;
      }
      double best=std::numeric_limits<double>::max(); std::size_t cut=end;
      double peak_energy=0.0;
      for(std::size_t candidate=start+10*rate;candidate+window<=end;candidate+=step) {
        double energy=0;
        for(std::size_t i=candidate;i<candidate+window;++i) { const double value=samples[i]; energy+=value*value; }
        if(energy>peak_energy) peak_energy=energy;
        if(energy<=best) { best=energy; cut=candidate+window/2; }
      }
      // Require a sustained 120 ms quiet dip (not a 20 ms plosive stop-closure)
      // before treating a real-mic ambient floor dip as a non-forced pause.
      constexpr std::size_t sustain=rate*12/100;
      double best_sustain=std::numeric_limits<double>::max();
      std::size_t sustain_cut=0;
      for(std::size_t candidate=start+10*rate;candidate+sustain<=end;candidate+=window) {
        double energy=0;
        for(std::size_t i=candidate;i<candidate+sustain;++i) { const double value=samples[i]; energy+=value*value; }
        if(energy<best_sustain) { best_sustain=energy; sustain_cut=candidate+sustain/2; }
      }
      const double min_rms=std::sqrt(best/window);
      const double sustain_rms=sustain_cut ? std::sqrt(best_sustain/sustain) : min_rms;
      const double max_rms=std::sqrt(peak_energy/window);
      const bool adaptive_pause=sustain_cut && max_rms>=800.0 && sustain_rms<=700.0 && sustain_rms<=max_rms*0.26;
      end=adaptive_pause ? sustain_cut : cut;
      forced = min_rms > 80.0 && !adaptive_pause;
    }
    result.push_back({start,end-start,forced}); start=end;
  }
  return result;
}
