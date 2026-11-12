#include "../../braille-shell/source/sdk.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static void frame(BreadShell *s,BreadAppFrame *f,char text[161]) {
    assert(bread_shell_frame(s,f,text,161));assert(f->computer && f->percent==-1);
    bread_shell_committed(s);
}
int main(int argc,char **argv) {
    assert(argc==2);size_t width=(size_t)atoi(argv[1]);
    BreadShell *s=bread_shell_new(width);assert(s && bread_shell_enter(s));
    char text[161];BreadAppFrame f;
    for(int i=0;i<20;i++){bread_shell_poll(s);frame(s,&f,text);usleep(10000);}
    assert(f.cursor_visible && f.cursor<width);
    const char *command="printf '%s%s\\n' shared-sdk- pty-ok # long command to pan past forty";
    /* One event batch must retain every character and the final Enter. */
    for(const char *p=command;*p;p++){
        BrtInput key={.kind=BRT_INPUT_TEXT,.state=1,.source=1,.value=(unsigned char)*p};
        assert(!bread_shell_input(s,&key));
    }
    BrtInput enter={.kind=BRT_INPUT_COMMAND,.command=BRT_COMMAND_SELECT,.source=1};
    assert(!bread_shell_input(s,&enter));
    for(int i=0;i<25;i++){bread_shell_poll(s);usleep(10000);}
    frame(s,&f,text);
    assert(strstr(text,"/tmp # ") && f.cursor_visible);
    int seen=0;
    BrtInput previous={.kind=BRT_INPUT_COMMAND,.command=BRT_COMMAND_PREVIOUS,
        .type=2,.state=255,.value=1u<<21,.source=1};
    for(int i=0;i<12;i++){
        frame(s,&f,text);bread_shell_input(s,&previous);frame(s,&f,text);
        if(strstr(text,"shared-sdk-pty-ok")){seen=1;break;}
    }
    assert(seen);
    BrtInput route={.kind=BRT_INPUT_ROUTE,.value=(uint32_t)width};
    assert(!bread_shell_input(s,&route));
    BrtInput back={.kind=BRT_INPUT_COMMAND,.command=BRT_COMMAND_BACK};
    assert(bread_shell_input(s,&back)==1);
    assert(bread_shell_enter(s)); // A retained session can reopen without a new activity.
    frame(s,&f,text);
    BrtInput help={.kind=BRT_INPUT_RAW,.type=2,.state=1,.value=0xf81f,.source=1};
    assert(!bread_shell_input(s,&help));
    int home_help=0,escape_help=0;
    BrtInput next={.kind=BRT_INPUT_COMMAND,.command=BRT_COMMAND_NEXT};
    for(int i=0;i<32;i++){
        frame(s,&f,text);
        home_help|=!strncmp(text,"Space+h or Home:",15);
        escape_help|=!strncmp(text,"Space+e: Escape",15);
        unsigned long context=f.context;
        assert(!bread_shell_input(s,&next));frame(s,&f,text);
        if(f.context==context)break;
    }
    assert(home_help && escape_help);
    BrtInput escape={.kind=BRT_INPUT_RAW,.type=2,.state=1,.value=0xf811,.source=1};
    assert(!bread_shell_input(s,&escape));frame(s,&f,text);
    assert(f.context==100);
    BrtInput home={.kind=BRT_INPUT_RAW,.type=2,.state=1,.value=0xf813,.source=1};
    assert(bread_shell_input(s,&home)==1);
    bread_shell_free(s);
    puts("Shared SDK terminal PTY, cursor, batch input, review and Back tests passed");
}
