#include "map.hpp"
#include "ps2/largo.hpp"
#include "ps2/system.hpp"
#include <switch.h>

#include <cmath>

namespace nxsim {
#ifdef NX_EMULATOR_TEST
std::uint64_t mini_buttons();
#endif
namespace {
PadState pad{};
Screen view;
Mapping mapping;
Held faces;
bool touch = false;
unsigned povConsumed = 0;
constexpr int build = 2, life = 1;
constexpr int leftStick = 16, rightStick = 17, eye = 18, wall = 19, gesture = 20;
struct Control { int id, x, y, radius; char glyph; };
constexpr Control construction[] = {
    {0,1218,553,39,'A'}, {1,1134,636,39,'B'}, {2,1134,470,39,'X'}, {3,1050,553,39,'Y'},
    {4,146,416,32,'^'}, {5,218,488,32,'>'}, {6,146,560,32,'v'}, {7,74,488,32,'<'},
    {8,55,80,34,'l'}, {9,1225,80,34,'r'}, {10,137,80,34,'L'}, {11,1143,80,34,'R'},
    {12,1225,168,34,'+'}, {13,55,168,34,'-'},
    {leftStick,338,586,86,'L'}, {rightStick,892,586,86,'R'}
};
constexpr Control common[] = {{12,1225,65,33,'+'}, {eye,55,66,33,'O'}, {wall,55,150,33,'W'}};
constexpr Key otherKeys[] = {0x10,0x20,0x40,0x80,0x100,0x200,0x400,0x800,8,1,2,4};
constexpr std::uint64_t buttons[] = {
    HidNpadButton_A,HidNpadButton_B,HidNpadButton_X,HidNpadButton_Y,
    HidNpadButton_Up,HidNpadButton_Right,HidNpadButton_Down,HidNpadButton_Left,
    HidNpadButton_ZL,HidNpadButton_ZR,HidNpadButton_L,HidNpadButton_R,
    HidNpadButton_Plus,HidNpadButton_Minus,HidNpadButton_StickL,HidNpadButton_StickR
};
struct Finger {
    int id, target;
    float x,y;
    bool seen;
};
std::array<Finger,16> fingers{};
int lastScene = -1;
Context lastContext{};
unsigned active = 0;
std::array<int,4> axes{};
// During a model load, the last menu can remain visible long after its
// drawing commands expire. Only reuse a badge over the same source glyph.
struct Stamp {
    Icon icon;
    int x, y;
    std::array<std::uint32_t, 13*13> source;
};
std::vector<Stamp> stamps;
float imageX(float x) {
    return ps2::g_options.widescreen ? x/1280.f : std::clamp((x-160)/960.f,0.f,1.f);
}
template<class F> void controls(F visit) {
    if (view.scene == build) {
        for (auto c : construction) visit(c);
    } else {
        for (auto c : common) if (c.id == 12 || view.scene == life) visit(c);
    }
}
int target(float x,float y) {
    int result = view.scene == build ? -1 : gesture;
    controls([&](Control c) {
        const float dx=x-c.x, dy=y-c.y;
        if (dx*dx+dy*dy <= c.radius*c.radius) result=c.id;
    });
    return result;
}
int axis(int v) {
    const int magnitude = std::clamp(std::abs(v)-4500,0,32767-4500);
    return (v<0 ? -1 : 1)*magnitude*128/(32767-4500);
}
void endGesture(Finger &f, bool cancel) {
    if (f.target==gesture) ps2::tocco_dito(f.id,cancel ? 3 : 2,imageX(f.x),f.y/720.f);
    f.target=-1;
}
void readTouch(const HidTouchScreenState &state, bool physical) {
    const auto &context=view.context;
    const bool changed = lastScene>=0 && lastScene!=view.scene;
    const bool dialog = lastContext.title!=context.title ||
        lastContext.yes!=context.yes || lastContext.no!=context.no;
    lastScene=view.scene;
    lastContext=context;
    for (auto &f : fingers) {
        f.seen=false;
        if (f.id>=0 && (changed || physical || (dialog && f.target==gesture))) {
            // A finger already on the glass must lift before acting on the next screen.
            endGesture(f,true);
        }
    }
    if (physical) touch=false;
    for (int i=0; i<state.count && i<16; ++i) {
        const auto &p=state.touches[i];
        const int id=int(p.finger_id);
        auto find=[&](int key) {
            return std::find_if(fingers.begin(),fingers.end(),[&](const Finger &f){return f.id==key;});
        };
        auto it=find(id);
        const bool start=it==fingers.end();
        if (start) {
            it=find(-1);
            if (it==fingers.end()) continue;
            *it={id,physical ? -1 : target(p.x,p.y),float(p.x),float(p.y),true};
            if (!physical) touch=true;
        }
        auto &f=*it;
        f.seen=true;
        const bool moved=f.x!=p.x || f.y!=p.y;
        f.x=p.x; f.y=p.y;
        if (f.target<0) continue;
        if (f.target==gesture) {
            if (start || moved) ps2::tocco_dito(id,start ? 0 : 1,imageX(f.x),f.y/720.f);
        } else if (f.target==eye || f.target==wall) {
            if (start) {
                if (f.target==eye) ps2::tocco_prima_persona();
                else ps2::tocco_muri();
            }
        } else if (f.target==leftStick || f.target==rightStick) {
            const int a=f.target==leftStick ? 2 : 0;
            const float dx=f.x-(a ? 338 : 892), dy=f.y-586;
            const float scale=128.f/std::max(80.f,std::hypot(dx,dy));
            axes[a]=int(dx*scale); axes[a+1]=int(dy*scale);
        } else if (view.scene==build) active|=1u<<f.target;
        else if (start) ps2::tocco_pulsante(8);
    }
    for (auto &f:fingers) if (f.id>=0 && !f.seen) {
        endGesture(f,false);
        f.id=-1;
    }
}
using Glyph=std::array<unsigned,7>;
Glyph glyph(char c) {
    switch(c) {
    case 'A': return {14,17,17,31,17,17,17};
    case 'B': return {30,17,17,30,17,17,30};
    case 'X': return {17,17,10,4,10,17,17};
    case 'Y': return {17,17,10,4,4,4,4};
    case 'L': return {16,16,16,16,16,16,31};
    case 'R': return {30,17,17,30,20,18,17};
    case 'Z': return {31,1,2,4,8,16,31};
    case '+': return {0,4,4,31,4,4,0};
    case '-': return {0,0,0,31,0,0,0};
    case '^': return {0,4,14,21,4,4,0};
    case 'v': return {0,4,4,21,14,4,0};
    case '<': return {0,4,8,31,8,4,0};
    case '>': return {0,4,2,31,2,4,0};
    case 'O': return {0,14,17,21,17,14,0};
    case 'W': return {31,21,31,17,31,21,31};
    default: return {};
    }
}
} // namespace

void init_input() {
    stamps.clear();
    padConfigureInput(1,HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();
    for (auto &f:fingers) f.id=-1;
    ps2::g_display_aspect=ps2::g_options.widescreen ? 16.f/9 : 4.f/3;
}
void poll() {
    view=screen();
    mapping=view.context.resolve();
    padUpdate(&pad);
    auto held=padGetButtons(&pad);
#ifdef NX_EMULATOR_TEST
    held |= mini_buttons();
#endif
    const auto l=padGetStickPos(&pad,0), r=padGetStickPos(&pad,1);
    axes={axis(r.x),axis(-r.y),axis(l.x),axis(-l.y)};
    active=0;
    for (unsigned i=0;i<16;++i) if (held&buttons[i]) active|=1u<<i;
    const bool physical=active || std::any_of(axes.begin(),axes.end(),[](int a){return a!=0;});
    HidTouchScreenState state{};
    if (hidGetTouchScreenStates(&state,1)>0) readTouch(state,physical);
    else if (physical) readTouch({},true);
    ps2::g_dito_voluto=touch;
    constexpr unsigned povMask=(1u<<8)|(1u<<15);
    // Rilasciare prima ZL non deve inviare un secondo clic della levetta al gioco.
    povConsumed &= active;
    if ((active&povMask)==povMask && (view.scene==life || ps2::g_prima_persona)) {
        if (!povConsumed) ps2::tocco_prima_persona();
        povConsumed=povMask;
    }
    active&=~povConsumed;
    if (ps2::g_prima_persona && view.scene==life) look(axes[0]/128.f,axes[1]/128.f);
    for (int i=0;i<4;i++) ps2::set_pad_axis(i,std::clamp(128+axes[i],0,255));
    Key keys=faces.read(active&15,mapping,view.context.title);
    for (unsigned i=4;i<16;++i) if (active&(1u<<i)) keys|=otherKeys[i-4];
    if (!touch || view.scene==build) ps2::set_pad_buttons(keys);
    for (int i:{8,9}) ps2::set_pad_pressure(i,(keys&(1u<<i)) ? 255 : 0);
}

void overlay(std::uint32_t *rgba,unsigned width,unsigned height,unsigned stride) {
    if (!rgba || !width || !height || stride<width) return;
    auto badge=[&](float x,float y,float radius,char letter,bool pressed,float alpha) {
        if (!std::isfinite(x+y+radius+alpha) || x<0 || y<0 || x>1280 || y>720) return;
        const int cx=int(x*width/1280), cy=int(y*height/720);
        const int r=std::max(1,int(radius*width/1280)), scale=std::max(1,r/5);
        const int ry=std::max(1,int(radius*height/720));
        const bool pair=letter=='l' || letter=='r';
        const auto rows=glyph(pair ? 'Z' : letter);
        const auto second=glyph(letter=='l' ? 'L' : 'R');
        const int unit=pair ? std::max(1,r/7) : scale;
        const unsigned a=unsigned(std::clamp(alpha,0.f,1.f)*256);
        for (int line=std::max(-ry,-cy); line<=std::min(ry,int(height)-1-cy); ++line) {
            const int j=int(std::lround(float(line)*r/ry));
            auto *p=rgba+(cy+line)*stride+cx;
            for (int i=std::max(-r,-cx); i<=std::min(r,int(width)-1-cx); ++i) {
                const int d=i*i+j*j;
                if (d>r*r) continue;
                const int u=i+(pair ? 11 : 5)*unit/2, v=j+7*unit/2;
                const auto mark=[&](int col, const Glyph &g) {
                    return col>=0 && v>=0 && col<5*unit && v<7*unit && (g[v/unit]&(16>>(col/unit)));
                };
                const bool ink=mark(u,rows) || (pair && mark(u-6*unit,second));
                const bool white=ink || d>(r-2)*(r-2);
                const unsigned color=(white!=pressed) ? 0xffffffffu : 0xff241e18u;
                const unsigned src=p[i];
                p[i]=0xff000000u | ((((src&0xff00ff)*(256-a)+(color&0xff00ff)*a)>>8)&0xff00ff)
                    | ((((src&0xff00)*(256-a)+(color&0xff00)*a)>>8)&0xff00);
            }
        }
    };
    auto readStamp=[&](Stamp &s) {
        for (int j=0;j<13;++j)
            std::copy_n(rgba+(s.y+j)*stride+s.x,13,s.source.begin()+13*j);
    };
    const bool show=!touch || view.scene==build;
    const bool remember=show && !touch && !view.context.title && mapping.keys==default_keys &&
                        width==640 && height==512 && view.scene==0;
    if (!remember || !view.icons.empty()) stamps.clear();
    if (remember) {
        if (view.icons.empty()) {
            std::erase_if(stamps,[&](const Stamp &old) {
                Stamp now=old;
                readStamp(now);
                // A translucent stamp over a moving model can differ by one
                // RGB555 step at its edge. Reject a changed shape immediately.
                int changed=0;
                for (unsigned i=0;i<now.source.size();++i) {
                    if (now.source[i]==old.source[i]) continue;
                    if (++changed>3) return true;
                    for (int shift:{0,8,16})
                        if (std::abs(int(now.source[i]>>shift&255)-int(old.source[i]>>shift&255))>8)
                            return true;
                }
                return false;
            });
        } else for (auto k:view.icons) {
            if (!std::isfinite(k.x+k.y) || k.x<0 || k.x>1 || k.y<.02f || k.y>.98f || k.alpha<.99f) continue;
            Stamp s{k,int(80+480*k.x)-6,int(512*k.y)-6,{}};
            readStamp(s);
            if (std::any_of(s.source.begin(),s.source.end(),[&](auto v){return v!=s.source.front();}))
                stamps.push_back(s);
        }
    }
    auto paint=[&](Icon k) { badge(160+960*k.x,720*k.y,k.r*720,mapping.icon(k.key),false,k.alpha); };
    if (show) for (auto k:view.icons) paint(k);
    if (view.icons.empty()) for (const auto &s:stamps) paint(s.icon);
    if (touch) controls([&](Control c) {
        const bool stick=c.id==leftStick || c.id==rightStick;
        badge(c.x,c.y,c.radius,c.glyph,(active&(1u<<c.id))!=0,stick ? .38f : .8f);
        if (stick) {
            const int a=c.id==leftStick ? 2 : 0;
            badge(c.x+axes[a]*.42f,c.y+axes[a+1]*.42f,28,0,false,.85f);
        }
    });
}
} // namespace nxsim
