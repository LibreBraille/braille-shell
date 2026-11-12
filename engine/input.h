#ifndef BRAILLE_SHELL_INPUT_H
#define BRAILLE_SHELL_INPUT_H
#include "session.h"
#include <stdint.h>
typedef enum { IA_NONE, IA_TEXT, IA_BRAILLE, IA_KEY, IA_REVIEW, IA_ROUTE, IA_HOME, IA_HELP } InputAction;
typedef struct { unsigned char modifiers[256], number[256]; } InputState;
typedef struct {
    InputAction action;
    uint32_t value;
    ShellKey key;
    ShellReview review;
    int modifiers, number;
} InputResult;
void input_reset(InputState *state);
void input_native(InputState *state, unsigned char type, unsigned char key_state,
    unsigned char auxiliary, uint32_t value, unsigned char source, InputResult *result);
#endif
