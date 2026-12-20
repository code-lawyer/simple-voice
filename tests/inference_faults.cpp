#include "inference_client.hpp"
#include "inference_assets.hpp"
#include "inference_wire.hpp"
#include "smart_correction.hpp"
#include "harness.hpp"
#include "windows_paths.hpp"
#include <chrono>
#include <cstring>
#include <vector>

namespace fs=std::filesystem;
namespace {
int Child(char** argv) {
  auto h=[](char* arg){return reinterpret_cast<HANDLE>(std::strtoull(arg,nullptr,10));};
  auto wire=static_cast<InferenceWire*>(MapViewOfFile(h(argv[2]),FILE_MAP_WRITE,0,0,sizeof(InferenceWire)));
  if(!wire)return 9;
  const std::string kind=argv[1];
  const std::string scenario=wire->hints;
  auto reply=[&](const std::string& text){
    std::memcpy(wire->payload,text.data(),text.size());wire->bytes=static_cast<uint32_t>(text.size());
    SetEvent(h(argv[4]));
  };
  if(scenario=="no-driver")return 5;
  if(scenario=="17b-fallback" && kind=="asr17b") {reply("no-discrete-device");return 5;}
  if(scenario=="warming")Sleep(2000);
  if(scenario=="cancel-warmup") {
    Sleep(150);
    if(InterlockedCompareExchange(&wire->cancelled,0,0)!=0) {reply("probe-transcript");return 5;}
  }
  reply(kind=="asr17b"?"gpu-1.7b":"gpu");
  for(int n=0;WaitForSingleObject(h(argv[3]),5000)==WAIT_OBJECT_0;++n) {
    if(scenario=="crash" || ((scenario=="middle" || scenario=="17b-transient") && n==1))return 3;
    if(scenario=="hang")Sleep(2500);
    if(scenario=="deadline" || scenario=="cancel-warmup") {
      if(n==0) {
        const auto end=GetTickCount64()+2500;
        while(GetTickCount64()<end && !InterlockedCompareExchange(&wire->cancelled,0,0))Sleep(5);
        reply("这条迟到的回复绝不能复用。");
      } else SetEvent(h(argv[4]));
      continue;
    }
    if(scenario=="unk-and-blank") {
      reply(n==0?"有<unk>缺段":"");
      continue;
    }
    if(scenario=="17b-fallback") {reply("0.6B回落成功");continue;}
    if(scenario=="17b-transient") {reply("1.7B正常");continue;}
    if(scenario=="corrupt") {
      wire->bytes=sizeof(wire->payload)+1;SetEvent(h(argv[4]));continue;
    }
    if(scenario=="paragraph")Sleep(700);
    if(scenario=="echo" || scenario=="paragraph") {SetEvent(h(argv[4]));continue;}
    reply(scenario=="merge"?"通知沈嘉祺，沈嘉祺只抄送。":"我们先看方案。");
  }
  return 0;
}
bool Wait(InferenceClient& peer) {
  const auto until=GetTickCount64()+3000;
  while(peer.Status()=="warming" && !peer.Ready() && GetTickCount64()<until)Sleep(5);
  return peer.Ready();
}
}

