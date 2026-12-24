#include "silence.h"
#include <cassert>
using namespace pauses;
int main() {
    std::vector<float> data(2*290);
    data[48*2+1]=1;
    data[145*2]=1;
    Settings s;
    s.minimum=1;
    s.limit=2;
    auto gaps=detect(data,0,290,s);
    assert(gaps.size()==3 && gaps[2].length==144);
    s.filter=1;
    assert(detect(data,0,290,s).size()==1 && detect(data,0,290,s)[0].length==48);
    s.filter=2;
    assert(detect(data,0,290,s).size()==1 && detect(data,0,290,s)[0].length==144);
    assert(render(data,gaps,s,{})==std::vector<float>({0,1,1,0}));
    s.mode=Mode::Resize;
    s.duration=1;
    assert(render(data,gaps,s,{}).size()==292);
    s.mode=Mode::Tone;
    auto tone=render(data,gaps,s,{});
    assert(tone.size()==data.size() && tone[2]>0 && tone[2]==tone[3] && tone[97]==1);
    s.mode=Mode::File;
    std::vector<float> clip(124);
    for (size_t i=0;i<clip.size();++i) clip[i]=float(i);
    auto result=render(data,gaps,s,clip);
    assert(result.size()==data.size() && result[97]==1);
    for (auto gap:gaps)
        for (size_t i=0;i<gap.length*2;++i)
            assert(result[gap.start*2+i]==clip[i%clip.size()]);
    s.filter=0;
    assert(detect(data,49,145,s).size()==1);
    data[100*2]=.01f;
    s.minimum=2;
    assert(detect(data,49,145,s).empty());
    s.db=-30;
    assert(detect(data,49,145,s).size()==1);
}
