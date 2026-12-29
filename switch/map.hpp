#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nxsim {
using Key = std::uint16_t;
constexpr Key cross=0x4000, triangle=0x1000, circle=0x2000, square=0x8000;
constexpr std::array<Key,4> default_keys{cross,triangle,circle,square};
constexpr char names[]="ABXY";
struct Mapping {
    std::array<Key,4> keys=default_keys;
    void assign(unsigned slot, Key key) {
        auto pos=std::find(keys.begin(),keys.end(),key);
        if (pos!=keys.end()) std::swap(keys[slot],*pos);
    }
    char icon(Key k) const {
        auto pos=std::find(keys.begin(),keys.end(),k);
        return pos==keys.end() ? 0 : names[pos-keys.begin()];
    }
    Key translate(unsigned held) const {
        Key result=0;
        for(unsigned i=0;i<4;i++) if(held&(1u<<i)) result|=keys[i];
        return result;
    }
};
struct Context {
    Key yes=0,no=0;
    bool title=false;
    void label(Key key, std::string_view text) {
        std::string upper(text);
        for (auto &ch : upper) if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
        text=upper;
        while (!text.empty() && text.front()==' ') text.remove_prefix(1);
        while (!text.empty() && text.back()==' ') text.remove_suffix(1);
        if(text=="SI" || text=="S?" || text=="Sì" || text=="SÌ" || text=="YES" || text=="OK" ||
           text=="CONFERMA" || text=="SELEZIONA" || text=="ACCETTA" || text=="ACCEPT" || text=="SELECT" || text=="CONFIRM") yes=key;
        if(text=="NO" || text=="INDIETRO" || text=="ANNULLA" || text=="BACK" || text=="CANCEL" || text=="TORNA INDIETRO") no=key;
    }
    Mapping resolve() const {
        Mapping m;
        if(yes) m.assign(0,yes);
        if(no && no!=yes) m.assign(1,no);
        return m;
    }
};
// Ignore a held face button until release if the dialog changes its meaning.
struct Held {
    unsigned previous=0, blocked=0;
    Mapping before;
    bool was_title=false;
    Key read(unsigned down,const Mapping& map,bool title) {
        for(unsigned i=0;i<4;i++)
            if(map.keys[i]!=before.keys[i] || (!i && title!=was_title)) blocked|=previous&(1u<<i);
        blocked&=down;
        previous=down; before=map; was_title=title;
        unsigned active=down&~blocked;
        if(title && (active&1)) return Key(8|map.translate(active&~1u));
        return map.translate(active);
    }
};
struct Icon { Key key; float x,y,r,alpha; };
struct Screen { Context context; std::vector<Icon> icons; int scene=0; };
Screen screen();
void look(float horizontal, float vertical);
void init_input();
void poll();
void overlay(std::uint32_t *, unsigned, unsigned, unsigned);
}
