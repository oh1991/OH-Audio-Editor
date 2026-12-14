#include "studio_effects.h"
#include "sample_rate_dsp.h"
#include <cstring>
#include <type_traits>

namespace Studio {
namespace {
constexpr double pi=3.14159265358979323846;
constexpr int maxN=2048, bins=maxN/2+1, echoN=4096;

inline double mx(double a,double b){return a>b?a:b;}
inline double mn(double a,double b){return a<b?a:b;}
inline double absd(double a){return a<0?-a:a;}
inline double limit(double x,double lo,double hi){return mn(hi,mx(lo,x));}
inline double unit(double x){return limit(x,0,1);}
inline double mix(double a,double b,double t){return a+(b-a)*t;}
inline double sq(double x){return x*x;}
inline double root(double x){
    return std::sqrt(x);
}
inline double db(double x){return std::exp(0.11512925464970229*x);}
inline double tiny(double x){return absd(x)<1e-26?0:x;}
inline double clean(double x){return x>=-32 && x<=32?x:0;}
inline double ramp(double x,double lo,double hi){return unit((x-lo)/(hi-lo));}
inline double sat(double x){return x/(1+absd(x));}
inline double soft(double x, double knee, double top){
    double a=absd(x);
    if(a<=knee)return x;
    double y=knee+(top-knee)*sat((a-knee)/(top-knee));
    return x<0?-y:y;
}
struct Filter {
    double b0,b1,b2,a1,a2,z1,z2;
    enum Kind { Low, High, Peak, Notch };
    void set(Kind kind,double hz,double q,double rate,double gain=0){
        double w=2*pi*limit(hz,8,.46*rate)/rate;
        double c=std::cos(w), alpha=std::sin(w)/(2*q), A=db(gain*.5);
        double a0=1+alpha;
        a1=-2*c; a2=1-alpha;
        if(kind==Low){b0=b2=.5*(1-c);b1=1-c;}
        if(kind==High){b0=b2=.5*(1+c);b1=-1-c;}
        if(kind==Peak){b0=1+alpha*A;b1=a1;b2=1-alpha*A;a0=1+alpha/A;a2=1-alpha/A;}
        if(kind==Notch){b0=b2=1;b1=a1;}
        b0/=a0;b1/=a0;b2/=a0;a1/=a0;a2/=a0;
    }
    double run(double x){
        double y=b0*x+z1;
        z1=tiny(b1*x-a1*y+z2);z2=tiny(b2*x-a2*y);
        return y;
    }
};
struct Channel {
    Filter hum[8],presence,weight,sub,low,octave,tweet,air;
    double ring[1024],recent,stepAvg,lowEnv,polarity;
    double delay[echoN],damping;
    int mouthHold,plateau;
};
struct Bin {
    double noise,slow,peak,previous,mask,vocal,minNow,minLast;
};
struct State {

    int sr,n,h,idx,since,binsReady,age,repairDelay,echoIndex,echo1,echo2,ear,notches;
    unsigned cursor;
    bool spectral,spatial;
    double p[OH_COUNT],amp[OH_CLEAN_COUNT],boost[OH_BOOST_COUNT];
    double envelope,atk,rel,theta,dTheta,lowAtk,lowRel,deltaRate;
    double previousBass,thump,pop,cloth,ess,breath,bleed,plosive,wind;
    double win[maxN],twR[bins],twI[bins];
    int rev[maxN];
    double input[2][maxN],output[2][maxN],re[2][maxN],im[2][maxN];
    double mag[bins],prefix[bins+1];
    Bin hist[bins];
    Channel c[2];

