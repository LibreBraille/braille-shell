#ifndef BREAD_SHELL_SDK_H
#define BREAD_SHELL_SDK_H
#include "../../bread-app-runtime/source/app.h"
typedef struct BreadShell BreadShell;
BreadShell *bread_shell_new(size_t width);
int bread_shell_enter(BreadShell *);
void bread_shell_focus(BreadShell *,int focused);
int bread_shell_poll(BreadShell *);
/* 1 returns to the embedding menu; no adapter operation changes system focus. */
int bread_shell_input(BreadShell *,const BrtInput *);
int bread_shell_frame(BreadShell *,BreadAppFrame *,char *utf8,size_t capacity);
void bread_shell_committed(BreadShell *);
void bread_shell_free(BreadShell *);
int bread_shell_self_test(void);
#endif
