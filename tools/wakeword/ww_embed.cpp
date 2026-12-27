// Runs the C++ wake word front end over raw 16 kHz int16 audio and writes, per 80 ms,
// the newest 96-value embedding and the score (97 floats). Used by train.py for
// the everyday-speech negatives, and to check the C++ code against openWakeWord.
// Build: g++ -O3 -I../../engine/AiSource ww_embed.cpp -o ww_embed
// Run:   OUT=out.emb ./ww_embed oww_base.bin clarus_ww.bin audio.raw [quiet]
#include "WakeWord.h"
#include <chrono>
int main(int c, char** v){
  ww::Detector d; std::string e;
  if(!d.load(v[1], v[2], e)){ fprintf(stderr,"%s\n",e.c_str()); return 1;}
  FILE* f=fopen(v[3],"rb"); std::vector<short> s; short b[4096]; size_t n;
  while((n=fread(b,2,4096,f))>0) s.insert(s.end(),b,b+n); fclose(f);
  std::vector<float> x(s.size()); for(size_t i=0;i<s.size();++i) x[i]=s[i]/32767.0f;
  bool quiet = c>4; if(!quiet) d.quietDb=-1000;
  FILE* o=fopen(getenv("OUT")?getenv("OUT"):"/tmp/wwt/emb.bin","wb");
  auto t0=std::chrono::steady_clock::now(); int k=0;
  d.feed(x.data(), (int)x.size(), [&](float sc){ fwrite(d.lastEmbedding(),4,96,o); fwrite(&sc,4,1,o); ++k; });
  double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
  fclose(o);
  printf("chunks %d audio %.1f s cpu %.1f ms (%.2f%% of one core) embeddings run %d\n",k,x.size()/16000.0,ms,100*ms/(x.size()/16.0),d.embeddingsRun);
}
