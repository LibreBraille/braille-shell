/* Braille Shell application semantics against a stubbed SDK and a real PTY shell. */
#include "app.h"
#define main braille_shell_program
#include "../source/main.c"
#undef main
#include <assert.h>
static int homes,commit_ok=1,polls,close_deferred,queued_input;
static BrtInput queued_event;
static BrtState state={.focused=1,.root_current=1};
unsigned bread_app_abi_version(void) {return BREAD_APP_ABI_VERSION;}
int bread_app_probe(void) {return 1;}
int bread_app_cells(void) {return 20;}
BreadApp *bread_app_open(const BreadAppOptions *o) {(void)o;return (BreadApp*)1;}
int bread_app_surface(BreadApp *a,uint64_t id,unsigned flags) {(void)a;(void)id;(void)flags;return 0;}
int bread_app_poll(BreadApp *a,int ms,BrtInput *input) {
    (void)a;(void)ms;++polls;if(!queued_input)return 0;
    --queued_input;*input=queued_event;return 1;
}
int bread_app_state(BreadApp *a,BrtState *s) {(void)a;*s=state;return 0;}
int bread_app_present(BreadApp *a,const BreadAppFrame *f,size_t *extent,size_t *occupied) {
    (void)a;assert(state.focused && state.root_current && f->computer);
    *extent=*occupied=strlen(f->text);return commit_ok;
}
size_t bread_app_content_width(BreadApp *a,int busy,int percent) {(void)a;(void)busy;(void)percent;return 20;}
int bread_app_backtranslate(BreadApp *a,unsigned dots,uint32_t *text,size_t cap) {(void)a;(void)dots;(void)text;(void)cap;return -1;}
int bread_app_home(BreadApp *a) {(void)a;++homes;state.focused=0;return 1;}
int bread_app_focus(BreadApp *a,int id) {(void)a;(void)id;return -1;}
int bread_app_close(BreadApp *a) {(void)a;if(close_deferred){--close_deferred;return 1;}return 0;}
const char *bread_app_error(void) {return "fixture";}
static void key(enum BrtCommand command) {
    BrtInput event={.kind=BRT_INPUT_COMMAND,.command=command};input(&event);
}
static void type(const char *text) {
    for(const char *p=text;*p;p++){
        BrtInput event={.kind=BRT_INPUT_TEXT,.state=1,.source=1,.value=(unsigned char)*p};input(&event);
    }
}
static void run(int rounds) {for(int i=0;i<rounds;i++){service();render();usleep(10000);}}
int main(void) {
    assert(runtime_activity("NLS_eReader 3.1.0_build4432\n")==1004);
    assert(runtime_activity("NLS_eReader 3.0.1_build3486")==1004);
    assert(runtime_activity("Braille_Reader 2.6.0_build5120")==1004);
    assert(runtime_activity("NLS_eReader 9.9")==-1 && runtime_activity("")==-1);
    app=(BreadApp*)1;terminal=bread_shell_new(20);assert(terminal);
    /* A launch Enter cannot reach the PTY until a shell frame is committed.
     * PROMPT_COMMAND counts prompts so a leaked blank Enter is observable. */
    char prompts[]="/tmp/bread-prompts-XXXXXX",done[]="/tmp/bread-drain-XXXXXX";
    int prompt_fd=mkstemp(prompts),done_fd=mkstemp(done);assert(prompt_fd>=0 && done_fd>=0);
    close(prompt_fd);close(done_fd);unlink(done);
    char hook[160];snprintf(hook,sizeof hook,"printf p >> %s",prompts);assert(!setenv("PROMPT_COMMAND",hook,1));
    assert(focus_state() && entered);
    key(BRT_COMMAND_SELECT); /* launch key replay before the first shell frame */
    run(30);
    FILE *prompt_file=fopen(prompts,"r");assert(prompt_file);
    assert(fgetc(prompt_file)=='p' && fgetc(prompt_file)==EOF);fclose(prompt_file);
    char burst[256];snprintf(burst,sizeof burst,"printf '%%131072s' x; printf done > %s",done);
    type(burst);key(BRT_COMMAND_SELECT);state.focused=0;
    for(int i=0;i<100 && access(done,F_OK);i++){service();usleep(10000);}
    assert(!access(done,F_OK) && !focus_state()); /* hidden PTY must keep draining */
    unlink(done);unlink(prompts);unsetenv("PROMPT_COMMAND");
    /* Back leaves the shell for the previous activity; the session survives for the next visit. */
    state.focused=1;assert(focus_state() && entered);run(5);
    key(BRT_COMMAND_BACK);assert(home_pending);service();assert(homes==1 && !state.focused);
    state.focused=1;assert(focus_state() && entered && !home_pending);run(5);
    /* An exited shell leaves for the previous activity and starts fresh on the next visit. */
    type("exit");key(BRT_COMMAND_SELECT);
    for(int i=0;i<200 && homes==1;i++){service();usleep(10000);}
    assert(homes==2 && !entered);
    state.focused=1;assert(focus_state() && entered);run(5);
    /* Resume must commit a frame before draining valid post-dialog typing. */
    queued_event=(BrtInput){.kind=BRT_INPUT_TEXT,.value='x'};queued_input=1;
    BrtInput resumed={.kind=BRT_INPUT_STATE};int before_state=polls;
    dispatch_inputs(1,&resumed);assert(queued_input && polls==before_state);
    queued_input=64;BrtInput first=queued_event;int before_batch=polls;
    dispatch_inputs(1,&first);assert(queued_input==1 && polls==before_batch+63);
    queued_input=0;
    bread_shell_free(terminal);terminal=NULL;
    close_deferred=2;int before=polls;assert(!close_application() && app==NULL && polls==before+2);
    puts("Braille Shell application tests passed");
}
