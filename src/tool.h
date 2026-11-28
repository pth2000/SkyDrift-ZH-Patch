#ifndef SKYDRIFT_TOOL_H
#define SKYDRIFT_TOOL_H

enum TranslationState {
    TRANSLATION_INSTALLED = 0,
    TRANSLATION_ORIGINAL = 10,
    TRANSLATION_UNKNOWN = 3
};

int translation_state(void);
int translation_command(const wchar_t *arguments);
BOOL translation_change(HWND owner, BOOL restore);
BOOL translation_game_present(void);
BOOL translation_game_running(void);

#endif
