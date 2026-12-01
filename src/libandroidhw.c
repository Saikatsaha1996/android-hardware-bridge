#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>

static const char *rootdir(void){const char*p=getenv("ANDROID_HW_BRIDGE");return p&&*p?p:"/tmp/android-hw-bridge";}
static int prefix(const char*p,const char*q){size_t n=strlen(q);return !strncmp(p,q,n)&&(p[n]=='\0'||p[n]=='/');}
static int virtual_path(const char*p){if(!p||p[0]!='/')return 0;
 const char*exact[]={"/proc/stat","/proc/meminfo","/proc/uptime","/proc/loadavg","/proc/vmstat","/proc/net/dev",NULL};
 for(int i=0;exact[i];i++)if(!strcmp(p,exact[i]))return 1;
 return prefix(p,"/sys/devices/system/cpu")||prefix(p,"/sys/class/kgsl")||prefix(p,"/sys/class/devfreq")||prefix(p,"/sys/class/thermal")||prefix(p,"/sys/class/power_supply");}
static void map_path(const char*in,char*out,size_t n){if(virtual_path(in))snprintf(out,n,"%s/tree%s",rootdir(),in);else snprintf(out,n,"%s",in);}
#define RESOLVE(name) do{if(!r_##name)r_##name=dlsym(RTLD_NEXT,#name);}while(0)
static int(*r_open)(const char*,int,...);static int(*r_open64)(const char*,int,...);static int(*r_openat)(int,const char*,int,...);static int(*r_openat64)(int,const char*,int,...);
static FILE*(*r_fopen)(const char*,const char*);static FILE*(*r_fopen64)(const char*,const char*);static DIR*(*r_opendir)(const char*);static DIR*(*r_fdopendir)(int);
static int(*r_access)(const char*,int);static int(*r_faccessat)(int,const char*,int,int);static int(*r_stat)(const char*,struct stat*);static int(*r_lstat)(const char*,struct stat*);static int(*r_fstatat)(int,const char*,struct stat*,int);static int(*r_statx)(int,const char*,int,unsigned int,struct statx*);
static ssize_t(*r_readlink)(const char*,char*,size_t);static ssize_t(*r_readlinkat)(int,const char*,char*,size_t);
static void resolve(void){RESOLVE(open);RESOLVE(open64);RESOLVE(openat);RESOLVE(openat64);RESOLVE(fopen);RESOLVE(fopen64);RESOLVE(opendir);RESOLVE(fdopendir);RESOLVE(access);RESOLVE(faccessat);RESOLVE(stat);RESOLVE(lstat);RESOLVE(fstatat);RESOLVE(statx);RESOLVE(readlink);RESOLVE(readlinkat);}
static void map_at(int d,const char*p,char*out,size_t n){if(p&&p[0]=='/')map_path(p,out,n);else if(p&&d==AT_FDCWD){char cwd[PATH_MAX];if(getcwd(cwd,sizeof(cwd))){char full[PATH_MAX];snprintf(full,sizeof(full),"%s/%s",cwd,p);map_path(full,out,n);if(!virtual_path(full))snprintf(out,n,"%s",p);}else snprintf(out,n,"%s",p);}else snprintf(out,n,"%s",p?p:"");}
int open(const char*p,int f,...){resolve();char m[PATH_MAX];map_path(p,m,sizeof(m));if(f&O_CREAT){va_list a;va_start(a,f);int mode=va_arg(a,int);va_end(a);return r_open(m,f,mode);}return r_open(m,f);}
int open64(const char*p,int f,...){resolve();char m[PATH_MAX];map_path(p,m,sizeof(m));if(f&O_CREAT){va_list a;va_start(a,f);int mode=va_arg(a,int);va_end(a);return r_open64(m,f,mode);}return r_open64(m,f);}
int openat(int d,const char*p,int f,...){resolve();char m[PATH_MAX];map_at(d,p,m,sizeof(m));if(f&O_CREAT){va_list a;va_start(a,f);int mode=va_arg(a,int);va_end(a);return r_openat(d,m,f,mode);}return r_openat(d,m,f);}
int openat64(int d,const char*p,int f,...){resolve();char m[PATH_MAX];map_at(d,p,m,sizeof(m));if(f&O_CREAT){va_list a;va_start(a,f);int mode=va_arg(a,int);va_end(a);return r_openat64(d,m,f,mode);}return r_openat64(d,m,f);}
FILE*fopen(const char*p,const char*m){resolve();char b[PATH_MAX];map_path(p,b,sizeof(b));return r_fopen(b,m);}FILE*fopen64(const char*p,const char*m){resolve();char b[PATH_MAX];map_path(p,b,sizeof(b));return r_fopen64(b,m);}
DIR*opendir(const char*p){
    resolve(); char b[PATH_MAX]; map_path(p,b,sizeof(b));
    /* Use our mapped open path explicitly. Some libc opendir implementations
       issue hidden/internal openat syscalls which bypass the openat interposer. */
    int fd = r_open(b, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return NULL;
    DIR *d = r_fdopendir(fd);
    if (!d) { int e = errno; close(fd); errno = e; }
    return d;
}
int access(const char*p,int m){resolve();char b[PATH_MAX];map_path(p,b,sizeof(b));return r_access(b,m);}int faccessat(int d,const char*p,int m,int f){resolve();char b[PATH_MAX];map_at(d,p,b,sizeof(b));return r_faccessat(d,b,m,f);}
int stat(const char*p,struct stat*s){resolve();char b[PATH_MAX];map_path(p,b,sizeof(b));return r_stat(b,s);}int lstat(const char*p,struct stat*s){resolve();char b[PATH_MAX];map_path(p,b,sizeof(b));return r_lstat(b,s);}
int fstatat(int d,const char*p,struct stat*s,int f){resolve();char b[PATH_MAX];map_at(d,p,b,sizeof(b));return r_fstatat(d,b,s,f);}int statx(int d,const char*p,int f,unsigned int mask,struct statx*s){resolve();char b[PATH_MAX];map_at(d,p,b,sizeof(b));return r_statx(d,b,f,mask,s);}
ssize_t readlink(const char*p,char*b,size_t n){resolve();char m[PATH_MAX];map_path(p,m,sizeof(m));return r_readlink(m,b,n);}ssize_t readlinkat(int d,const char*p,char*b,size_t n){resolve();char m[PATH_MAX];map_at(d,p,m,sizeof(m));return r_readlinkat(d,m,b,n);}