    double a(int i) const {return p[OH_CLEAN_PARAM(i)+1];}
    double b(int i) const {return p[OH_CLEAN_PARAM(i)+2];}
    double amt(int i) const {return amp[i];}
    double coef(double ms) const {return 1-std::exp(-1000/(sr*ms));}
    double decay(double ms) const {return std::exp(-1000.*h/(sr*ms));}
    void prepare(const double* params){
        sr=48000;
        for(int i=0;i<OH_COUNT;i++){
            double x=params[i];
            p[i]=x>=-1e5 && x<=1e5?x:0;
        }
        for(int i=0;i<OH_BOOST_COUNT;i++) boost[i]=unit(p[i]*.01);
        for(int i=0;i<OH_CLEAN_COUNT;i++){
            amp[i]=unit(p[OH_CLEAN_PARAM(i)]*.01);
            if(!amp[i])continue;

            if(i==OH_CLICK || i==OH_MOUTH || i==OH_DECLIP || i==OH_CRACKLE)
                repairDelay=int(.0023*sr)+4;
            else if(i!=OH_HUM && i!=OH_CLIP)spectral=true;
        }
        p[OH_ISO_MIX]=unit(p[OH_ISO_MIX]*.01);
        p[OH_ISO_FOCUS]=unit(p[OH_ISO_FOCUS]*.01);
        if((p[OH_ISOLATE]==1||p[OH_ISOLATE]==2)&&p[OH_ISO_MIX]>0)spectral=true;
        else p[OH_ISOLATE]=0;
        spatial=boost[OH_AMBIENCE]+boost[OH_SURROUND]+boost[OH_SOUND8D]>0;
        atk=coef(5);rel=coef(160);lowAtk=coef(7);lowRel=coef(100);deltaRate=coef(2.2);
        dTheta=2*pi*(.065+.125*boost[OH_SOUND8D])/sr;
        echo1=int(.03291*sr)|1;echo2=int(.04719*sr)|1;ear=int(.00054*sr);
        notches=int(limit(b(OH_HUM),1,8));
        for(auto &ch:c){
            ch.polarity=1;
            for(int k=0;k<notches;k++)
                ch.hum[k].set(Filter::Notch,(a(OH_HUM)<55?50.:60.)*(k+1),30+8*k,sr);
            ch.presence.set(Filter::Peak,3100,.74,sr,4.8*boost[OH_FIDELITY]);
            ch.weight.set(Filter::Peak,96,.85,sr,8*boost[OH_BASS]);
            ch.sub.set(Filter::Peak,43,.79,sr,9*boost[OH_SUB]);
            ch.low.set(Filter::Low,118,.707,sr);
            ch.octave.set(Filter::Low,56,.71,sr);
            ch.tweet.set(Filter::Peak,7700,.72,sr,6.8*boost[OH_TWEETER]);
            ch.air.set(Filter::Peak,15500,.82,sr,7.5*boost[OH_SUPER]);
        }
        if(spectral){
            n=maxN;
            h=n/4;
            for(int i=0;i<n;i++){
                win[i]=std::sin(pi*(i+.5)/n);
                int j=0;
                for(int m=n>>1,v=i;m;m>>=1,v>>=1)j=(j<<1)|(v&1);
                rev[i]=j;
                if(i<=n/2){twR[i]=std::cos(2*pi*i/n);twI[i]=std::sin(2*pi*i/n);hist[i].mask=1;}
            }
        }
        clipThreshold=db(limit(a(OH_DECLIP),-14,0));
        // Leave headroom to reconstruct plateaus near digital full scale.
        restoreGain=mix(1,1/mx(1,1.36*clipThreshold),amt(OH_DECLIP));
        crackleMin=db(limit(b(OH_CRACKLE),-85,-20));
        ceiling=db(limit(a(OH_CLIP),-24,0));
        knee=ceiling*(1-.5*unit(b(OH_CLIP)*.01)-.001);
    }
    void fft(double* r,double* v,bool inverse) const {
        for(int i=0;i<n;i++)if(rev[i]>i){
            int j=rev[i];
            double tmp=r[i];r[i]=r[j];r[j]=tmp;
            tmp=v[i];v[i]=v[j];v[j]=tmp;
        }
        for(int len=2;len<=n;len*=2){
            int half=len/2,step=n/len;
            for(int i=0;i<n;i+=len)for(int k=0;k<half;k++){
                int j=i+k,q=j+half;
                double wr=twR[k*step],wi=inverse?twI[k*step]:-twI[k*step];
                double rr=wr*r[q]-wi*v[q],ii=wi*r[q]+wr*v[q];
                r[q]=r[j]-rr;v[q]=v[j]-ii;r[j]+=rr;v[j]+=ii;
            }
        }
    }
    double band(double from,double to) const {
        int l=int(limit(from*n/sr+.5,0,n/2+1)),r=int(limit(to*n/sr+.5,l,n/2+1));
        return prefix[r]-prefix[l];
    }
    // Sine-windowed FFT, 75% overlap. Both channels share the detectors.
    // Reconstruct with the original phase and normalize the four overlapping windows.
    void frame(){
        const int half=n/2;
        const double hz=double(sr)/n;
        for(int ch=0;ch<2;ch++){
            for(int i=0;i<n;i++){re[ch][i]=input[ch][(idx+i)&(n-1)]*win[i];im[ch][i]=0;}
            fft(re[ch],im[ch],false);
        }
        double highSum=0,highEnergy=0;
        int highBins=0;
        for(int k=0;k<=half;k++){
            double power=(sq(re[0][k])+sq(im[0][k])+sq(re[1][k])+sq(im[1][k]))*2/(n*n);
            mag[k]=power;
            prefix[k+1]=prefix[k]+power;
            if(k*hz>1800 && k*hz<14000){highSum+=root(power);highEnergy+=power;highBins++;}
        }
        const double total=prefix[half+1]+1e-24, level=root(total);
        const double flat=unit(sq(highSum)/(mx(1,highBins)*highEnergy+1e-24));
        const double bass=band(0,205);
        double onset=unit((bass-previousBass*1.45)/(bass+1e-8));
        previousBass=mix(previousBass,bass,.28);
        auto follow=[&](double &state,double target,double release){
            state=mx(target,state*decay(release));if(state<1e-12)state=0;
        };
        const double thHz=limit(a(OH_THUMP),55,410),popHz=limit(a(OH_POP),55,300);
        const double brHz=limit(b(OH_BREATH),1200,6800);
        const double esHz=limit(a(OH_DEESS),2200,11000);
        const double plHz=limit(a(OH_PLOSIVE),60,340),windHz=limit(a(OH_WIND),60,350);
        const double clHz=limit(a(OH_CLOTH),450,4000);
        follow(thump,onset*ramp(band(0,thHz)/total,.13,.65),limit(b(OH_THUMP),25,350));
        follow(pop,ramp(band(0,popHz)/total,.18,.7)*unit((onset+.11)*(.42+unit(.01*b(OH_POP))*1.8)),55);
        follow(breath,unit(flat*2)*ramp(band(brHz,18000)/total,.14,.66)
            *(1-ramp(level,db(limit(a(OH_BREATH),-60,-8)),db(limit(a(OH_BREATH),-60,-8)+10))),84);
        follow(bleed,ramp(level/db(limit(a(OH_BLEED),-80,-8)),.28,1.2),limit(b(OH_BLEED),20,700));
        const double sThreshold=db(limit(b(OH_DEESS),-38,-3));
        follow(ess,ramp(root(band(esHz*.75,esHz*1.6)/total),sThreshold,mn(1.,sThreshold+.42)),62);
        follow(plosive,ramp(band(0,plHz)/total,.53-.004*limit(b(OH_PLOSIVE),0,100),.83)
            *(.32+.68*onset),100);
        follow(cloth,unit(flat*1.6)*ramp(band(clHz,10000)/total,.65-.0055*limit(b(OH_CLOTH),0,100),.86),110);
        follow(wind,ramp(band(0,windHz)/total,.63-.006*limit(b(OH_WIND),0,100),.9),210);
        const double tail=decay(limit(a(OH_REVERB),80,1600)),slow=decay(210);
        const double vn=sq(db(limit(a(OH_VOICE_NOISE),-80,-12)))/half;
        const double mnFloor=sq(db(limit(a(OH_MUSIC_NOISE),-90,-12)))/half;
        const double focus=p[OH_ISO_FOCUS];
        const bool doIso=p[OH_ISOLATE]!=0;
        const bool rotate=++age*h>=sr*.48;
        if(rotate)age=0;
        for(int k=0;k<=half;k++){
            Bin &z=hist[k];
            const double f=k*hz, power=mag[k];
            int l=k>4?k-4:0,r=k+5<half+1?k+5:half+1;
            double local=(prefix[r]-prefix[l])/(r-l);
            double tone=ramp(power/(local+1e-24),1.2,4.8);
            if(!binsReady){z.minNow=z.minLast=z.noise=power;z.slow=power;}
            z.slow=mix(power,z.slow,slow);
            z.minNow=mn(z.minNow,power);
            if(rotate){z.minLast=z.minNow;z.minNow=power;}
            double estimate=mn(z.minNow,z.minLast)*2+.09*z.slow;
            z.noise=mix(z.noise,estimate,z.noise>estimate?.25:.045);
            double voiceBand=ramp(f,70,190)*(1-ramp(f,5200,11000));
            double gain=1;
            if(amt(OH_VOICE_NOISE)){
                double floor=vn+mn(z.noise*2,vn*12);
                double protect=1-unit(b(OH_VOICE_NOISE)*.01)*voiceBand*(.42+.58*tone);
                gain*=1-.96*amt(OH_VOICE_NOISE)*protect*floor/(power*.25+floor);
            }
            if(amt(OH_MUSIC_NOISE)){
                double floor=mnFloor+mn(z.noise,8*mnFloor);
                double transient=ramp(power/(z.slow+1e-24),1.6,6);
                double protect=unit(b(OH_MUSIC_NOISE)*.01)*mx(tone,transient);
                gain*=1-.91*amt(OH_MUSIC_NOISE)*(1-protect)*floor/(power*.5+floor);
            }
            gain*=1-.92*amt(OH_THUMP)*thump*(1-ramp(f,thHz*.6,thHz*1.9));
            gain*=1-.95*amt(OH_POP)*pop*(1-ramp(f,popHz*.63,popHz*1.2));
            gain*=1-.90*amt(OH_BREATH)*breath*(.38+.62*ramp(f,brHz*.35,brHz));
            gain*=1-.985*amt(OH_BLEED)*(1-bleed);
            gain*=1-.91*amt(OH_DEESS)*ess*ramp(f,.60*esHz,esHz)*(1-ramp(f,esHz*1.55,esHz*2.55));
            gain*=1-.90*amt(OH_PLOSIVE)*plosive*(1-ramp(f,.35*plHz,1.42*plHz));
            z.peak=mx(z.peak*tail,power);
            double falling=unit(1-power/(z.peak+1e-24));
            double stable=1-ramp(power/(z.previous+1e-24),1.05,2.2);
            gain*=1-.86*amt(OH_REVERB)*falling*stable*(1-.78*tone*unit(b(OH_REVERB)*.01));
            gain*=1-.87*amt(OH_CLOTH)*cloth*ramp(f,.54*clHz,clHz)*(1-.68*tone);
            gain*=1-.965*amt(OH_WIND)*wind*(1-ramp(f,.26*windHz,windHz*1.38));
            z.previous=power;
            z.mask=mix(z.mask,gain,gain<z.mask?.76:.41);
            double mr=.5*(re[0][k]+re[1][k]),mi=.5*(im[0][k]+im[1][k]);
            double srPart=re[0][k]-mr,si=im[0][k]-mi;
            if(doIso){
                // Complementary estimates: the side signal stays with the accompaniment.
                const double midP=sq(mr)+sq(mi),sideP=sq(srPart)+sq(si);
                const double center=midP/(midP+sideP*(1.5+10*focus)+1e-25);
                double range=ramp(f,45+50*focus,105+100*focus)*(1-ramp(f,6400-2600*focus,12500-3900*focus));
                double vocal=range*center*(1-.30*focus*flat*(1-tone));
                z.vocal=mix(z.vocal,vocal,binsReady?.71:1.);
                double take=p[OH_ISO_MIX];
                double midGain=p[OH_ISOLATE]==1?1-take*z.vocal:1-take*(1-z.vocal);
                double sideGain=p[OH_ISOLATE]==1?1:1-take;
                mr*=midGain;mi*=midGain;srPart*=sideGain;si*=sideGain;
            }
            for(int ch=0;ch<2;ch++){
                double sign=ch?-1:1;
                re[ch][k]=(mr+sign*srPart)*z.mask;im[ch][k]=(mi+sign*si)*z.mask;
                if(k>0 && k<half){re[ch][n-k]=re[ch][k];im[ch][n-k]=-im[ch][k];}
            }
        }
        binsReady=1;
        for(int ch=0;ch<2;ch++){
            fft(re[ch],im[ch],true);
            for(int i=0;i<n;i++)output[ch][(idx+i)&(n-1)]+=re[ch][i]*win[i]*(.5/n);
        }
    }
    // The lookahead ring can inspect the far end of a short click or clipped peak.
    double repair(Channel &ch,double raw){
        ch.ring[(cursor+repairDelay)&1023]=raw;
        auto sample=[&](int j){return ch.ring[(cursor+j)&1023];};
        double x=sample(0),left=sample(-1),right=sample(1);
        double avg=ch.stepAvg+1e-7;
        ch.stepAvg=tiny(mix(ch.stepAvg,mn(absd(x-left),.006+avg*6),deltaRate));
        double deviation=absd(x-.5*(left+right));
        if(amt(OH_DECLIP)){
            const double threshold=clipThreshold;
            if(absd(x)<threshold-1e-8 || x*left<0)ch.plateau=0;
            if(absd(x)>=threshold-1e-8){
                int length=int(sr*.001*limit(b(OH_DECLIP),.1,2.0))+1;
                int i=ch.plateau+1,j=1;
                if(ch.plateau<=length)ch.plateau++;
                const double sign=x>=0?1:-1;
                while(i+j-1<=length && sign*sample(j)>=threshold-1e-8)j++;
                if(i+j-1<=length){
                    double t=double(i)/(i+j),u=1-t;
                    double y0=sample(-i),y1=sample(j);
                    double s0=(y0-sample(-i-1))*(i+j);
                    double s1=(sample(j+1)-y1)*(i+j);
                    double curve=u*u*((1+2*t)*y0+t*s0)+t*t*((1+2*u)*y1-u*s1);
                    x=mix(x,sign*limit(sign*curve,absd(x),1.4),amt(OH_DECLIP));
                }
            }
        }
        if(amt(OH_CLICK)){
            const double cut=(.008+avg)*(8.5-7*unit(a(OH_CLICK)*.01));
            int width=int(limit(b(OH_CLICK),1,12));
            if(absd(x-left)>cut){
                for(int j=1;j<=width;j++){
                    double y=sample(j);
                    if(absd(y-left)>.58*absd(x-left) || absd(sample(j+1)-y)>cut)continue;
                    for(int q=0;q<j;q++){
                        double target=mix(left,y,double(q+1)/(j+1));
                        ch.ring[(cursor+q)&1023]=mix(sample(q),target,amt(OH_CLICK));
                    }
                    x=sample(0);
                    break;
                }
            }
        }
        if(amt(OH_CRACKLE)){
            double gate=crackleMin+avg*(4.8-4*unit(a(OH_CRACKLE)*.01));
            double crest=absd(x-.5*(left+right));
            if((x-left)*(x-right)>0 && crest>gate)
                x=mix(x,.5*(left+right),amt(OH_CRACKLE)*unit((crest-gate)/(gate+.001)));
        }
        if(amt(OH_MOUTH)){
            const double detection=(.004+avg)*(6.2-5.1*unit(a(OH_MOUTH)*.01));
            if(deviation>detection && deviation>1.4*absd(left-right))
                ch.mouthHold=int(sr*.001*limit(b(OH_MOUTH),1,24));
            if(ch.mouthHold>0){
                double envelopeM=unit(ch.mouthHold/(sr*.001*limit(b(OH_MOUTH),1,24)));
                double local=.2*(sample(-2)+left+x+right+sample(2));
                x=mix(x,local,.95*amt(OH_MOUTH)*envelopeM);
                ch.mouthHold--;
            }
        }
        ch.ring[cursor&1023]=x;
        return x;
    }
    double crackleMin,ceiling,knee,clipThreshold,restoreGain;
    // Keep synthetic bass separate from the two linear bass filters.
    double enhance(Channel &ch,double x){
        if(boost[OH_BASS])x=ch.weight.run(x);
        if(boost[OH_SUB])x=ch.sub.run(x);
        if(boost[OH_HYPERBASS] || boost[OH_EPICENTER]){
            double low=ch.low.run(x);
            double s=absd(low);
            ch.lowEnv=tiny(mix(ch.lowEnv,s,s>ch.lowEnv?lowAtk:lowRel));
            if(boost[OH_HYPERBASS]){
                double y=low/(.045+ch.lowEnv);
                x+=boost[OH_HYPERBASS]*ch.lowEnv*(1.5*sat(2*y)-.45*y);
            }
            if(boost[OH_EPICENTER]){
                double threshold=ch.lowEnv*.18+1e-6;
                if(low< -threshold)ch.recent=-1;
                if(low>threshold && ch.recent<0){ch.polarity=-ch.polarity;ch.recent=1;}
                double oct=ch.octave.run(ch.polarity*ch.lowEnv);
                x+=.72*boost[OH_EPICENTER]*oct;
            }
        }
        if(boost[OH_FIDELITY])x=ch.presence.run(x);
        if(boost[OH_TWEETER])x=ch.tweet.run(x);
        if(boost[OH_SUPER])x=ch.air.run(x);
        return x;
    }
    void space(double &l,double &r){
        const int j=echoIndex;
        auto delayed=[&](int ch,int lag){return c[ch].delay[(j-lag)&(echoN-1)];};
        double a1=delayed(0,echo1),a2=delayed(1,echo2);
        c[0].damping=tiny(mix(c[0].damping,.77*a1+.23*a2,.36));
        c[1].damping=tiny(mix(c[1].damping,.77*a2-.23*a1,.36));
        double room=boost[OH_AMBIENCE];
        c[0].delay[j]=l+room*.61*c[1].damping;
        c[1].delay[j]=r+room*.61*c[0].damping;
        double s=boost[OH_SURROUND]*(.32*(l-r)+.19*(delayed(0,ear*15)-delayed(1,ear*24)));
        l+=s+room*(.32*c[0].damping+.14*delayed(1,ear*29));
        r+=-s+room*(.32*c[1].damping+.14*delayed(0,ear*37));
        if(boost[OH_SOUND8D]){
            double pan=std::sin(theta)*boost[OH_SOUND8D];
            theta+=dTheta;
            if(theta>2*pi)theta-=2*pi;
            double dt=absd(pan)*ear;
            int whole=int(dt);
            int other=pan>0?0:1;
            double lag=mix(delayed(other,whole),delayed(other,whole+1),dt-whole);
            if(pan>0)l=mix(l,lag,.58*pan);
            else r=mix(r,lag,-.58*pan);
            l*=root(1-.85*pan);r*=root(1+.85*pan);
        }
        echoIndex=(j+1)&(echoN-1);
    }
    double outputSample(double x) const {
        x*=restoreGain;
        if(amt(OH_CLIP))x=mix(x,soft(x,knee,ceiling),amt(OH_CLIP));
        return soft(x,.93,.999);
    }
    void tick(double &l,double &r){
        double y[2]={clean(l),clean(r)};
        for(int ch=0;ch<2;ch++){
            if(repairDelay)y[ch]=repair(c[ch],y[ch]);
            if(amt(OH_HUM)){
                double x=y[ch];
                for(int k=0;k<notches;k++)x=c[ch].hum[k].run(x);
                y[ch]=mix(y[ch],x,amt(OH_HUM));
            }
            if(spectral){
                input[ch][idx]=y[ch];y[ch]=output[ch][idx];output[ch][idx]=0;
            }
        }
        cursor++;
        if(spectral){
            idx=(idx+1)&(n-1);
            if(++since==h){since=0;frame();}
        }
        l=enhance(c[0],y[0]);r=enhance(c[1],y[1]);
        if(boost[OH_DYNAMIC]){
            double peak=mx(absd(l),absd(r));
            envelope=tiny(mix(envelope,peak,peak>envelope?atk:rel));
            double gain=mix(1,2.25/root(1+5.1*envelope),boost[OH_DYNAMIC]);
            l*=gain;r*=gain;
        }
        if(spatial)space(l,r);
        l=outputSample(l);r=outputSample(r);
    }
};
}
namespace {
struct Source {
    const float* samples;
    size_t total, start, end;
    int channels;
    float rate;
    double at(size_t i,int channel,bool bounded) const {
        if(i>=end) return 0;
        const int c=std::min(channel,channels-1);
        if(std::abs(rate-48000.f)<.5f) return samples[i*channels+c];
        // The default path retains the editor's original resampling grid.
        const size_t base=bounded?start:0;
        return SampleRateDsp::VirtualResample(samples+base*channels,
            bounded?end-base:total,channels,c,static_cast<double>(i-base),rate);
    }
};
struct Voice {
    State state;
    bool active=false;
    size_t next=0;
    void advance(const Source& src,double& l,double& r) {
        l=src.at(next,0,active);
        r=src.at(next,1,active);
        ++next;
        if(active) state.tick(l,r);
    }
    void prime(const Source& src,size_t at,const Params& p) {
        active=enabled(p);
        next=at;
        if(!active) return;
        static_assert(std::is_trivially_copyable_v<State>);
        std::memset(&state,0,sizeof(state));
        state.prepare(p.data());
        // Preroll on parameter changes avoids cold filters and silence. The
        // input cursor leads the output cursor exactly by the algorithm delay.
        next-=std::min<size_t>(4096,at-src.start);
        state.theta=std::fmod((next-src.start)*state.dTheta,2*pi);
        const size_t until=at+state.n+state.repairDelay;
        double l,r;
        while(next<until) advance(src,l,r);
    }
};
}
struct Stream::Impl {
    Voice bank[2];
    int current=0;
    unsigned fade=0;
    static constexpr unsigned rampFrames=384;
    size_t offset=0, start=0, end=0;
    bool valid=false;
    float rate=48000;
    Params applied{};
};
Stream::Stream():impl(new Impl) {}
Stream::~Stream()=default;
void Stream::reset(){impl->valid=false;}
void Stream::read(const float* samples,size_t total,int channels,size_t first,size_t end,
                  unsigned frames,float resampleRate,const Params& p,float* out) {
    auto& s=*impl;
    const bool restart=!s.valid||s.offset!=first||s.end!=end||s.rate!=resampleRate;
    if(restart) s.start=first;
    const Source src{samples,total,s.start,end,channels,resampleRate};
    if(restart || s.applied!=p){
        // When a fresh edit arrives mid-fade, keep the louder path.
        if(!restart && s.fade<=Impl::rampFrames/2) s.current^=1;
        s.bank[s.current].prime(src,first,p);
        s.fade=restart?0:Impl::rampFrames;
        s.applied=p;
        s.end=end;
        s.rate=resampleRate;
        s.valid=true;
    }
    auto& live=s.bank[s.current];
    if(!live.active && !s.fade && channels==2 && std::abs(resampleRate-48000.f)<.5f &&
        first<=end && end<=total && frames<=end-first){
        std::copy_n(samples+2*first,2*static_cast<size_t>(frames),out);
        s.offset=live.next=first+frames;
        return;
    }
    for(unsigned i=0;i<frames;++i){
        double l,r;
        live.advance(src,l,r);
        if(s.fade){
            double oldL,oldR;
            s.bank[s.current^1].advance(src,oldL,oldR);
            const double t=static_cast<double>(--s.fade)/Impl::rampFrames;
            l=mix(l,oldL,t);
            r=mix(r,oldR,t);
        }
        out[i*2]=static_cast<float>(l);
        out[i*2+1]=static_cast<float>(r);
    }
    s.offset=first+frames;
}
}
