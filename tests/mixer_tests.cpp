#include <ShotOnSE/Mixer.hpp>
#include <cmath>
#include <chrono>
#include <iostream>
#include <thread>
#include <atomic>
#include <limits>
using namespace shotonse;
void require(bool ok,const char *what) {if(!ok)throw std::runtime_error(what);}
template<class F> void rejects(F f) {bool caught=false;try{f();}catch(const Error&){caught=true;}require(caught,"invalid input accepted");}
int main() {
 try {
  rejects([]{SoundBuffer::fromPcm16({48000,2,16},{1});});
  rejects([]{SoundBuffer::fromPcm16({48000,3,16},{1,2,3});});
  rejects([]{SoundBuffer::loadWav("/nonexistent/shotonse.wav");});
  auto sound=std::make_shared<SoundBuffer>(SoundBuffer::fromPcm16({48000,1,16},std::vector<std::int16_t>(1000,1000)));
  SoundMixer m;std::vector<std::int16_t> output(2048);
  auto click=std::make_shared<SoundBuffer>(SoundBuffer::fromPcm16({48000,1,16},std::vector<std::int16_t>(48,10000)));
  m.play(click);m.render(output);
  require(output.front()==10000 && output[94]==10000 && output[96]==0,"short SE preserves attack");
  auto impulse=std::make_shared<SoundBuffer>(SoundBuffer::fromPcm16({48000,1,16},{10000}));
  m.play(impulse,{.25f,1,false});m.render(output);
  require(output[0]==2500 && output[1]==2500 && output[2]==0,"one-frame SE starts at requested volume");
  require(m.play(sound)!=0,"one-shot start");m.render(output);
  require(m.activeVoiceCount()==0,"one-shot retire");require(output[0]==1000 && output[1998]==1000 && output[2000]==0,"one-shot tail / initial gain");
  auto loop=m.play(sound,{1,1,true});m.render(output);m.render(output);
  require(m.activeVoiceCount()==1 && output.back()==1000,"loop continuity");
  m.setVolume(loop,0);m.render(output);require(output.back()==0,"volume fade to silence");
  m.setVolume(loop,.5f);m.render(output);require(std::abs(output.back()-500)<=1,"volume live update");
  m.stop(loop);m.render(output);require(m.activeVoiceCount()==0 && output.back()==0,"handle stop");
  auto fade=m.play(sound,{0,1,true});m.setVolume(fade,1);m.render(output);
  require(output.front()<=2 && output.back()==1000,"explicit fade-in via live gain");m.stop(fade);
  auto other=m.play(sound,{1,1,true});m.stop(loop);require(m.activeVoiceCount()==1 && other!=loop,"stale handle");m.stopAll();
  for(unsigned i=0;i<SoundMixer::maxVoices;++i)require(m.play(sound,{1,1,true})!=0,"voice slot");
  for(int i=0;i<10000;++i)require(m.play(sound)==0,"bounded overflow");
  require(m.activeVoiceCount()==16,"voice count bound");m.render(output);require(output.back()==16000,"mix sum");m.stopAll();
  auto stereo=std::make_shared<SoundBuffer>(SoundBuffer::fromPcm16({24000,2,16},{20000,-20000,20000,-20000}));
  m.play(stereo,{1,1,true});m.render(output);require(output[2046]==20000 && output[2047]==-20000,"resampling / channel routing");m.stopAll();
  m.play(sound,{1,2,false});output.assign(1000,0);m.render(output);require(m.activeVoiceCount()==0,"pitch duration");
  rejects([&]{m.play(sound,{std::numeric_limits<float>::quiet_NaN(),1,false});});
  rejects([&]{m.play(sound,{1,0,true});});
  rejects([&]{std::array<std::int16_t,3> odd{};m.render(odd);});
  m.stopAll();
  std::atomic<int> released=0;
  std::thread::id releaseThread;
  auto owned=[&] {
   return std::shared_ptr<const SoundBuffer>(new SoundBuffer(SoundBuffer::fromPcm16({48000,1,16},{10000})),
    [&](const SoundBuffer* p) {
     (void)m.activeVoiceCount(); // A deleter may reenter; never run it under the mixer mutex.
     releaseThread=std::this_thread::get_id();++released;delete p;
    });
  };
  m.play(owned());m.render(output);
  require(m.activeVoiceCount()==0 && released==0,"render defers last-owner buffer destruction");
  std::thread collector([&]{m.collectFinished();});auto collectorId=collector.get_id();collector.join();
  require(released==1 && releaseThread==collectorId,"buffer released on collector thread without deadlock");
  for(unsigned i=0;i<SoundMixer::maxVoices;++i)require(m.play(owned())!=0,"deferred voice slot");
  m.render(output);require(m.activeVoiceCount()==0 && released==1,"completed voices retain buffers until collection");
  require(m.play(sound,{1,1,true})!=0,"play immediately reuses completed slots");
  require(released==17,"play reclaims all completed buffers outside lock");m.stopAll();
  auto stopped=m.play(owned(),{1,1,true});m.stop(invalidVoice);
  require(m.activeVoiceCount()==1,"invalid handle stop is inert");m.stop(stopped);
  require(released==18,"stop releases outside lock");
  m.play(owned(),{1,1,true});m.play(owned());m.render(output);m.stopAll();
  require(released==20,"stopAll releases active and completed buffers outside lock");
  std::atomic<bool> done=false;
  std::thread control([&]{for(int i=0;i<10000;++i){auto id=m.play(sound,{.5f,1,true});m.setVolume(id,.2f);m.stop(id);}done=true;});
  // Model gaps between callbacks so a tight render loop cannot starve control threads.
  std::thread cleanup([&]{while(!done){m.collectFinished();std::this_thread::sleep_for(std::chrono::microseconds(100));}});
  output.resize(2048);while(!done){m.render(output);std::this_thread::sleep_for(std::chrono::microseconds(100));}
  control.join();cleanup.join();m.stopAll();require(m.activeVoiceCount()==0,"concurrent cleanup");
  std::cout<<"ShotOnSE: PCM, short SE, looping, live gain, handles, bounds, resampling, pitch, deferred buffer release, concurrent cleanup passed\n";
 } catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
