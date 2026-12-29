#include <switch.h>
#include "../map.hpp"
#include "ps2/generated.hpp"
#include "ps2/largo.hpp"
#include "ps2/os.hpp"
#include "ps2/raster_timing.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <cstdio>

namespace ps2 {
Options g_options;
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { std::abort(); }
std::uint64_t timecode=20;
std::uint64_t frames_run() {return timecode;}
std::uint32_t slow_ld32(std::uint32_t) {std::abort();}
std::uint16_t slow_ld16(std::uint32_t) {std::abort();}
void st32_other(std::uint32_t,std::uint32_t) {std::abort();}
void st16_other(std::uint32_t,std::uint16_t) {std::abort();}
std::uint16_t pressed;
int axes[4]{},pressure[16]{};
void set_pad_buttons(std::uint16_t key,int) {pressed=key;}
void set_pad_axis(int index,std::uint8_t v,int) {axes[index]=v;}
void set_pad_pressure(int index,std::uint8_t v,int) {pressure[index]=v;}
void sims_banco() {}
void parole_col_dito() {}
void parole_col_controller() {}
namespace kernel {
int switches=0;
std::uint32_t guest_call(Cpu &,std::uint32_t address,const std::uint32_t *args,int n) {
    assert(address==0x102ef0 && n==4 && tocco_forza_visuale());
    const auto mode=args[0]+0x334;
    st32(mode,ld32(mode)==3 ? 0 : 3);
    ++switches;
    return 0;
}
}
}
using namespace nxsim;
using namespace ps2;
static void tick(unsigned buttons=0) {
    heldButtons=buttons;
    nxsim::poll();
    sims_fotogramma();
    ++timecode;
}
static float label(const char16_t *value,float x,float y) {
    Cpu c{};
    c.r[5].w[0]=0x100000;
    c.r[6].w[0]=1;
    c.r[10].w[0]=1;
    for (unsigned i=0;;i++) {
        st16(0x100000+2*i,value[i]);
        if (!value[i]) break;
    }
    mappa_testo(c);
    const float bounds[]={x,y,x+.10f,y+.06f};
    const auto offset=mappa_quadri(0,bounds,0x138C80);
    if (!g_tocco_attivo) assert(offset==0);
    return offset;
}
static void check_card() {
    char name[]="./tests/card.XXXXXX";
    const int fd=mkstemp(name);
    assert(fd>=0);
    close(fd);
    const std::string file=name, old=file+".nx-previous";
    assert(os::replace_file(file,"one",3));
    assert(os::replace_file(file,"two",3));
    std::filesystem::rename(file,old);
    assert(os::recover_switch_save(file));
    assert(!os::move_replacing(file+".tmp",file));
    auto *f=os::open(file,"rb");
    char bytes[4]{};
    assert(f && std::fread(bytes,1,3,f)==3 && std::string(bytes)=="two");
    std::fclose(f);
    assert(!std::filesystem::exists(old));
    std::filesystem::remove(file);
    assert(os::recover_switch_save(file));
}
int main() {
    RasterTiming timing;
    for (unsigned i = 0; i < 250; ++i) {
        if (timing.measuring()) timing.ticks += 100;
        timing.finish_interval(timing.measuring() ? 12 : 9);
    }
    assert(timing.samples == 15 && timing.ticks == 1500 && timing.sampled_core_ms == 180);
    timing.clear_report();
    assert(!timing.samples && !timing.ticks && !timing.sampled_core_ms && !timing.measuring());
    for (unsigned i = 250; i < 255; ++i) timing.finish_interval(8);
    assert(timing.measuring());
    check_card();
    for (auto yes:default_keys) for (auto no:default_keys) if (yes!=no) {
        Context c;
        c.label(yes," S? "); c.label(no,"No");
        auto m=c.resolve();
        assert(m.keys[0]==yes && m.keys[1]==no);
        for (unsigned i=0;i<4;i++) assert(m.icon(m.translate(1<<i))==names[i]);
        assert(m.translate(15)==0xf000);
    }
    g_options.widescreen=true;
    init_input();
    tick(1); assert(pressed==cross);
    tick(2); assert(pressed==triangle);
    tick(4); assert(pressed==circle);
    tick(8); assert(pressed==square);
    tick(); label(u"Premi START",.42f,.7f);
    tick(1); assert(pressed==8);
    timecode+=7;
    tick(1); assert(!pressed);
    tick(); tick(1); assert(pressed==cross);
    // Icona Cerchio riconosciuta dalla texture APT, Croce dal timbro del gioco.
    Cpu c{};
    c.r[4].w[0]=0x110000;
    st32(0x110004,1); st32(0x110008,0x120000); st32(0x110054,0x18); st32(0x11000c,255);
    auto put=[](unsigned a,float f){std::memcpy(g_ram+a,&f,4);};
    put(0x40ed80,1); put(0x40ed80+20,1); put(0x40f8f4,1);
    const float points[]={160,224,192,224,192,256};
    std::memcpy(g_ram+0x120000,points,sizeof points);
    assert(!mappa_forma(c));
    label(u"Sì",.31f,.50f);
    tasto_timbro(0,.61f,.5f,1,1,0x1C7674);
    label(u"NO",.67f,.5f);
    auto s=screen();
    assert(s.icons.size()==2 && s.context.yes==circle && s.context.no==cross);
    tick(1); assert(!pressed);
    tick(); tick(1); assert(pressed==circle);
    tick(2); assert(pressed==cross);
    constexpr int stride=660;
    std::vector<std::uint32_t> pixels(360*stride,0);
    overlay(pixels.data(),640,360,stride);
    assert(pixels[192*stride+212]!=0);
    for (int j=0;j<360;++j) for (int i=640;i<stride;++i) assert(!pixels[j*stride+i]);
    // Il primo tocco deve scegliere la risposta mostrata col pad, anche se
    // l'interfaccia si ridisegna fra l'appoggio e il rilascio del dito.
    auto dialog = [&]() {
        mappa_forma(c);
        const float yes=label(u"Sì",.31f,.50f);
        tasto_timbro(0,.61f,.5f,1,1,0x1C7674);
        const float no=label(u"NO",.67f,.5f);
        return std::pair{.36f+yes,.72f+no};
    };
    for (bool yes : {false,true}) {
        tick(HidNpadButton_Left);
        const auto padLabels=dialog();
        contacts={1,{{7,unsigned(160+960*(yes ? padLabels.first : padLabels.second)),385}}};
        tick();
        const auto touchLabels=dialog();
        contacts={}; tick();
        assert(pressed==(yes ? circle : cross));
        assert(touchLabels.first<.5f && touchLabels.second>.5f);
    }
    tick(HidNpadButton_Left);
    // Un dito già appoggiato prima dell'apertura non può rispondere.
    timecode+=8;
    contacts={1,{{8,506,385}}}; tick();
    dialog();
    contacts={}; tick(); assert(!pressed);
    tick(HidNpadButton_Left);
    // Un nuovo pannello invalida entrambe le vecchie risposte.
    dialog(); tick();
    tasto_timbro(0,.61f,.5f,1,1,0x1C7764);
    label(u"Annulla",.67f,.5f);
    assert(screen().context.no==triangle);
    contacts={1,{{9,822,385}}}; tick();
    contacts={}; tick(); assert(pressed==triangle);
    tick(HidNpadButton_Left);
    // Nuova icona senza etichetta, nello stesso posto del vecchio Annulla.
    tasto_timbro(0,.61f,.5f,1,1,0x1C76EC);
    assert(!screen().context.no);
    tick(); timecode+=8;
    // Anche con No a sinistra il tasto A conferma e il tasto B annulla.
    auto reversed = [&] {
        tasto_timbro(0,.25f,.5f,1,1,0x1C7764);
        label(u"No",.31f,.50f);
        tasto_timbro(0,.61f,.5f,1,1,0x1C7674);
        label(u"Sì",.67f,.50f);
    };
    reversed(); tick(1); assert(pressed==cross);
    reversed(); tick(2); assert(pressed==triangle);
    for (bool yes : {false,true}) {
        reversed();
        contacts={1,{{10,yes ? 822u : 506u,385}}}; tick();
        reversed();
        contacts={}; tick(); assert(pressed==(yes ? cross : triangle));
        tick(HidNpadButton_Left);
    }
    // Un comando fisico interrompe il tocco senza un secondo clic al rilascio.
    reversed();
    contacts={1,{{11,822,385}}}; tick();
    tick(2); assert(pressed==triangle);
    tick(); assert(!pressed);
    contacts={}; tick(); assert(!pressed);
    timecode+=8;
    for (unsigned i=0;i<3;i++) {
        const unsigned call=0x1C7674+i*0x78;
        tasto_timbro(0,.25f+i*.22f,.895f,.7f,.7f,call);
        tasto_timbro(0,.18f+i*.22f,.89f,.85f,.85f,call);
    }
    const auto keyboard=screen();
    assert(keyboard.icons.size()==3 && keyboard.icons.front().x<.21f);
    tick();
    // A long load can leave the same scanout behind without new stamps.
    // Changing the underlying glyph must also drop its cached badge.
    std::vector<std::uint32_t> still(640*512);
    for (unsigned i=0;i<still.size();++i) still[i]=0xff000000u+i;
    auto painted=still;
    overlay(painted.data(),640,512,640);
    assert(painted!=still);
    timecode+=40;
    tick();
    assert(screen().icons.empty());
    auto repeated=still;
    overlay(repeated.data(),640,512,640);
    assert(repeated==painted);
    auto blank=std::vector<std::uint32_t>(still.size(),0xff000000u);
    const auto clean=blank;
    overlay(blank.data(),640,512,640);
    assert(blank==clean);
    overlay(still.data(),640,512,640);
    assert(still!=painted);
    timecode+=8;
    tick(HidNpadButton_ZR|HidNpadButton_Left|HidNpadButton_Plus);
    assert(pressed==(0x200|0x80|8) && pressure[9]==255);
    sticks[0]={-32768,32767}; sticks[1]={32767,-32768};
    tick(); assert(axes[0]==255 && axes[1]==255 && !axes[2] && !axes[3] && !pressure[9]);
    sticks[0]=sticks[1]={0,0};
    contacts={1,{{3,1225,65}}};
    tick(); assert(g_tocco_attivo && pressed==8);
    contacts={}; tick(2); assert(!g_tocco_attivo && pressed==triangle);
    tick();
    st32(0x3f8acc,0x130000); st32(0x1301f0,9);
    contacts={3,{{3,1218,553},{4,418,586},{5,892,506}}};
    tick(); assert(!g_tocco_attivo && g_schermata==2 && pressed==cross && axes[2]==255 && axes[1]==0);
    contacts={}; tick(); assert(!pressed && axes[2]==128 && axes[1]==128);
    contacts={1,{{2,1134,636}}}; tick(); assert(pressed==triangle);
    st32(0x1301f0,5); tick(); assert(!pressed);
    contacts={}; tick(); tick(1); assert(pressed==cross);
    Cpu cam{};
    cam.r[4].w[0]=0x150000;
    cam.r[28].w[0]=0x168000;
    put(0x160040,3.f);
    tocco_cursore(c);
    assert(screen().scene==1);
    // Un dito in Vita non seleziona nulla quando si apre un menu.
    contacts={1,{{6,822,385}}}; tick();
    timecode+=8;
    tasto_timbro(0,.61f,.5f,1,1,0x1C7674);
    contacts={}; tick(); assert(!pressed);
    tocco_cursore(c);
    const unsigned pov=HidNpadButton_ZL|HidNpadButton_StickR;
    tick(pov); tocco_camera(cam);
    assert(!pressed && g_prima_persona && kernel::switches==1);
    tick(pov); tocco_camera(cam);
    assert(!pressed && kernel::switches==1);
    tick(HidNpadButton_StickR); assert(!pressed);
    tick(); tick(HidNpadButton_StickR); assert(pressed==4);
    tocco_cursore(c);
    contacts={1,{{5,55,66}}};
    tick(); tocco_camera(cam);
    assert(g_tocco_attivo && !g_prima_persona && kernel::switches==2);
    std::puts("OK mappa, titolo, dialogo PAL, cambio con tasto tenuto, icone, assi, pad, multitocco e visuale");
}
