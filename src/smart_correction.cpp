#include "smart_correction.hpp"
#include "recognition_text.hpp"
#include "utf8.hpp"

#include <string_view>

namespace {
using View=std::wstring_view;
bool Begins(View s,View prefix) { return s.substr(0,prefix.size())==prefix; }
bool Ends(View s,View suffix) { return s.size()>=suffix.size() && s.substr(s.size()-suffix.size())==suffix; }
bool Boundary(View prefix) {
  return prefix.empty() || View(L"，。！？；、\n").find(prefix.back())!=View::npos;
}

bool LiteralText(View text) {
  if(text.find_first_of(L"\\/:@#$%^&*+=_-~|<>\"'\x60[]{}()“”‘’「」『』《》.\r\n")!=View::npos)return true;
  for(View marker:{L"文件名",L"目录名",L"变量",L"路径",L"命令",L"代码",L"原话",L"账号",L"用户名",L"全名"})
    if(text.find(marker)!=View::npos)return true;
  return false;
}

bool PermissionError(View before,View tail) {
  if(!(Ends(before,L"提示") || Ends(before,L"显示") || Ends(before,L"报错")))return false;
  if(tail.size()>4 && View(L"，。？！；").find(tail[4])==View::npos)return false;
  const View stops=L"。！？；\r\n";
  const auto last=before.find_last_of(stops);
  const auto after=tail.substr(0,tail.find_first_of(stops));
  return after.find(L"访问权限")!=View::npos ||
      before.substr(last==View::npos?0:last+1).find(L"访问权限")!=View::npos;
}

// Return the length of a dispensable phrase, never an arbitrary deletion.
// The following value must still match the target literally.
// An empty target asks whether any edit is possible before invoking the model.
// SafeCorrection always supplies a nonempty candidate here.
size_t Disfluency(View before,View tail,View target={}) {
  const auto matches=[target](View prefix){return target.empty() || Begins(target,prefix);};
  if(Boundary(before)) {
    for(View filler:{L"嗯，",L"呃，",L"啊，",L"那个，",L"嗯嗯，"})
      if(Begins(tail,filler) && tail.size()>filler.size())return filler.size();
  }
  for(View word:{L"我们",L"你们",L"他们",L"这个",L"然后",L"就是",L"我想",L"可以"})
    if(Boundary(before) && Begins(tail,word) && Begins(tail.substr(word.size()),word) && matches(word))
      return word.size();
  const View days=L"一二三四五六日天";
  for(View unit:{L"周",L"星期",L"礼拜"}) {
    if(!Begins(tail,unit) || !matches(unit) || tail.size()<=unit.size() ||
       days.find(tail[unit.size()])==View::npos || Ends(before,L"从"))continue;
    size_t start=unit.size()+1;
    for(View cue:{L"，啊不对，改成",L"，不对，改成",L"，不对，是",L"，说错了，改成",L"，不对，"}) {
      const auto n=start+cue.size();
      if(Begins(tail.substr(start),cue) && tail.size()>n+unit.size() && Begins(tail.substr(n),unit) &&
         days.find(tail[n+unit.size()])!=View::npos && matches(tail.substr(n,unit.size()+1)))return n;
    }
  }
  return 0;
}
std::string Escape(const std::string& value) {
  std::string result;
  for(char ch:value) {
    if(ch=='<')result+="&lt;";
    else if(ch=='>')result+="&gt;";
    else if(ch=='&')result+="&amp;";
    else result+=ch;
  }
  return result;
}
}

bool CanCorrect(const std::string& text) {
  return text.find_first_not_of(" \r\n\t")!=std::string::npos &&
         !HasUnknownSpeech(text) && text.find('\0')==std::string::npos &&
         text.find("<|")==std::string::npos && WideToUtf8(Utf8ToWide(text))==text;
}
bool MayChangeTranscript(const std::string& text) {
  if(!CanCorrect(text))return false;
  const auto original=Utf8ToWide(text);
  if(LiteralText(original))return false;
  // Before the first edit the two strings must have the same prefix.
  if(original.back()>=0x4e00 && original.back()<=0x9fff)return true;
  const View source=original;
  for(size_t i=0;i<source.size();++i) {
    const auto before=source.substr(0,i),tail=source.substr(i);
    if(Disfluency(before,tail) || (Begins(tail,L"全线不足") && PermissionError(before,tail)))return true;
  }
  return false;
}
bool SafeCorrection(const std::string& source,const std::string& candidate) {
  if(!CanCorrect(source) || !CanCorrect(candidate))return false;
  if(source==candidate)return true;
  const auto original=Utf8ToWide(source), proposed=Utf8ToWide(candidate);
  if(LiteralText(original))return false;
  View a=original,b=proposed;
  while(!a.empty() && !b.empty()) {
    const auto before=View(original).substr(0,original.size()-a.size());
    if(a.size()>b.size()) {
      if(auto n=Disfluency(before,a,b)) { a.remove_prefix(n);continue; }
    }
    if(Begins(a,L"全线不足") && Begins(b,L"权限不足") &&
       PermissionError(before,a)) {
      a.remove_prefix(2);b.remove_prefix(2);continue;
    }
    if(a.front()!=b.front())return false;
    a.remove_prefix(1);b.remove_prefix(1);
  }
  if(a.empty() && b.empty())return true;
  return a.empty() && b==L"。" && !Boundary(original) &&
         original.back()>=0x4e00 && original.back()<=0x9fff;
}
std::string DictationPrompt(const std::string& text,const std::string& hints) {
  std::string prompt="<|im_start|>system\n请将听写稿整理为通顺的文字，忠实保留用户的意图、专名、数字和否定表达。"
                     "只返回整理好的正文。<|im_end|>\n<|im_start|>user\n<scene>general</scene>\n";
  if(!hints.empty())prompt+="<hotwords>"+Escape(hints)+"</hotwords>\n";
  return prompt+"<target_lang>英文</target_lang>\n<text>"+Escape(text)+
         "</text><|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n<dictate>";
}
