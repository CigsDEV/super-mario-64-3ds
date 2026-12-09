// Render one SDAT sequence to a stereo 16-bit WAV with the port's own
// sequence player (third_party/sseqplayer via audio/sseq_decoder).
#include "audio/sseq_decoder.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
int main(int argc,char** argv){
    if(argc<5){std::fprintf(stderr,"usage: render SDAT SEQ RATE OUT.wav [maxSeconds]\n");return 1;}
    const unsigned seq=std::atoi(argv[2]),rate=std::atoi(argv[3]);const double maxs=argc>5?std::atof(argv[5]):12;
    auto* s=sm64ds_sseq_open(argv[1],seq,rate);
    if(!s){std::fprintf(stderr,"open: %s\n",sm64ds_sseq_error());return 2;}
    std::vector<std::int16_t> pcm;std::int16_t buf[512*2];unsigned silent=0;bool ended=false;
    while(pcm.size()/2<rate*maxs){
        if(!sm64ds_sseq_render(s,buf,512))return 3;
        pcm.insert(pcm.end(),buf,buf+1024);
        if(!sm64ds_sseq_playing(s)&&!ended){ended=true;std::fprintf(stderr,"sequence ended at %.3f s\n",double(pcm.size()/2)/rate);}
        if(ended&&sm64ds_sseq_channels(s)==0){if(++silent>4)break;}
    }
    sm64ds_sseq_close(s);
    FILE* f=std::fopen(argv[4],"wb");if(!f)return 4;
    const std::uint32_t data=pcm.size()*2;std::uint32_t v;std::uint16_t h;
    auto w32=[&](std::uint32_t x){std::fwrite(&x,4,1,f);};auto w16=[&](std::uint16_t x){std::fwrite(&x,2,1,f);};
    std::fwrite("RIFF",1,4,f);w32(36+data);std::fwrite("WAVEfmt ",1,8,f);w32(16);w16(1);w16(2);w32(rate);w32(rate*4);w16(4);w16(16);
    std::fwrite("data",1,4,f);w32(data);std::fwrite(pcm.data(),2,pcm.size(),f);std::fclose(f);
    std::fprintf(stderr,"wrote %zu frames (%.3f s)\n",pcm.size()/2,double(pcm.size()/2)/rate);(void)v;(void)h;
    return 0;
}
