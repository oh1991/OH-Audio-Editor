#include "studio_effects.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

using namespace Studio;
using Audio=std::vector<float>;
constexpr double tau=6.283185307179586;
constexpr size_t rate=48000;
#define REQUIRE(expr) do { if(!(expr)) { std::fprintf(stderr,"Line %d: %s\n",__LINE__,#expr);std::exit(1); } } while(false)

Audio render(const Audio& source,const Params& p,size_t chunk=4096,size_t first=0,size_t end=0,
             float resampleRate=48000) {
    Stream stream;
    if(!end)end=source.size()/2;
    Audio out(2*(end-first));
    for(size_t i=first;i<end;i+=chunk) {
        const auto n=static_cast<unsigned>(std::min(chunk,end-i));
        stream.read(source.data(),source.size()/2,2,i,end,n,resampleRate,p,&out[(i-first)*2]);
    }
    return out;
}
double energy(const Audio& data,size_t start=0,int channel=0) {
    double e=0;
    for(size_t j=2*start+channel;j<data.size();j+=2) e+=data[j]*data[j];
    return e;
}
void checkControls() {
    auto p=defaults();
    REQUIRE(count(5)==11 && count(6)==51 && count(7)==3 && !enabled(p));
    for(int i=0;i<OH_COUNT;++i){
        const Control& c=controls[i];
        REQUIRE(std::abs(c.clamp(c.initial)-c.initial)<1e-6);
        REQUIRE(std::abs(c.clamp(c.low-500)-c.low)<1e-6);
        REQUIRE(std::abs(c.clamp(c.high+500)-c.high)<1e-6);
        REQUIRE(c.clamp(std::numeric_limits<double>::quiet_NaN())==c.initial);
    }
    p[OH_CLEAN_PARAM(OH_CLICK)+1]=13;
    REQUIRE(changed(p,6)&&!enabled(p));
    p[OH_BASS]=77;p[OH_CLEAN_PARAM(OH_CLICK)]=100;p[OH_ISOLATE]=2;
    Settings settings;
    settings.publish(p);
    Params snapshot;
    REQUIRE(settings.read(snapshot)&&snapshot==p);
    for(int n=5;n<=7;++n){
        settings.bypass[n-5]=true;
        auto expected=p;reset(expected,n);
        REQUIRE(settings.read(snapshot)&&snapshot==expected&&!enabled(snapshot,n));
        settings.bypass[n-5]=false;
        REQUIRE(settings.read(snapshot)&&snapshot==p);
    }
}
void testSeparation(){
    Audio input(2*rate);
    for(size_t i=0;i<rate;++i) {
        const double mid=.18*std::sin(tau*440*i/rate);
        const double side=.18*std::sin(tau*1380*i/rate);
        input[2*i]=static_cast<float>(mid+side);
        input[2*i+1]=static_cast<float>(mid-side);
    }
    auto p=defaults();p[OH_ISOLATE]=1;
    const auto bed=render(input,p);
    p[OH_ISOLATE]=2;
    const auto voice=render(input,p,91);
    double err=0;
    for(size_t i=0;i<rate;++i) {
        const double mid=.5*(input[2*i]+input[2*i+1]);
        err+=std::pow(voice[2*i]-mid,2);
        for(unsigned c=0;c<2;++c)
            REQUIRE(std::abs(voice[2*i+c]+bed[2*i+c]-input[2*i+c])<1e-6);
    }
    REQUIRE(std::sqrt(err/rate)<.005);
}
void testCleanup(){
    Audio tone(4*rate);
    for(size_t i=0;i<tone.size()/2;++i)
        tone[2*i]=tone[2*i+1]=static_cast<float>(.3*std::sin(tau*60*i/rate));
    auto p=defaults();p[OH_CLEAN_PARAM(OH_HUM)]=100;
    auto hum=render(tone,p);
    REQUIRE(energy(hum,rate)<energy(tone,rate)*.00001);
    Audio clicks(10000);
    clicks[0]=clicks[512]=clicks[9998]=.8f;
    p=defaults();p[OH_CLEAN_PARAM(OH_CLICK)]=100;
    REQUIRE(energy(render(clicks,p))<1.e-10);
    p=defaults();p[OH_CLEAN_PARAM(OH_CLIP)]=100;p[OH_CLEAN_PARAM(OH_CLIP)+1]=-12;
    for(float sample:render(tone,p)) REQUIRE(std::abs(sample)<.2512);
    p=defaults();p[OH_CLEAN_PARAM(OH_DECLIP)]=100;p[OH_CLEAN_PARAM(OH_DECLIP)+1]=-3.8;
    Audio cut(tone.size());
    for(size_t j=0;j<cut.size();++j)cut[j]=static_cast<float>(std::clamp(.87*std::sin(tau*550*(j/2)/rate),-.65,.65));
    auto repaired=render(cut,p);
    double raw=0,fixed=0;
    for(size_t j=0;j<cut.size();++j){
        const double target=.87*std::sin(tau*550*(j/2)/rate);
        raw+=std::pow(target-cut[j],2);fixed+=std::pow(target-repaired[j],2);
    }
    REQUIRE(fixed<raw*.4);
}
void testTimeline(){
    Audio in(2*rate);
    for(size_t i=0;i<in.size();++i)in[i]=static_cast<float>(.2*std::sin(.003*i)+.13*std::sin(.429*i));
    auto p=defaults();
    REQUIRE(render(in,p,73)==in);
    for(int i=0;i<OH_BOOST_COUNT;i++)p[i]=100;
    for(int i=0;i<OH_CLEAN_COUNT;i++)p[OH_CLEAN_PARAM(i)]=100;
    p[OH_ISOLATE]=1;
    auto a=render(in,p,4096,111,rate-7);
    auto b=render(in,p,127,111,rate-7);
    REQUIRE(a==b && a.size()==2*(rate-7-111));
    for(float v:a) REQUIRE(std::isfinite(v)&&std::abs(v)<=1);
    for(size_t n:{1u,11u,511u,2047u,4097u}){
        const auto sil=render(Audio(2*n),p,37);
        REQUIRE(sil==Audio(2*n));
    }
    // Neither preroll nor zero-padded lookahead may pull outside the selection.
    const size_t first=133, end=rate-31;
    Audio window(in.begin()+2*first,in.begin()+2*end);
    REQUIRE(render(in,p,523,first,end,22050)==render(window,p,139,0,0,22050));
    // A tiny spectral amount exercises latency compensation at both boundaries.
    p=defaults();p[OH_CLEAN_PARAM(OH_MUSIC_NOISE)]=.00001;
    Audio ticks(16422);
    ticks[0]=.4f;ticks[3401]=-.3f;ticks.back()=.5f;
    const auto aligned=render(ticks,p,127);
    for(size_t i=0;i<ticks.size();++i) REQUIRE(std::abs(aligned[i]-ticks[i])<1e-6);
    Stream realtime;
    Audio transition(in.size());
    for(size_t i=0;i<rate;i+=256){
        p[OH_SUB]=(i/256)%3==0?24:0;
        p[OH_ISOLATE]=(i/256)%3;
        realtime.read(in.data(),rate,2,i,rate,static_cast<unsigned>(std::min<size_t>(256,rate-i)),
                      48000,p,transition.data()+2*i);
    }
    for(float v:transition)REQUIRE(std::isfinite(v)&&std::abs(v)<=1);
    realtime.reset();
    realtime.read(in.data(),rate,2,0,rate,512,48000,defaults(),transition.data());
    REQUIRE(std::equal(in.begin(),in.begin()+1024,transition.begin()));
}
int main(){
    checkControls();testCleanup();testSeparation();testTimeline();
    std::puts("Studio controls, bypass, repair, separation, latency, selections, live changes and reset OK.");
}
