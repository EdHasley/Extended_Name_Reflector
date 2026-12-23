// SPDX-License-Identifier: GPL-3.0-or-later
// Integration test: actual XLXD CPacketStream instances for modules A-Z.
// No RF, network, or production service access.
#include "main.h"
#include "creflector.h"
#include "cdvframepacket.h"
#include "cdvlastframepacket.h"
#include "cdmrmmdvmprotocol.h"
#include "cdextraprotocol.h"
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstring>
#include <future>
#include <set>
#include <vector>
#include <chrono>

CReflector g_Reflector;
class TestReflector : public CReflector { public: using CReflector::GetStream; };
class TestClient : public CClient {
    int codec;
public:
    explicit TestClient(int c): codec(c) {}
    int GetCodec() const override { return codec; }
};
class TestDmr: public CDmrmmdvmProtocol {
public:
    using CDmrmmdvmProtocol::EncodeDvPacket;
    using CDmrmmdvmProtocol::IsValidDvFramePacket;
    void Setup(unsigned module,uint32_t id) { EncodeEmbeddedLC(m_StreamsCache[module].m_embeddedLC,id); }
};
class TestDextra: public CDextraProtocol {
public:
    using CDextraProtocol::EncodeDvFramePacket;
    using CDextraProtocol::IsValidDvFramePacket;
};
using Bytes=std::array<uint8_t,9>;
constexpr int frames=24;

