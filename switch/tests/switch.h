#pragma once
#include <cstdint>
// Solo nel test sul Mac. Nessuna dipendenza da hardware o dati del disco.
enum : unsigned {
    HidNpadButton_A=1, HidNpadButton_B=2, HidNpadButton_X=4, HidNpadButton_Y=8,
    HidNpadButton_StickL=16, HidNpadButton_StickR=32, HidNpadButton_L=64, HidNpadButton_R=128,
    HidNpadButton_ZL=256, HidNpadButton_ZR=512, HidNpadButton_Plus=1024, HidNpadButton_Minus=2048,
    HidNpadButton_Left=4096, HidNpadButton_Up=8192, HidNpadButton_Right=16384, HidNpadButton_Down=32768,
    HidNpadStyleSet_NpadStandard=0
};
struct PadState {};
struct Stick { int x,y; };
struct HidTouchScreenState { int count; struct { unsigned finger_id,x,y; } touches[16]; };
inline unsigned heldButtons=0;
inline Stick sticks[2]{};
inline HidTouchScreenState contacts{};
inline void padConfigureInput(int,int) {}
inline void padInitializeDefault(PadState*) {}
inline void padUpdate(PadState*) {}
inline void hidInitializeTouchScreen() {}
inline int hidGetTouchScreenStates(HidTouchScreenState *p,int) { *p=contacts; return 1; }
inline unsigned padGetButtons(PadState*) { return heldButtons; }
inline Stick padGetStickPos(PadState*,int i) { return sticks[i]; }
