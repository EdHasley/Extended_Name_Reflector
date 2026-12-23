// SPDX-License-Identifier: GPL-3.0-or-later
// Research harness: 8 kHz signed little-endian PCM on stdin/stdout.
// Encode source codec, run the production-candidate converter, decode target.
// Designed for local x86-64/ARM64 little-endian evaluation only.
#include "csoftwareambe.h"
#include <cstdio>
#include <cstring>
#include <cassert>
#include <cstdint>
int main(int argc,char** argv) {
    if(argc!=2 || (std::strcmp(argv[1],"dstar") && std::strcmp(argv[1],"dmr"))) return 2;
    const bool dstar=std::strcmp(argv[1],"dstar")==0;
    CSoftwareAmbe codec(dstar?CSoftwareAmbe::DStar:CSoftwareAmbe::DMR);
    mbe_ambe2400_encoder* ds=mbe_ambe2400EncoderAlloc();
    mbe_ambe2450_encoder* dm=mbe_ambe2450EncoderAlloc();
    assert(codec.Ready()&&ds&&dm);
    mbe_parms enc,ep,ee,dec,dp,de;
    mbe_initMbeParms(&enc,&ep,&ee); mbe_initMbeParms(&dec,&dp,&de);
    unsigned frames=0;
    for(;;) {
        short pcm[160]={},out[160]={};
        char bits[49]={},plane[4][24]={};
        uint8_t wire[9]={},converted[9]={};
        size_t n=std::fread(pcm,sizeof(short),160,stdin);
        if(n==0){ assert(!std::ferror(stdin)); break; }
        if(dstar) {
            assert(mbe_encodeAmbe2400ParmsShort(ds,pcm,bits,&enc,&ep)==0);
            assert(mbe_encodeAmbe3600x2400Frame(bits,plane)==0);
            assert(mbe_encodeDStarDVData(plane,wire)==0);
        }else{
            assert(mbe_encodeAmbe2450ParmsShort(dm,pcm,bits,&enc,&ep)==0);
            assert(mbe_encodeAmbe3600x2450Frame(bits,plane)==0);
            CSoftwareAmbe::PackDmr(plane,wire);
        }
        mbe_moveMbeParms(&enc,&ep);
        assert(codec.Convert(wire,9,converted,9));
        mbe_process_result r={};
        if(dstar){
            CSoftwareAmbe::UnpackDmr(converted,plane);
            assert(mbe_processAmbe3600x2450Frame(out,&r,plane,bits,&dec,&dp,&de)==0);
        }else{
            assert(mbe_decodeDStarDVData(converted,plane)==0);
            assert(mbe_processAmbe3600x2400Frame(out,&r,plane,bits,&dec,&dp,&de)==0);
        }
        assert(std::fwrite(out,sizeof(short),n,stdout)==n); frames++;
    }
    mbe_ambe2400EncoderFree(ds); mbe_ambe2450EncoderFree(dm);
    std::fprintf(stderr,"%u frames processed\n",frames);
}
