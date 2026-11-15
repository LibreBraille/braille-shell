#define _GNU_SOURCE
#include "sdk.h"
#include "input.h"
#include "session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct BreadShell {
    ShellSession *session;InputState keyboard;size_t width;
    int committed,seen,cursor,reviewing,help,help_pan;
};
static const char *help[]={
    "Shell help: up/down; pan","Up/down: command history","Thumbs: review and pan",
    "Space+1/4: history up/down","Space+3/6: cursor left/right",
    "Space+2/5: review previous/next","Space+23/56: pan left/right",
    "Space+l or End: live cursor","Dot8: Enter; Dot7: Backspace","Space+45: Tab",
    "Space+c: control next character","Space+c then c: interrupt",
    "Space+36: alt next character","Space+s: shift next character",
    "Space+n then a-j: digits 1-0","Space+h or Home: development tools",
    "Space+e: Escape","Ctrl+[: terminal Escape","Space+q: shell help","Enter or Back: leave help"
};
BreadShell *bread_shell_new(size_t width) {
    if(width!=20 && width!=40)return NULL;
    BreadShell *s=calloc(1,sizeof *s);if(s){s->width=width;s->help=-1;}return s;
}
void bread_shell_focus(BreadShell *s,int focused) {
    (void)focused;if(!s)return;input_reset(&s->keyboard);s->committed=s->seen=0;
}
int bread_shell_enter(BreadShell *s) {
    if(!s)return 0;
    if(!s->session){
        const char *old=getenv("PATH");char *path=NULL;
        if(asprintf(&path,"/opt/bin:/opt/sbin:%s",old?old:"/usr/sbin:/usr/bin:/sbin:/bin")<0)return 0;
        int good=!setenv("PATH",path,1);free(path);if(!good)return 0;
        setenv("HISTFILE","/dev/null",1);setenv("PS1","\\w # ",1);
        s->session=shell_new(80,24,500);const char *directory="/mnt/user";
#ifdef BRAILLE_SHELL_PLATFORM_TEST
        directory="/tmp";
#endif
        if(!s->session || shell_start(s->session,"/bin/bash",directory)){
            shell_free(s->session);s->session=NULL;return 0;
        }
    }
    s->help=-1;s->help_pan=0;bread_shell_focus(s,1);return 1;
}
int bread_shell_poll(BreadShell *s) {
    if(!s || !s->session)return 0;
    int changed=shell_poll(s->session,0);if(changed>0)s->committed=0;
    if(changed<0||!shell_alive(s->session)){shell_free(s->session);s->session=NULL;s->committed=0;return -1;}
    return changed;
}
static void text(BreadShell *s,uint32_t c,int modifiers,int number) {
    if(number && c>='a' && c<='j')c=c=='j'?'0':'1'+c-'a';
    if(modifiers & SM_SHIFT){
        if(c>='a' && c<='z')c-='a'-'A';
        else {
            const char *plain="1234567890-=[]\\;',./`",*shifted="!@#$%^&*()_+{}|:\"<>?~";
            const char *p=c && c<128?strchr(plain,(int)c):NULL;if(p)c=(unsigned char)shifted[p-plain];
        }
        modifiers &= ~SM_SHIFT;
    }
    shell_text(s->session,c,modifiers);
}
static void command(BreadShell *s,ShellKey key,unsigned source,int modifiers) {
    modifiers |= s->keyboard.modifiers[source];
    s->keyboard.modifiers[source]=0;s->keyboard.number[source]=0;shell_key(s->session,key,modifiers);
}
int bread_shell_input(BreadShell *s,const BrtInput *event) {
    if(!s || !s->session || !event)return 0;
    if(event->kind==BRT_INPUT_COMMAND && event->command==BRT_COMMAND_BACK){
        if(s->help>=0){s->help=-1;s->help_pan=0;s->committed=0;return 0;}
        bread_shell_focus(s,0);return 1;
    }
    if(!s->seen)return 0;
    if(event->kind==BRT_INPUT_ROUTE){
        if(!s->committed || event->value>=s->width)return 0;
        s->committed=0;
        if(s->reviewing || s->cursor<0)shell_review(s->session,SR_LIVE,(int)s->width);
        else {
            int difference=(int)event->value-s->cursor;
            for(int i=0;i<abs(difference);i++)shell_key(s->session,difference<0?SK_LEFT:SK_RIGHT,0);
        }
        return 0;
    }
    InputResult result={0};
    if(event->kind==BRT_INPUT_TEXT)
        input_native(&s->keyboard,1,1,event->aux,event->value,event->source,&result);
    else if(event->kind==BRT_INPUT_RAW)
        /* BreadApp handles globals first. This shared decoder supplies terminal
         * cursor/history, modifier prefixes and local shell help only. */
        input_native(&s->keyboard,event->type,event->state,event->aux,event->value,event->source,&result);
    else if(event->kind==BRT_INPUT_COMMAND){
        switch(event->command){
        case BRT_COMMAND_SELECT:result.action=IA_KEY;result.key=SK_ENTER;break;
        case BRT_COMMAND_BACKSPACE:result.action=IA_KEY;result.key=SK_BACKSPACE;break;
        case BRT_COMMAND_DELETE:result.action=IA_KEY;result.key=SK_DELETE;break;
        case BRT_COMMAND_TAB:result.action=IA_KEY;result.key=SK_TAB;break;
        case BRT_COMMAND_PAN_LEFT:result.action=IA_REVIEW;result.review=SR_PAN_LEFT;break;
        case BRT_COMMAND_PAN_RIGHT:result.action=IA_REVIEW;result.review=SR_PAN_RIGHT;break;
        case BRT_COMMAND_PREVIOUS:case BRT_COMMAND_NEXT:case BRT_COMMAND_FIRST:case BRT_COMMAND_LAST:
            input_native(&s->keyboard,event->type,event->state,event->aux,event->value,event->source,&result);
            if(result.action!=IA_KEY && result.action!=IA_REVIEW){
                result.action=IA_REVIEW;result.review=event->command==BRT_COMMAND_PREVIOUS?SR_PREVIOUS:
                    event->command==BRT_COMMAND_NEXT?SR_NEXT:event->command==BRT_COMMAND_FIRST?SR_TOP:SR_BOTTOM;
            }
            break;
        default:return 0;
        }
    }
    if(result.action==IA_HOME){bread_shell_focus(s,0);return 1;}
    if(result.action==IA_HELP){s->help=s->help<0?0:-1;s->help_pan=0;s->committed=0;return 0;}
    if(s->help>=0){
        if(result.action==IA_KEY && (result.key==SK_ENTER || result.key==SK_BACKSPACE || result.key==SK_ESCAPE))s->help=-1;
        else if((result.action==IA_KEY && result.key==SK_UP) || (result.action==IA_REVIEW && result.review==SR_PREVIOUS)){
            if(s->help>0)--s->help;
            s->help_pan=0;
        }else if((result.action==IA_KEY && result.key==SK_DOWN) || (result.action==IA_REVIEW && result.review==SR_NEXT)){
            if(s->help+1<(int)(sizeof help/sizeof *help))++s->help;
            s->help_pan=0;
        }else if(result.action==IA_REVIEW && result.review==SR_PAN_LEFT)s->help_pan=s->help_pan>(int)s->width?s->help_pan-(int)s->width:0;
        else if(result.action==IA_REVIEW && result.review==SR_PAN_RIGHT && s->help_pan+(int)s->width<(int)strlen(help[s->help]))s->help_pan+=(int)s->width;
        s->committed=0;return 0;
    }
    if(result.action==IA_TEXT)text(s,result.value,result.modifiers,result.number);
    else if(result.action==IA_KEY)command(s,result.key,event->source,result.modifiers);
    else if(result.action==IA_REVIEW)shell_review(s->session,result.review,(int)s->width);
    else return 0;
    s->committed=0;return 0;
}
int bread_shell_frame(BreadShell *s,BreadAppFrame *frame,char *out,size_t cap) {
    if(!s || !s->session || !frame || !out || cap<s->width*4+1)return 0;
    uint32_t row[40];s->cursor=-1;s->reviewing=0;
    if(s->help<0)shell_view(s->session,row,(int)s->width,&s->cursor,&s->reviewing);
    else {
        const char *p=help[s->help]+s->help_pan;size_t length=strlen(p);
        for(size_t i=0;i<s->width;i++)row[i]=i<length?(unsigned char)p[i]:' ';
    }
    size_t count=0;
    for(size_t i=0;i<s->width;i++){
        uint32_t c=row[i];if(c<32 || c>0x10ffff || (c>=0xd800 && c<=0xdfff))c=' ';
        if(c<128)out[count++]=(char)c;
        else if(c<0x800){out[count++]=(char)(0xc0|(c>>6));out[count++]=(char)(0x80|(c&63));}
        else if(c<0x10000){out[count++]=(char)(0xe0|(c>>12));out[count++]=(char)(0x80|((c>>6)&63));out[count++]=(char)(0x80|(c&63));}
        else {out[count++]=(char)(0xf0|(c>>18));out[count++]=(char)(0x80|((c>>12)&63));out[count++]=(char)(0x80|((c>>6)&63));out[count++]=(char)(0x80|(c&63));}
    }
    out[count]=0;
    *frame=(BreadAppFrame){.text=out,.computer=1,.context=(unsigned long)(s->help<0?100:200+s->help),
        .percent=-1,.cursor=s->cursor<0?0:(size_t)s->cursor,.cursor_visible=s->help<0 && s->cursor>=0};
    return 1;
}
void bread_shell_committed(BreadShell *s){if(s)s->committed=s->seen=1;}
void bread_shell_free(BreadShell *s){if(s){shell_free(s->session);free(s);}}
int bread_shell_self_test(void) {
    setenv("HISTFILE","/dev/null",1);
    ShellSession *s=shell_new(80,24,200);if(!s || shell_start(s,"/bin/bash","/")){shell_free(s);return 1;}
    const char *cmd="printf '%s%s\\n' braille-shell- pty-ok\n";shell_write(s,cmd,strlen(cmd));int seen=0;
    for(int i=0;i<100 && !seen;i++){
        shell_poll(s,20);shell_review(s,SR_PREVIOUS,40);
        uint32_t row[40];int cursor,review;shell_view(s,row,40,&cursor,&review);
        char line[41];for(int j=0;j<40;j++)line[j]=row[j]<128?(char)row[j]:'?';line[40]=0;
        seen=strstr(line,"braille-shell-pty-ok")!=NULL;shell_review(s,SR_LIVE,40);
    }
    shell_free(s);if(seen)puts("PTY shell and terminal review passed");return !seen;
}
