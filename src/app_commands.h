#pragma once

#include <windows.h>
#include <cstdint>

enum : UINT {
    C_NEW=1000, C_OPEN, C_OPEN_NEW, C_SAVE, C_SAVE_AS, C_SAVE_SEL, C_EXIT,
    C_UNDO, C_REDO, C_CUT, C_COPY, C_PASTE, C_PASTE_NEW, C_DELETE, C_SELECT_ALL,
    C_PLAY, C_PLAY_START, C_PLAY_SEL_START, C_STOP, C_SET_SEL_START, C_SET_SEL_END, C_HOME, C_END, C_REPEAT, C_ZOOM_IN, C_ZOOM_OUT, C_ZOOM_SEL, C_ZOOM_ALL, C_ZOOM_CONTEXT,
    C_NORMALIZE, C_REVERSE, C_FADE_IN, C_FADE_OUT, C_GAIN, C_MUTE_SELECTION, C_VST, C_BATCH_CONVERT, C_EDIT_METADATA,
    C_MENUBAR, C_TOOLBAR, C_STATUSBAR, C_PANEL_GENERAL, C_PANEL_EQ, C_PANEL_ECHO, C_PANEL_REVERB, C_PANEL_AUDIO_EFFECTS, C_PANEL_REORDER, C_ABOUT,
    C_PANEL_BOOST, C_PANEL_CLEAN, C_PANEL_ISOLATE, C_PAUSES
};

constexpr std::uint8_t ShortcutControl=1u<<0;
constexpr std::uint8_t ShortcutShift=1u<<1;
constexpr std::uint8_t ShortcutAlt=1u<<2;

struct AppShortcut {
    std::uint8_t modifiers;
    WORD key;
    WORD command;
};

inline constexpr AppShortcut kAppShortcuts[]={
    {ShortcutControl,'N',C_NEW},
    {ShortcutControl,'O',C_OPEN},
    {ShortcutControl,'S',C_SAVE},
    {ShortcutControl|ShortcutShift,'S',C_SAVE_AS},
    {ShortcutControl|ShortcutAlt,'S',C_SAVE_SEL},
    {ShortcutControl,'W',C_EXIT},
    {ShortcutControl,'Z',C_UNDO},
    {ShortcutControl,'Y',C_REDO},
    {ShortcutControl|ShortcutShift,'Z',C_REDO},
    {ShortcutControl,'X',C_CUT},
    {ShortcutControl,'C',C_COPY},
    {ShortcutControl,'V',C_PASTE},
    {ShortcutControl|ShortcutShift,'V',C_PASTE_NEW},
    {ShortcutControl,'A',C_SELECT_ALL},
    {ShortcutShift,'A',C_ZOOM_CONTEXT},
    {ShortcutControl,VK_OEM_PLUS,C_ZOOM_IN},
    {ShortcutControl,VK_ADD,C_ZOOM_IN},
    {ShortcutControl,VK_OEM_MINUS,C_ZOOM_OUT},
    {ShortcutControl,VK_SUBTRACT,C_ZOOM_OUT},
    {0,VK_F1,C_PLAY_START},
    {0,VK_F2,C_PLAY_SEL_START},
    {0,VK_F5,C_PLAY},
    {0,VK_HOME,C_HOME},
    {0,VK_END,C_END}
};

inline WORD AppShortcutCommand(WORD key,std::uint8_t modifiers){
    for(const auto& shortcut:kAppShortcuts)if(shortcut.key==key&&shortcut.modifiers==modifiers)return shortcut.command;
    return 0;
}
