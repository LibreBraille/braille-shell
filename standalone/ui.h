#ifndef BRAILLE_SHELL_UI_H
#define BRAILLE_SHELL_UI_H
#include <stdint.h>
int shell_ui_open(int cells);
void shell_ui_focus(int active);
void shell_ui_key(unsigned char type, unsigned char state, unsigned char auxiliary,
                  uint32_t value, unsigned char source);
int shell_ui_tick(void);
void shell_ui_close(void);
int shell_ui_self_test(void);
#endif