static std::vector<Bytes> source(int codec, unsigned module) {
    mbe_ambe2400_encoder* ds=mbe_ambe2400EncoderAlloc();
    mbe_ambe2450_encoder* dm=mbe_ambe2450EncoderAlloc();
    assert(ds && dm);
    mbe_parms cur,prev,enh;
    mbe_initMbeParms(&cur,&prev,&enh);
    std::vector<Bytes> out;
    for(int n=0;n<frames;n++) {
        short pcm[160]; char bits[49]={}, plane[4][24]={}; Bytes wire{};
        for(int i=0;i<160;i++) {
            double t=(n*160+i)/8000.0;
            pcm[i]=static_cast<short>(3600*std::sin(6.283185307179586*(100+module*13)*t)+1700*std::sin(6.283185307179586*(450+module*19)*t));
        }
        if(codec==CODEC_AMBEPLUS) {
            assert(mbe_encodeAmbe2400ParmsShort(ds,pcm,bits,&cur,&prev)==0);
            assert(mbe_encodeAmbe3600x2400Frame(bits,plane)==0);
            assert(mbe_encodeDStarDVData(plane,wire.data())==0);
        } else {
            assert(mbe_encodeAmbe2450ParmsShort(dm,pcm,bits,&cur,&prev)==0);
            assert(mbe_encodeAmbe3600x2450Frame(bits,plane)==0);
            CSoftwareAmbe::PackDmr(plane,wire.data());
        }
        mbe_moveMbeParms(&cur,&prev);
        out.push_back(wire);
    }
    mbe_ambe2400EncoderFree(ds); mbe_ambe2450EncoderFree(dm);
    return out;
}
static std::vector<Bytes> expected(int codec,const std::vector<Bytes>& inputs) {
    CSoftwareAmbe c(static_cast<CSoftwareAmbe::Codec>(codec)); assert(c.Ready());
    Bytes sentinel; sentinel.fill(0xA5); const Bytes original=sentinel;
    assert(!c.Convert(inputs[0].data(),8,sentinel.data(),9)); assert(sentinel==original);
    assert(!c.Convert(nullptr,9,sentinel.data(),9)); assert(sentinel==original);
    assert(!c.Convert(inputs[0].data(),9,sentinel.data(),8)); assert(sentinel==original);
    std::vector<Bytes> out;
    for(auto& b:inputs){ Bytes x{}; assert(c.Convert(b.data(),9,x.data(),9)); out.push_back(x); }
    return out;
}
static void verify_wire(int codec,unsigned module,const std::vector<Bytes>& out) {
    uint16_t sid=1500+module;
    if(codec==CODEC_AMBEPLUS) {
        TestDmr proto; CCallsign call("AF0WX",1234567), rpt("XLX999"); rpt.SetModule('A'+module);
        CDvHeaderPacket header(call,call,rpt,rpt,sid,0); header.SetModuleId('A'+module);
        proto.Setup(module,1234567);
        const uint8_t sync[7]={};
        for(unsigned n=0;n<out.size();n+=3) {
            CDvFramePacket f0(out[n].data(),sync,sid,(n/3)%6,1);
            CDvFramePacket f1(out[n+1].data(),sync,sid,(n/3)%6,2);
            CDvFramePacket f2(out[n+2].data(),sync,sid,(n/3)%6,3);
            CBuffer packet;
            proto.EncodeDvPacket(header,f0,f1,f2,n/3,&packet);
            assert(packet.size()==55);
            CDvFramePacket* decoded[3]={};
            assert(proto.IsValidDvFramePacket(packet,decoded));
            for(int k=0;k<3;k++){
                assert(decoded[k]->GetStreamId()==sid);
                assert(std::memcmp(decoded[k]->GetAmbePlus(),out[n+k].data(),9)==0);
                delete decoded[k];
            }
        }
    }else{
        TestDextra proto;
        for(unsigned n=0;n<out.size();n++) {
            dstar_dvframe dv{}; std::memcpy(dv.AMBE,out[n].data(),9);
            CDvFramePacket frame(&dv,sid,n%21);
            CBuffer packet;
            assert(proto.EncodeDvFramePacket(frame,&packet));
            auto* decoded=proto.IsValidDvFramePacket(packet);
            assert(decoded);
            assert(decoded->GetStreamId()==sid&&std::memcmp(decoded->GetAmbe(),out[n].data(),9)==0);
            delete decoded;
        }
    }
}
static void run_module(CPacketStream* stream, int codec,unsigned module,
                       const std::vector<Bytes>& input,const std::vector<Bytes>& expect) {
    TestClient client(codec);
    uint16_t sid=1000+module;
    CCallsign call("AF0WX"), rpt("XLX999"); rpt.SetModule('A'+module);
    CDvHeaderPacket header(call,call,rpt,rpt,sid,0);
    stream->Lock();
    assert(stream->Open(header,&client));
    assert(!stream->Open(header,&client)); // busy module cannot be replaced
    stream->Push(new CDvHeaderPacket(header));
    stream->Unlock();
    const uint8_t outputCodec=codec==CODEC_AMBEPLUS?CODEC_AMBE2PLUS:CODEC_AMBEPLUS;
    for(unsigned n=0;n<input.size();++n) {
        CDvFramePacket* frame;
        if(codec==CODEC_AMBEPLUS) {
            dstar_dvframe dv{}; std::memcpy(dv.AMBE,input[n].data(),9);
            dv.DVDATA[0]=0x12; dv.DVDATA[1]=0x34; dv.DVDATA[2]=0x56;
            frame=new CDvFramePacket(&dv,sid,n%21);
        }else{
            uint8_t sync[7]={};
            frame=new CDvFramePacket(input[n].data(),sync,sid,(n/3)%6,n%3+1);
        }
        stream->Lock(); stream->Push(frame); stream->Unlock();
    }
    stream->Lock();
    auto* first=stream->front(); stream->pop(); assert(first->IsDvHeader()); delete first;
    for(unsigned n=0;n<input.size();++n) {
        assert(!stream->empty());
        auto* packet=stream->front(); stream->pop();
        assert(packet->IsDvFrame() && packet->GetStreamId()==sid);
        auto* f=static_cast<CDvFramePacket*>(packet);
        assert(std::memcmp(f->GetAmbe(codec),input[n].data(),9)==0);
        assert(std::memcmp(f->GetAmbe(outputCodec),expect[n].data(),9)==0);
        if(outputCodec==CODEC_AMBEPLUS) {
            const Bytes sync={0x55,0x2d,0x16}, fill={0x70,0x4f,0x93};
            assert(std::memcmp(f->GetDvData(),n%21==0?sync.data():fill.data(),3)==0);
        } else {
            assert(f->GetDmrPacketSubid()==n%3+1);
            assert(f->GetDmrPacketId()==(n/3)%6);
        }
        delete packet;
    }
    assert(stream->empty());
    dstar_dvframe dv{};
    stream->Push(new CDvLastFramePacket(&dv,sid,frames%21));
    assert(!stream->empty());
    auto* end=stream->front(); stream->pop(); assert(end->IsLastPacket()); delete end;
    stream->Close(); assert(stream->IsEmpty()); stream->Unlock();
}
int main() {
    // 72 one-hot frames exercise the bijective packed DMR bit map.
    for(int b=0;b<72;++b) { Bytes x{},y{}; char plane[4][24]={};
        x[b/8]=1u<<(7-b%8); CSoftwareAmbe::UnpackDmr(x.data(),plane);
        int ones=0; for(auto& row:plane) for(char c:row) ones+=c;
        assert(ones==1); CSoftwareAmbe::PackDmr(plane,y.data()); assert(x==y);
    }
    TestReflector reflector;
    assert(NB_OF_MODULES==26);
    std::set<CPacketStream*> unique;
    for(unsigned i=0;i<26;i++) { auto* s=reflector.GetStream('A'+i); assert(s); unique.insert(s); }
    assert(unique.size()==26); assert(!reflector.GetStream('@')&&!reflector.GetStream('['));
    for(int codec:{CODEC_AMBEPLUS,CODEC_AMBE2PLUS}) {
        std::vector<std::vector<Bytes>> inputs,outputs;
        for(unsigned i=0;i<26;i++) { inputs.push_back(source(codec,i)); outputs.push_back(expected(codec,inputs.back())); }
        std::set<Bytes> distinct; for(auto& v:outputs) distinct.insert(v.back());
        assert(distinct.size()>=24); // distinct signals, no shared content
        std::vector<std::future<void>> jobs;
        auto begin=std::chrono::steady_clock::now();
        for(unsigned i=0;i<26;i++) jobs.push_back(std::async(std::launch::async,[&,i]{
            run_module(reflector.GetStream('A'+i),codec,i,inputs[i],outputs[i]);
        }));
        for(auto& job:jobs) job.get();
        for(unsigned i=0;i<26;i++) verify_wire(codec,i,outputs[i]);
        auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        // Same module reopened, identical fresh state.
        run_module(reflector.GetStream('A'),codec,0,inputs[0],outputs[0]);
        std::cout << (codec==CODEC_AMBEPLUS?"D-STAR -> DMR":"DMR -> D-STAR")
            << ": 26 modules, "<< frames*26 <<" frames, "<<distinct.size()
            <<" distinct final outputs, concurrent match, wire packet roundtrip, reopen match, "<<ms<<" ms"<<std::endl;
    }
    std::cout<<"Software AMBE stream tests passed"<<std::endl;
}
