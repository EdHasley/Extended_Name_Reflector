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
#include <thread>
#include <ctime>
#include <sys/resource.h>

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
    using CDextraProtocol::IsValidDvLastFramePacket;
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
// Exercise the real stream input timeline and the actual MMDVM queue cache.
static void loss_test() {
    TestClient client(CODEC_AMBEPLUS);
    CCallsign call("AF0WX"), rpt("XLX999"); rpt.SetModule('A');
    CDvHeaderPacket header(call,call,rpt,rpt,777,0);
    header.SetModuleId('A');
    CPacketStream stream;
    CDmrmmdvmStreamCacheItem cache;
    const auto input=source(CODEC_AMBEPLUS,0);
    assert(stream.Open(header,&client));
    cache.Begin(header);
    // Drop 1, 4, 5; duplicate 7; deliver old 6 after 8; wrap 20 -> 0.
    const unsigned arrivals[]={0,2,3,6,7,7,8,6,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23};
    const unsigned accepted[]={0,2,3,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23};
    const unsigned emitted[]={8,11,14,17,20,23};
    std::vector<unsigned> received,bursts;
    unsigned k=0;
    for(unsigned n:arrivals) {
        dstar_dvframe dv{}; std::memcpy(dv.AMBE,input[n].data(),9);
        stream.Push(new CDvFramePacket(&dv,777,n%21));
        while(!stream.empty()) {
            auto* f=static_cast<CDvFramePacket*>(stream.front()); stream.pop();
            assert(k<sizeof(accepted)/sizeof(*accepted));
            unsigned pos=accepted[k++];
            assert(pos==n);
            assert(f->GetDmrPacketId()==(pos/3)%6 && f->GetDmrPacketSubid()==pos%3+1);
            received.push_back(pos);
            if(cache.Accept(*f)) bursts.push_back(pos);
            delete f;
        }
    }
    assert(received==std::vector<unsigned>(std::begin(accepted),std::end(accepted)));
    assert(bursts==std::vector<unsigned>(std::begin(emitted),std::end(emitted)));
    stream.Close();
    // The opposite direction skips a complete lost DMR burst, ignores duplicates,
    // and preserves D-Star packet position across both sequence wraps.
    TestClient dm(CODEC_AMBE2PLUS);
    assert(stream.Open(header,&dm));
    auto dmInput=source(CODEC_AMBE2PLUS,0);
    for(unsigned n=0;n<24;n++) {
        if(n>=3 && n<6) continue;
        uint8_t sync[7]={};
        auto feed=[&](){stream.Push(new CDvFramePacket(dmInput[n].data(),sync,777,(n/3)%6,n%3+1));};
        feed();
        assert(stream.size()==1);
        auto* f=stream.front(); stream.pop();
        assert(f->GetDstarPacketId()==n%21);
        auto* frame=static_cast<CDvFramePacket*>(f);
        const uint8_t syncBytes[]={0x55,0x2d,0x16};
        const uint8_t fillBytes[]={0x70,0x4f,0x93};
        assert(std::memcmp(frame->GetDvData(),n%21==0?syncBytes:fillBytes,3)==0);
        delete f;
        feed(); assert(stream.empty());
    }
    stream.Close();
    // Cache must not combine frames across headers, stream IDs or end markers.
    uint8_t voice[9]={}, sync[7]={};
    CDvFramePacket a(voice,sync,777,0,1), b(voice,sync,777,0,2), c(voice,sync,777,0,3);
    CDvFramePacket wrong(voice,sync,778,0,2);
    dstar_dvframe dv{}; CDvLastFramePacket end(&dv,777,0);
    cache.Begin(header);
    assert(!cache.Accept(a)); assert(!cache.Accept(wrong));
    assert(!cache.Accept(c)); // missing second frame
    assert(!cache.Accept(a)); assert(!cache.Accept(b));
    cache.Begin(header); assert(!cache.Accept(c));
    assert(!cache.Accept(a)); assert(!cache.Accept(b)); assert(cache.Accept(c));
    assert(!cache.Accept(c)); assert(cache.End(end)); assert(!cache.End(end));
    assert(!cache.Accept(a)); assert(!cache.Accept(b)); assert(!cache.Accept(c));
    std::cout<<"Loss tests passed: D-Star gaps/duplicates/late frames, DMR burst loss/duplicates, wrap, incomplete burst and stream boundaries"<<std::endl;
}
// Exhaustive control-byte sweeps and boundary-length tests for the two
// live input parsers. These fixtures contain no speech or external traffic.
static void parser_matrix() {
    TestDextra ds;
    TestDmr dm;
    uint8_t draw[65]={}, mraw[65]={};
    std::memcpy(draw,"DSVT",4); draw[4]=0x20; draw[8]=0x20;
    draw[12]=0x34; draw[13]=0x12;
    std::memcpy(mraw,"DMRD",4); mraw[16]=0x34; mraw[17]=0x12;
    unsigned acceptedVoice=0, acceptedEnd=0, acceptedDmr=0;
    for(unsigned flag=0;flag<256;++flag) {
        draw[14]=flag; mraw[15]=flag;
        CBuffer d(draw,27), m(mraw,55);
        auto* voice=ds.IsValidDvFramePacket(d);
        auto* end=ds.IsValidDvLastFramePacket(d);
        assert((voice!=nullptr)==(flag<=20));
        assert((end!=nullptr)==(flag>=0x40&&flag<=0x54));
        if(voice) { assert(voice->GetStreamId()==0x1234); ++acceptedVoice; delete voice; }
        if(end) { assert(end->GetPacketId()==(flag&0x1F)); ++acceptedEnd; delete end; }
        CDvFramePacket* triplet[3]={};
        bool valid=dm.IsValidDvFramePacket(m,triplet);
        bool expected=(flag&0xC0)==0x80 && (flag&0x30)<=0x10 && (flag&15)<6;
        assert(valid==expected);
        for(auto* f:triplet) {
            assert((f!=nullptr)==valid);
            if(f) { assert(f->GetStreamId()==0x1234); delete f; }
        }
        acceptedDmr+=valid;
    }
    draw[14]=0; mraw[15]=0x90;
    for(unsigned length=0;length<=64;++length) {
        CBuffer d(draw,length), m(mraw,length);
        auto* f=ds.IsValidDvFramePacket(d);
        assert((f!=nullptr)==(length==27)); delete f;
        CDvFramePacket* t[3]={};
        assert(dm.IsValidDvFramePacket(m,t)==(length==55));
        for(auto* v:t) delete v;
    }
    draw[12]=draw[13]=mraw[16]=mraw[17]=0;
    CBuffer d(draw,27), m(mraw,55);
    assert(!ds.IsValidDvFramePacket(d));
    CDvFramePacket* t[3]={};
    assert(!dm.IsValidDvFramePacket(m,t));
    assert(acceptedVoice==21 && acceptedEnd==21 && acceptedDmr==12);
    std::cout<<"Parser matrix: all 256 control bytes per parser, lengths 0-64, zero SID, valid terminator PID normalization passed"<<std::endl;
}
static void policy_test() {
    auto &policy=CSoftwareAmbePolicy::Instance();
    assert(policy.Configure("AB","1"));
    assert(!policy.Configure("AAB","1"));
    assert(!policy.Configure("A","27"));
    assert(!policy.Configure("A","-1"));
    assert(!policy.Configure("a","1"));
    assert(policy.Status().enabled==3 && policy.Status().limit==1);
    TestClient dstar(CODEC_AMBEPLUS), dmr(CODEC_AMBE2PLUS);
    CCallsign call("AF0WX"), rpt("XLX999");
    rpt.SetModule('A'); CDvHeaderPacket ha(call,call,rpt,rpt,901,0);
    rpt.SetModule('B'); CDvHeaderPacket hb(call,call,rpt,rpt,902,0);
    rpt.SetModule('C'); CDvHeaderPacket hc(call,call,rpt,rpt,903,0);
    CPacketStream a,b,c;
    assert(a.Open(ha,&dstar) && b.Open(hb,&dmr) && c.Open(hc,&dstar));
    auto status=policy.Status();
    assert(status.count==1 && status.peak==1 && status.active==1 && status.capped==1 && status.disabled==1);
    assert(!policy.Configure("ALL","26"));
    auto verify=[](CPacketStream& stream, const CDvHeaderPacket& h,int native) {
        stream.Push(new CDvHeaderPacket(h));
        dstar_dvframe dv{}; uint8_t voice[9]={}, sync[7]={};
        CDvFramePacket* f=native==CODEC_AMBE2PLUS ?
            new CDvFramePacket(voice,sync,h.GetStreamId(),0,1) :
            new CDvFramePacket(&dv,h.GetStreamId(),0);
        stream.Push(f);
        stream.Push(new CDvLastFramePacket(&dv,h.GetStreamId(),1));
        assert(stream.size()==3);
        while(!stream.empty()) {
            auto *p=stream.front(); stream.pop();
            assert(p->GetNativeCodec()==native);
            auto *copy=p->Duplicate(); assert(copy->GetNativeCodec()==native);
            assert(copy->CanRouteTo(PROTOCOL_DEXTRA)==(native!=CODEC_AMBE2PLUS));
            assert(copy->CanRouteTo(PROTOCOL_DMRMMDVM)==(native!=CODEC_AMBEPLUS));
            assert(copy->CanRouteTo(PROTOCOL_XLX)==(native==CODEC_NONE));
            delete copy; delete p;
        }
    };
    verify(a,ha,CODEC_NONE); verify(b,hb,CODEC_AMBE2PLUS); verify(c,hc,CODEC_AMBEPLUS);
    a.Close(); assert(policy.Status().count==0);
    // No mid-call promotion: native-only stays native until fresh header.
    assert(b.CanRouteTo(PROTOCOL_DMRMMDVM) && !b.CanRouteTo(PROTOCOL_DEXTRA));
    b.Close(); c.Close();
    assert(b.Open(hb,&dmr)); assert(policy.Status().active==2);
    b.Close(); assert(policy.Status().count==0);
    assert(policy.Configure("NONE","0"));
    assert(a.Open(ha,&dstar)); assert(!a.CanRouteTo(PROTOCOL_DMRMMDVM)); a.Close();
    assert(policy.Configure(nullptr,nullptr));
    std::cout<<"Policy: selected modules, cap, native-only copies, lease release/reuse, invalid configuration, all-off passed"<<std::endl;
}

