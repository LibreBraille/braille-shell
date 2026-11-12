#ifndef BRAILLE_SHELL_PLATFORM_H
#define BRAILLE_SHELL_PLATFORM_H
#include <stdint.h>
typedef void (*PlatformKey)(unsigned char type, unsigned char state, unsigned char auxiliary,
    uint32_t value, unsigned char source);
typedef void (*PlatformFocus)(int active);
/* Borrow an application's existing bus/display without registering another
 * firmware activity. The host application keeps and closes both handles. */
typedef struct {
    int (*active)(void);
    unsigned long (*generation)(void);
    int (*pump)(int milliseconds);
    void (*home)(void);
} PlatformEmbedding;
int platform_embed(void *connection, int display_fd, const PlatformEmbedding *host);
int platform_trusted_message(void *message);
int platform_connect(void);
int platform_register(int activity, PlatformKey key, PlatformFocus focus);
int platform_pump(int milliseconds);
int platform_active(void);
unsigned long platform_generation(void);
int platform_cells(void);
int platform_translate(const uint32_t *text, int length, unsigned char *cells, int capacity);
int platform_backtranslate(unsigned dots, uint32_t *text, int capacity);
int platform_frame(const uint32_t *text, int width, int cursor, unsigned long generation);
void platform_home(void);
void platform_close(void);
#endif
