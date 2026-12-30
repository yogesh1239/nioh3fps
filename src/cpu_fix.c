/* Four CPU waste fixes for Nioh3.exe 3.1.1.0, one ini switch each. They change
   game code directly and share nothing with the timing hooks. */
#include "common.h"
#include "cpu_fix.h"
#include "cpu_patches.h"
#ifndef POKE
#define POKE WriteProcessMemory   /* handles page protection */
#endif

static uint8_t *base;

/* The game's window loop polls without ever waiting. After an empty poll, wait
   up to 1 ms or for input before the next one. Only that call site is changed. */
typedef BOOL (WINAPI *peek_fn)(LPMSG,HWND,UINT,UINT,UINT);
static peek_fn real_peek;
static BOOL WINAPI peek(LPMSG m,HWND w,UINT lo,UINT hi,UINT rm)
{
    static int empty;
    if ((uint8_t *)__builtin_return_address(0)!=base+PEEK_RET) return real_peek(m,w,lo,hi,rm);
    if (empty) {
        DWORD e=GetLastError();
        MsgWaitForMultipleObjectsEx(0,NULL,1,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        SetLastError(e);
    }
    BOOL r=real_peek(m,w,lo,hi,rm);
    empty=!r;
    return r;
}

static int matches(int g,int new)
{
    for (size_t i=0;i<N_EDITS;i++)
        if (EDITS[i].group==g && memcmp(base+EDITS[i].rva,new ? EDITS[i].new : EDITS[i].old,EDITS[i].len)) return 0;
    return 1;
}

static int kept_out(uint64_t addr,int g)
{
    uint64_t r=addr-(uintptr_t)base;
    for (size_t i=0;i<sizeof KEEP_OUT/sizeof *KEEP_OUT;i++)
        if (KEEP_OUT[i].group==g && r>=KEEP_OUT[i].from && r<KEEP_OUT[i].to) return 1;
    return 0;
}

/* Is this stopped thread in the group's code, or will it return there? Anything
   on its stack that looks like such a return address counts, except a range's
   first byte: that is a pointer to the function, never a return into it. */
static int in_group(HANDLE t,int g)
{
    static CONTEXT c; MEMORY_BASIC_INFORMATION m;
    c.ContextFlags=CONTEXT_CONTROL;
    if (!GetThreadContext(t,&c) || kept_out(c.Rip,g)) return 1;
    uint64_t *p=(uint64_t *)(c.Rsp&~7ull); void *stack=NULL;
    /* Up to the end of the stack's own allocation, however many regions that is. */
    while (VirtualQuery(p,&m,sizeof m) && m.State==MEM_COMMIT && (!stack || m.AllocationBase==stack)) {
        if (m.Protect!=PAGE_READWRITE) return 1;
        stack=m.AllocationBase;
        for (uint64_t *end=(uint64_t *)((char *)m.BaseAddress+m.RegionSize);p<end;p++)
            if (kept_out(*p,g) && kept_out(*p-1,g)) return 1;
    }
    return !stack;
}

static int write_group(int g,int new)
{
    size_t i;
    for (i=0;i<N_EDITS;i++)
        if (EDITS[i].group==g && !POKE(GetCurrentProcess(),base+EDITS[i].rva,new ? EDITS[i].new : EDITS[i].old,EDITS[i].len,NULL)) break;
    if (i==N_EDITS) return FlushInstructionCache(GetCurrentProcess(),NULL,0),1;
    for (size_t k=0;k<=i;k++)
        if (EDITS[k].group==g) POKE(GetCurrentProcess(),base+EDITS[k].rva,new ? EDITS[k].old : EDITS[k].new,EDITS[k].len,NULL);
    FlushInstructionCache(GetCurrentProcess(),NULL,0);
    return 0;
}

typedef LONG (NTAPI *next_fn)(HANDLE,HANDLE,ACCESS_MASK,ULONG,ULONG,HANDLE *);
#define MAX_THREADS 4096

/* Swaps one group's bytes with every other thread stopped clear
   of them. Between stop and resume: system calls only, no heap and no locks. */
static int swap(int g,int new)
{
    static HANDLE th[MAX_THREADS]; static DWORD id[MAX_THREADS];
    next_fn next=(next_fn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll"),"NtGetNextThread");
    if (!next) return 0;
    for (int tries=0;tries<100;tries++) {
        int n=0,ok=1,found=1,done=0;
        /* Repeat until a full pass finds no thread that is still running. */
        while (ok && found) {
            HANDLE prev=NULL,h; LONG st; found=0;
            while (ok && (st=next(GetCurrentProcess(),prev,THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,0,0,&h))>=0) {
                if (prev) CloseHandle(prev);
                prev=h;
                DWORD t=GetThreadId(h); int k=0;
                if (!t) { ok=0; break; }
                while (k<n && id[k]!=t) k++;
                if (k<n || t==GetCurrentThreadId() || !WaitForSingleObject(h,0)) continue;
                HANDLE keep;
                if (n==MAX_THREADS || !DuplicateHandle(GetCurrentProcess(),h,GetCurrentProcess(),&keep,0,FALSE,DUPLICATE_SAME_ACCESS)) { ok=0; break; }
                if (SuspendThread(keep)==(DWORD)-1) { ok=!WaitForSingleObject(keep,0); CloseHandle(keep); continue; }
                th[n]=keep; id[n++]=t; found=1;
            }
            if (prev) CloseHandle(prev);
            if (ok && st!=(LONG)0x8000001A) ok=0;    /* anything but "no more threads" is a failed listing */
        }
        for (int i=0;i<n && ok;i++) ok=!in_group(th[i],g);
        if (ok && matches(g,!new)) done=write_group(g,new) ? 1 : -1;
        else if (ok) done=-1;
        for (int i=0;i<n;i++) { ResumeThread(th[i]); CloseHandle(th[i]); }
        if (done) return done>0;
        Sleep(1+tries%7);
    }
    return 0;
}

static int hook_window(void)
{
    void **slot=(void **)(base+PEEK_SLOT); DWORD p;
    void *real=(void *)GetProcAddress(GetModuleHandleW(L"user32"),"PeekMessageA");
    const uint8_t *call=base+PEEK_RET-6; int32_t to; memcpy(&to,call+2,4);
    if (!real || call[0]!=0xff || call[1]!=0x15 || PEEK_RET+to!=PEEK_SLOT || *slot!=real) return 0;
    if (!VirtualProtect(slot,8,PAGE_READWRITE,&p)) return 0;
    real_peek=(peek_fn)real;
    int ok=InterlockedCompareExchangePointer(slot,(void *)peek,real)==real;
    VirtualProtect(slot,8,p,&p);
    if (!ok) real_peek=NULL;
    return ok;
}

void cpu_fix_install(void)
{
    static const char *const names[G_COUNT]={"sprites","scenery","jobs","window"};
    base=(uint8_t *)g_base;
    IMAGE_NT_HEADERS *nt=(IMAGE_NT_HEADERS *)(base+((IMAGE_DOS_HEADER *)base)->e_lfanew);
    int version=nt->FileHeader.TimeDateStamp==EXE_TIMESTAMP;
    for (int g=0;g<G_COUNT;g++) {
        const char *state="DISABLED BY CONFIG";
        if (g_cfg.cpu[g]) {
            int ok=version && (g==G_WINDOW || matches(g,0));
            state=!version ? "PASSIVE (game version)" : !ok ? "PASSIVE (game code differs)" :
                (g==G_WINDOW ? hook_window() : swap(g,1)) ? "ACTIVE" : "PASSIVE (could not switch)";
        }
        log_printf("STATUS: CPU %s %s",names[g],state);
    }
}
