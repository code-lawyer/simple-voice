// Developer-only fixture. Never registered or shipped. Reads explicit test
// inputs from stdin; unlike normal diagnostics it prints test transcripts.
#include "inference_client.hpp"
#include "smart_correction.hpp"
#include "utf8.hpp"
#include "session.hpp"
#include <windows.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc,char** argv) {
  if(argc!=3 || (std::string(argv[1])!="asr" && std::string(argv[1])!="polish"))return 2;
  const bool speech=std::string(argv[1])=="asr";
  using Clock=std::chrono::steady_clock;
  const auto start=Clock::now();
  InferenceClient peer(speech?InferenceKind::Asr:InferenceKind::Polish);
  peer.Start(std::filesystem::u8path(argv[2]),"");
  while(!peer.Ready() && peer.Status()=="warming")Sleep(20);
  if(!peer.Ready()) {std::cerr<<peer.Status()<<"\n";return 3;}
  std::cerr<<peer.Status()<<" warmup_ms="<<std::chrono::duration<double,std::milli>(Clock::now()-start).count()<<'\n';
  std::string line;
  while(std::getline(std::cin,line)) {
    std::istringstream row(line);
    std::string id,source;
    if(!std::getline(row,id,'\t') || !std::getline(row,source,'\t'))return 4;
    std::string candidate,preview,status;
    const auto begin=Clock::now();
    if(speech) {
      std::ifstream input(std::filesystem::u8path(source),std::ios::binary);
      std::vector<float> wave;
      int16_t sample;
      while(input.read(reinterpret_cast<char*>(&sample),sizeof(sample)))wave.push_back(sample/32768.f);
      if(wave.empty())return 5;
      // Whole-file component timing also includes shader compilation for
      // unseen input shapes. The product separately caps segment retries.
      preview=candidate=peer.Request(wave.data(),wave.size()*sizeof(float),30000);
      status=peer.Status();
      if(candidate.empty()) {std::cerr<<id<<" empty output, peer="<<status<<'\n';return 5;}
    } else {
      preview=peer.Correct(source,status,&candidate);
    }
    const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
    Session session;
    session.Hotkey();session.Enter();session.OnFinal(preview);
    std::string commit;
    if(session.TakeCommit(&commit) || session.box_text()!=preview)return 6;
    session.Enter();
    if(!session.TakeCommit(&commit) || commit!=preview)return 7;
    for(auto& c:candidate)if(c=='\t' || c=='\r' || c=='\n')c=' ';
    std::cout<<id<<'\t'<<ms<<'\t'<<status<<'\t'<<candidate<<'\t'<<preview<<'\t'<<commit<<std::endl;
  }
}
