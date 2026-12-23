// SPDX-License-Identifier: GPL-3.0-or-later
#include "csoftwareambe.h"
#ifdef XLXD_SOFTWARE_AMBE
#include <cstring>

// Dibit schedule from DSD Neo, ambe_interleave.h, revision
// ef938d85cfe85d56eb3212c0f7eaad54d3e4111b, copyright (C) 2010 DSD Author.
// Schedule data is ISC; see docs/SOFTWARE-AMBE-INTERLEAVE-LICENSE.txt.
namespace {
const unsigned char positions[36][4] = {
    {0,23,0,5}, {1,10,2,3}, {0,22,0,4}, {1,9,2,2}, {0,21,0,3}, {1,8,2,1},
    {0,20,0,2}, {1,7,2,0}, {0,19,0,1}, {1,6,3,13}, {0,18,0,0}, {1,5,3,12},
    {0,17,1,22}, {1,4,3,11}, {0,16,1,21}, {1,3,3,10}, {0,15,1,20}, {1,2,3,9},
    {0,14,1,19}, {1,1,3,8}, {0,13,1,18}, {1,0,3,7}, {0,12,1,17}, {2,10,3,6},
    {0,11,1,16}, {2,9,3,5}, {0,10,1,15}, {2,8,3,4}, {0,9,1,14}, {2,7,3,3},
    {0,8,1,13}, {2,6,3,2}, {0,7,1,12}, {2,5,3,1}, {0,6,1,11}, {2,4,3,0}
};
}
CSoftwareAmbe::CSoftwareAmbe(Codec input)
    : m_Input(input), m_DStar(nullptr), m_Dmr(nullptr), m_Failed(false)
{
    if(input == DStar) m_Dmr = mbe_ambe2450EncoderAlloc();
    else if(input == DMR) m_DStar = mbe_ambe2400EncoderAlloc();
    mbe_initMbeParms(&m_Dec, &m_DecPrev, &m_DecEnhanced);
    mbe_initMbeParms(&m_Enc, &m_EncPrev, &m_EncEnhanced);
}
CSoftwareAmbe::~CSoftwareAmbe() {
    mbe_ambe2400EncoderFree(m_DStar);
    mbe_ambe2450EncoderFree(m_Dmr);
}
bool CSoftwareAmbe::Ready() const {
    return !m_Failed && (m_Input == DStar ? m_Dmr != nullptr : m_DStar != nullptr);
}
void CSoftwareAmbe::UnpackDmr(const uint8_t bytes[9], char frame[4][24]) {
    std::memset(frame,0,96);
    for(unsigned i=0;i<36;++i) {
        unsigned dibit = (bytes[i/4] >> (6-2*(i%4))) & 3;
        const auto& p=positions[i];
        frame[p[0]][p[1]] = (dibit>>1)&1;
        frame[p[2]][p[3]] = dibit&1;
    }
}
void CSoftwareAmbe::PackDmr(const char frame[4][24], uint8_t bytes[9]) {
    std::memset(bytes,0,9);
    for(unsigned i=0;i<36;++i) {
        const auto& p=positions[i];
        unsigned dibit = ((frame[p[0]][p[1]]&1)<<1)|(frame[p[2]][p[3]]&1);
        bytes[i/4] |= static_cast<uint8_t>(dibit<<(6-2*(i%4)));
    }
}
bool CSoftwareAmbe::Convert(const uint8_t* input, std::size_t inputSize,
                            uint8_t* output, std::size_t outputSize) {
    if(!Ready() || !input || !output || inputSize!=9 || outputSize!=9) return false;
    char frame[4][24]={}, scratch[49]={}, encoded[49]={}, next[4][24]={};
    short pcm[160]={};
    mbe_process_result result={};
    uint8_t bytes[9]={};
    int status;
    if(m_Input==DStar) {
        status=mbe_decodeDStarDVData(input,frame);
        if(status==0) status=mbe_processAmbe3600x2400Frame(pcm,&result,frame,scratch,&m_Dec,&m_DecPrev,&m_DecEnhanced);
        if(status>=0) status=mbe_encodeAmbe2450ParmsShort(m_Dmr,pcm,encoded,&m_Enc,&m_EncPrev);
        if(status==0) status=mbe_encodeAmbe3600x2450Frame(encoded,next);
        if(status==0) PackDmr(next,bytes);
    } else {
        UnpackDmr(input,frame);
        status=mbe_processAmbe3600x2450Frame(pcm,&result,frame,scratch,&m_Dec,&m_DecPrev,&m_DecEnhanced);
        if(status>=0) status=mbe_encodeAmbe2400ParmsShort(m_DStar,pcm,encoded,&m_Enc,&m_EncPrev);
        if(status==0) status=mbe_encodeAmbe3600x2400Frame(encoded,next);
        if(status==0) status=mbe_encodeDStarDVData(next,bytes);
    }
    // No bytes published on API failure; retire this context since decoder
    // history may have advanced before an encoder error.
    if(status!=0) { m_Failed=true; return false; }
    mbe_moveMbeParms(&m_Enc,&m_EncPrev);
    std::memcpy(output,bytes,9);
    return true;
}
#endif