// Paced CPU-only test on actual packet-stream objects, alternating codecs.
// Each frame is due every 20 ms. Count missed 20-ms completion deadlines.
static void load_test() {
    using Clock=std::chrono::steady_clock;
    auto &policy=CSoftwareAmbePolicy::Instance();
    assert(policy.Configure(nullptr,nullptr));
    for(unsigned n:{1,5,10,15,20,26}) {
        const unsigned seconds=n==26?30:5;
        const unsigned count=seconds*50;
        std::vector<std::vector<Bytes>> sources;
        for(unsigned i=0;i<n;i++) sources.push_back(source(i%2?CODEC_AMBE2PLUS:CODEC_AMBEPLUS,i));
        std::atomic<unsigned> ready{0}, late{0}, completed{0}, failures{0};
        std::atomic<bool> go{false};
        Clock::time_point start;
        std::vector<std::future<double>> jobs;
        for(unsigned i=0;i<n;i++) jobs.push_back(std::async(std::launch::async,[&,i]{
            const int codec=i%2?CODEC_AMBE2PLUS:CODEC_AMBEPLUS;
            TestClient client(codec); CPacketStream stream;
            CCallsign call("AF0WX"),rpt("XLX999"); rpt.SetModule('A'+i);
            CDvHeaderPacket header(call,call,rpt,rpt,2000+i,0);
            assert(stream.Open(header,&client));
            ++ready; while(!go.load()) std::this_thread::yield();
            double worst=0;
            for(unsigned k=0;k<count;k++) {
                const auto due=start+std::chrono::milliseconds(20*k);
                std::this_thread::sleep_until(due);
                const auto &bytes=sources[i][k%frames];
                if(codec==CODEC_AMBEPLUS) {
                    dstar_dvframe dv{}; std::memcpy(dv.AMBE,bytes.data(),9);
                    stream.Push(new CDvFramePacket(&dv,2000+i,k%21));
                } else {
                    uint8_t sync[7]={};
                    stream.Push(new CDvFramePacket(bytes.data(),sync,2000+i,(k/3)%6,k%3+1));
                }
                const auto end=Clock::now();
                const double ms=std::chrono::duration<double,std::milli>(end-due).count();
                worst=std::max(worst,ms);
                if(ms>20) ++late;
                if(stream.empty()) { ++failures; continue; }
                auto *packet=stream.front(); stream.pop();
                if(packet->GetNativeCodec()!=CODEC_NONE) ++failures;
                delete packet; ++completed;
            }
            stream.Close(); return worst;
        }));
        while(ready.load()!=n) std::this_thread::yield();
        assert(policy.Status().count==n);
        const auto cpu=std::clock();
        start=Clock::now()+std::chrono::milliseconds(100); go.store(true);
        double maxMs=0;
        for(auto &job:jobs) maxMs=std::max(maxMs,job.get());
        const double elapsed=std::chrono::duration<double>(Clock::now()-start).count();
        const double cpuSec=double(std::clock()-cpu)/CLOCKS_PER_SEC;
        rusage usage{}; getrusage(RUSAGE_SELF,&usage);
        assert(policy.Status().count==0 && completed==n*count && failures==0);
        std::cout<<"Load "<<n<<" modules, "<<seconds<<" s, "<<completed
                 <<" frames, "<<late<<" missed 20ms deadlines, max completion "<<maxMs
                 <<" ms, CPU core equivalents "<<cpuSec/elapsed
                 <<", process peak RSS "<<usage.ru_maxrss<<" KiB"<<std::endl;
    }
}
int main(int argc,char **argv) {
    if(argc==2 && std::string(argv[1])=="--load") { load_test(); return 0; }
    policy_test();
    parser_matrix();
    loss_test();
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