int main(int argc,char** argv) {
  if(argc==5)return Child(argv);
  const auto root=fs::path(ExecutableDirectory())/"fake-models";
  fs::create_directories(root/asr_folder);fs::create_directories(root/polish_folder);
  const std::string original="嗯，我们先看方案。";
  std::string reason;
  for(auto fixture:{"no-driver","crash","hang","corrupt","warming"}) {
    InferenceClient peer(InferenceKind::Polish);peer.Start(root,fixture);
    if(std::string(fixture)!="warming")CHECK(Wait(peer)==(std::string(fixture)!="no-driver"));
    auto start=GetTickCount64();
    CHECK(peer.Correct(original,reason)==original);
    CHECK(GetTickCount64()-start<1000);
    if(std::string(fixture)=="hang") {
      CHECK(reason=="timeout" && peer.Draining());
      Sleep(550);
      CHECK(!peer.Ready() && !peer.Draining() && peer.Status()=="timeout");
    }
    if(std::string(fixture)=="warming")CHECK(reason=="warming");
    if(std::string(fixture)=="no-driver")CHECK(reason=="probe-failed");
    if(std::string(fixture)=="corrupt")CHECK(reason=="corrupt");
    if(std::string(fixture)=="crash")CHECK(reason=="crashed");
  }
  InferenceClient good(InferenceKind::Polish);good.Start(root,"ok");CHECK(Wait(good));
  CHECK(good.Correct(original,reason)=="我们先看方案。" && reason=="accepted");
  InferenceClient bad(InferenceKind::Polish);bad.Start(root,"merge");CHECK(Wait(bad));
  const std::string names="通知沈嘉祺，沈佳琪只抄送。";
  CHECK(bad.Correct(names,reason)==names && reason=="protected");
  CHECK(bad.Correct("有<unk>缺段",reason)=="有<unk>缺段" && reason=="ineligible");
  InferenceClient long_text(InferenceKind::Polish);long_text.Start(root,"echo");CHECK(Wait(long_text));
  std::string text;
  for(int i=0;i<300;++i)text+="按原顺序保留。";
  CHECK(long_text.Correct(text,reason)==text && reason=="unchanged");
  const std::string unbroken(801,'a');
  CHECK(long_text.Correct(unbroken,reason)==unbroken && reason=="boundary");
  InferenceClient paragraph(InferenceKind::Polish);
  paragraph.Start(root,"paragraph");CHECK(Wait(paragraph));
  // A 40-character utterance may span multiple phrases and need more
  // than the short-utterance allowance. Never extend a short retry.
  const std::string sentence="桥下垂直净空十五米。该项目于二零一一年八月完工。但直到2017年3月才开始通车。";
  CHECK(paragraph.Correct(sentence,reason)==sentence && reason=="unchanged");
  CHECK(paragraph.Correct(original,reason)==original && reason=="timeout");
  const std::vector<float> wave(16000,0.1f);
  InferenceClient speech(InferenceKind::Asr);speech.Start(root,"middle");CHECK(Wait(speech));
  CHECK(speech.Decode(wave)=="我们先看方案。");
  CHECK(speech.Decode(wave).empty() && speech.Status()=="crashed");
  CHECK(speech.Decode(wave).empty());
  CHECK(!speech.BeginUtterance() && speech.Status()=="crashed");
  Sleep(1050);
  speech.BeginUtterance();
  CHECK(Wait(speech) && speech.Decode(wave)=="我们先看方案。");
  CHECK(good.Correct(original,reason)=="我们先看方案。");
  InferenceClient peer(InferenceKind::Polish);
  peer.Start(root,"deadline");CHECK(Wait(peer));
  CHECK(peer.Correct(original,reason)==original && reason=="timeout");
  Sleep(100);
  CHECK(peer.BeginUtterance());
  const auto next="下一句应使用已经加载的模型。";
  CHECK(peer.Correct(next,reason)==next && reason=="unchanged");

  // Fresh v1.1.0 1.7B-only install: transient crash must retry 1.7B instead of permanently bricking GPU ASR.
  const auto root_17b_only=fs::path(ExecutableDirectory())/"fake-models-17b-only";
  fs::remove_all(root_17b_only);
  fs::create_directories(root_17b_only/asr_17b_folder);
  {
    InferenceClient asr17b(InferenceKind::Asr);
    asr17b.Start(root_17b_only,"17b-transient");
    CHECK(Wait(asr17b) && asr17b.Status()=="gpu-1.7b");
    bool ok=false;
    CHECK(asr17b.Decode(wave,&ok)=="1.7B正常" && ok);
    CHECK(asr17b.Decode(wave,&ok).empty() && !ok && asr17b.Status()=="crashed");
    Sleep(1050);
    asr17b.BeginUtterance();
    CHECK(Wait(asr17b) && asr17b.Status()=="gpu-1.7b");
    CHECK(asr17b.Decode(wave,&ok)=="1.7B正常" && ok);
  }

  // Dual 1.7B + 0.6B install: capability failure on 1.7B immediately falls back to 0.6B during warmup.
  const auto root_dual=fs::path(ExecutableDirectory())/"fake-models-dual";
  fs::remove_all(root_dual);
  fs::create_directories(root_dual/asr_17b_folder);
  fs::create_directories(root_dual/asr_folder);
  {
    InferenceClient dual(InferenceKind::Asr);
    dual.Start(root_dual,"17b-fallback");
    CHECK(Wait(dual) && dual.Status()=="gpu");
    bool ok=false;
    CHECK(dual.Decode(wave,&ok)=="0.6B回落成功" && ok);
  }

  // Decode() must mark <unk> as failed (*succeeded=false) so CPU fallback runs,
  // while clean silence ("") stays succeeded (*succeeded=true).
  {
    InferenceClient check(InferenceKind::Asr);
    check.Start(root_17b_only,"unk-and-blank");
    CHECK(Wait(check));
    bool ok=true;
    CHECK(check.Decode(wave,&ok).empty() && !ok);
    CHECK(check.Decode(wave,&ok).empty() && ok);
  }

  // CancelInFlight() during warmup must not abort Probe(); pre-set external_cancel
  // prevents lost-cancellation races before Request() starts.
  {
    InferenceClient guard(InferenceKind::Asr);
    guard.Start(root_17b_only,"cancel-warmup");
    Sleep(20);
    guard.CancelInFlight();
    CHECK(Wait(guard) && guard.Status()=="gpu-1.7b");
    std::atomic<bool> pre_cancelled{true};
    bool ok=true;
    CHECK(guard.Decode(wave,&ok,&pre_cancelled).empty() && !ok);
  }

  return g_failed?1:0;
}
