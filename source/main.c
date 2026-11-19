/* Braille Shell: a terminal on the braille display, as its own menu application. */
#define _GNU_SOURCE
#include "app.h"
#include "sdk.h"
#include "libvterm-license.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#ifndef BRAILLE_SHELL_LOG
#define BRAILLE_SHELL_LOG "/run/braille-shell.log"
#endif
#ifndef BRAILLE_SHELL_LOCK
#define BRAILLE_SHELL_LOCK "/run/braille-shell.lock"
#endif
#ifndef BRAILLE_SHELL_VERSIONS
#define BRAILLE_SHELL_VERSIONS "/etc/sw-versions"
#endif
/* Development Tools waits for this before moving focus to the shell. */
#ifndef BRAILLE_SHELL_READY
#define BRAILLE_SHELL_READY "/run/braille-shell.ready"
#endif
#define BRAILLE_SHELL_ACTIVITY 1004

static volatile sig_atomic_t stopping;
static BreadApp *app;
static BreadShell *terminal;
static int active,native_focused,entered,home_pending;
static void stop(int number){(void)number;stopping=1;}

/* The menu extension activity exists only on firmware the integration supports. */
static int word(const char **source,char *out,size_t capacity) {
    const char *p=*source;size_t count=0;
    while(*p==' ' || *p=='\t')p++;
    while(*p && *p!=' ' && *p!='\t' && *p!='\n' && *p!='\r'){if(count+1>=capacity)return -1;out[count++]=*p++;}
    out[count]=0;*source=p;return count?0:-1;
}
/* sscanf would bind a glibc symbol newer than the reader's 2.26. */
static int runtime_activity(const char *record) {
    char product[64],version[64];
    if(!record || word(&record,product,sizeof product) || word(&record,version,sizeof version))return -1;
    if(!strcmp(product,"NLS_eReader") && (!strcmp(version,"3.0.1_build3486") || !strcmp(version,"3.1.0_build4432")))
        return BRAILLE_SHELL_ACTIVITY;
    if(!strcmp(product,"Braille_Reader") && !strcmp(version,"2.6.0_build5120"))return BRAILLE_SHELL_ACTIVITY;
    return -1;
}
static int focus_state(void) {
    BrtState state;if(bread_app_state(app,&state))return 0;
    int visible=state.focused && state.root_current;
    if(state.focused!=native_focused){native_focused=state.focused;home_pending=0;}
    if(visible!=active){
        active=visible;
        if(visible){
            entered=bread_shell_enter(terminal);
            /* Never leave a blank screen that only the global Home key can leave. */
            if(!entered){fputs("Braille Shell initialization failed\n",stderr);home_pending=1;}
        }
        else bread_shell_focus(terminal,0);
    }
    return active;
}
static void input(const BrtInput *event) {
    if(event->kind==BRT_INPUT_STATE){(void)focus_state();return;}
    if(!focus_state() || !entered || home_pending)return;
    if(bread_shell_input(terminal,event))home_pending=1;
}
static void service(void) {
    /* A hidden shell keeps draining output so background commands never block. */
    if(bread_shell_poll(terminal)<0){entered=0;if(active)home_pending=1;}
    if(!focus_state())return;
    /* The next visible state re-enters the shell, even without an observed unfocus. */
    if(home_pending){home_pending=0;active=0;(void)bread_app_home(app);}
}
static void render(void) {
    if(!focus_state() || !entered || home_pending)return;
    BreadAppFrame row={.percent=-1};char text[161];size_t extent,occupied;
    if(!bread_shell_frame(terminal,&row,text,sizeof text))return;
    if(bread_app_present(app,&row,&extent,&occupied))bread_shell_committed(terminal);
}
static void dispatch_inputs(int ready,BrtInput *event) {
    for(unsigned i=0;ready>0 && i<64;i++){
        input(event);
        /* Restore the visible frame before accepting keys preserved by the SDK
         * across a native dialog or focus transition. */
        if(event->kind==BRT_INPUT_STATE || home_pending || i==63)break;
        ready=bread_app_poll(app,0,event);if(ready<0){stopping=1;break;}
    }
}
static int close_application(void) {
    for(int i=0;i<200;i++){
        if(!bread_app_close(app)){app=NULL;return 0;}
        BrtInput ignored;(void)bread_app_poll(app,10,&ignored);
    }
    fputs("Braille Shell close deferred\n",stderr);return 1;
}
static int read_activity(void) {
    char record[160];FILE *versions=fopen(BRAILLE_SHELL_VERSIONS,"r");if(!versions)return -1;
    int got=fgets(record,sizeof record,versions)!=NULL;fclose(versions);
    return got?runtime_activity(record):-1;
}
int main(int argc,char **argv) {
    if(argc==2 && !strcmp(argv[1],"--shell-self-test"))return bread_shell_self_test();
    if(argc==2 && !strcmp(argv[1],"--license")){fputs(libvterm_license,stdout);return 0;}
    if(argc==2 && !strcmp(argv[1],"--sdk-abi")){
        unsigned abi=bread_app_abi_version();printf("%u\n",abi);
        return abi==BREAD_APP_ABI_VERSION?0:3;
    }
    if(bread_app_abi_version()!=BREAD_APP_ABI_VERSION){fputs("Unsupported BreadApp ABI\n",stderr);return 3;}
    if(argc==2 && !strcmp(argv[1],"--probe"))return bread_app_probe()?0:3;
    if(argc>2 || (argc==2 && strcmp(argv[1],"--daemon")))return 2;
    int activity=read_activity();
    if(activity<0){fputs("Braille Shell: unsupported native runtime\n",stderr);return 3;}
    if(argc==2){
        pid_t child=fork();if(child<0)return 2;if(child)return 0;if(setsid()<0)return 2;
        int log=open(BRAILLE_SHELL_LOG,O_WRONLY|O_CREAT|O_APPEND,0600),null=open("/dev/null",O_RDWR);
        if(null>=0){dup2(null,0);dup2(null,1);if(null>2)close(null);}
        if(log>=0){dup2(log,2);if(log>2)close(log);}
    }
    int instance=open(BRAILLE_SHELL_LOCK,O_CREAT|O_RDWR|O_CLOEXEC,0600);
    if(instance<0 || flock(instance,LOCK_EX|LOCK_NB))return 1;
    signal(SIGINT,stop);signal(SIGTERM,stop);signal(SIGHUP,stop);
    int cells=bread_app_cells();if(cells!=20 && cells!=40)return 4;
    BreadAppOptions options={"braille shell","com.humanware.app.braille_shell",activity,(size_t)cells};
    app=bread_app_open(&options);if(!app){fprintf(stderr,"%s\n",bread_app_error());return 3;}
    terminal=bread_shell_new((size_t)cells);if(!terminal){(void)close_application();return 4;}
    int ready=open(BRAILLE_SHELL_READY,O_CREAT|O_WRONLY|O_TRUNC|O_CLOEXEC,0600);if(ready>=0)close(ready);
    while(!stopping){
        if(bread_app_surface(app,100,BRT_CAN_BACK|BRT_RAW_TERMINAL|BRT_EDITING)<0)break;
        BrtInput event;int ready=bread_app_poll(app,20,&event);if(ready<0 || stopping)break;
        dispatch_inputs(ready,&event);
        service();render();
    }
    unlink(BRAILLE_SHELL_READY);
    bread_shell_free(terminal);terminal=NULL;
    return close_application();
}
