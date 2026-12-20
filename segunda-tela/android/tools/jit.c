#include <pthread.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdbool.h>

static _Thread_local int mode = 1;
static void set_mode(int enabled) {
    mode = enabled;
    pthread_jit_write_protect_np(enabled);
}
static void *load(const char *file,int flags) {
    void *r=dlopen(file,flags);
    if (!mode) set_mode(0);
    return r;
}
static void *sym(void *handle, const char *symbol) {
    void *r=dlsym(handle,symbol);
    if (!mode) set_mode(0);
    return r;
}
static int addr(const void *p, Dl_info *info) {
    int r=dladdr(p,info);
    if (!mode) set_mode(0);
    return r;
}
#define PAIR(a,b) {(const void*)a,(const void*)b}
__attribute__((used,section("__DATA,__interpose")))
static const struct {const void *a,*b;} pairs[] = {
    PAIR(set_mode,pthread_jit_write_protect_np), PAIR(load,dlopen), PAIR(sym,dlsym), PAIR(addr,dladdr)
};
