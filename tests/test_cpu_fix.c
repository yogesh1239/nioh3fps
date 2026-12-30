/* test_cpu_fix.exe <unpacked 3.1.1.0 Nioh3.exe>: runs the game's own functions before and after
   the edits, outside the game, and compares every result. */
#include <windows.h>
static BOOL WINAPI poke(HANDLE,void *,const void *,SIZE_T,SIZE_T *);
#define POKE poke
#include "../src/cpu_fix.c"
#include <stdio.h>
uintptr_t g_base; config_t g_cfg;
static char logs[8][64]; static int nlogs;
void log_printf(const char *f,...) { va_list v; va_start(v,f); vsnprintf(logs[nlogs++%8],64,f,v); va_end(v); }
#define im base
static int poke_fail_at=-1;
static BOOL WINAPI poke(HANDLE p,void *to,const void *from,SIZE_T n,SIZE_T *w)
{
    if (poke_fail_at>=0 && poke_fail_at--==0) return FALSE;
    return WriteProcessMemory(p,to,from,n,w);
}
static int fails;
#define CHECK(c,...) do { if (!(c)) { fails++; printf("FAIL " __VA_ARGS__); puts(""); } } while (0)
static uint32_t rnd(void) { static uint32_t x=2463534242u; x^=x<<13; x^=x>>17; x^=x<<5; return x; }
static float rf(void) { return (float)(int)(rnd()%40000)/7.f-2000.f; }
static double now(void) { LARGE_INTEGER t,f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return (double)t.QuadPart/(double)f.QuadPart; }
static void apply(int g,int to_new)
{
    for (size_t i=0;i<N_EDITS;i++) if (EDITS[i].group==g) memcpy(im+EDITS[i].rva,to_new ? EDITS[i].new : EDITS[i].old,EDITS[i].len);
}
static void load(const char *p)
{
    FILE *f=fopen(p,"rb"); if (!f) exit(2);
    static uint8_t h[4096]; fread(h,1,sizeof h,f);
    IMAGE_NT_HEADERS *n=(void *)(h+((IMAGE_DOS_HEADER *)h)->e_lfanew);
    if (n->FileHeader.TimeDateStamp!=EXE_TIMESTAMP) exit(3);
    im=VirtualAlloc(NULL,n->OptionalHeader.SizeOfImage,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE);
    IMAGE_SECTION_HEADER *s=IMAGE_FIRST_SECTION(n);
    for (int i=0;i<n->FileHeader.NumberOfSections;i++) { fseek(f,s[i].PointerToRawData,SEEK_SET); fread(im+s[i].VirtualAddress,1,s[i].SizeOfRawData,f); }
    fclose(f); memcpy(im,h,sizeof h);
}
/* Startup path: each switch alone, changed bytes skipped, other versions untouched. */
static void install(void)
{
    g_base=(uintptr_t)im; IMAGE_NT_HEADERS *n=(void *)(im+((IMAGE_DOS_HEADER *)im)->e_lfanew);
    *(void **)(im+PEEK_SLOT)=(void *)GetProcAddress(LoadLibraryW(L"user32"),"PeekMessageA");
    void *native=*(void **)(im+PEEK_SLOT);
    for (int k=0;k<G_COUNT;k++) {
        for (int g=0;g<G_COUNT;g++) g_cfg.cpu[g]=g==k;
        nlogs=0; cpu_fix_install();
        CHECK(nlogs==4,"one line per fix");
        for (int g=0;g<G_WINDOW;g++) CHECK(matches(g,g==k),"switch %d changed group %d",k,g);
        CHECK((*(void **)(im+PEEK_SLOT)!=native)==(k==G_WINDOW),"window hook with switch %d",k);
        for (int g=0;g<G_COUNT;g++) CHECK(!!strstr(logs[g],g==k ? " ACTIVE" : "DISABLED"),"log %s",logs[g]);
        if (k<G_WINDOW) apply(k,0);
    }
    *(void **)(im+PEEK_SLOT)=native; real_peek=NULL;
    for (int g=0;g<G_COUNT;g++) g_cfg.cpu[g]=1;
    im[EDITS[0].rva]^=1; nlogs=0; cpu_fix_install(); im[EDITS[0].rva]^=1;
    CHECK(strstr(logs[0],"PASSIVE (game code differs)") && matches(G_SPRITES,0) && matches(G_SCENERY,1) && matches(G_JOBS,1),"changed bytes: %s",logs[0]);
    for (int g=0;g<G_WINDOW;g++) apply(g,0);
    *(void **)(im+PEEK_SLOT)=native; real_peek=NULL;
    n->FileHeader.TimeDateStamp++; nlogs=0; cpu_fix_install(); n->FileHeader.TimeDateStamp--;
    for (int g=0;g<G_COUNT;g++) CHECK(!!strstr(logs[g],"PASSIVE (game version)"),"version: %s",logs[g]);
    for (int g=0;g<G_WINDOW;g++) CHECK(matches(g,0),"other version changed");
    CHECK(*(void **)(im+PEEK_SLOT)==native,"other version hooked");
}
typedef void (*sprite_fn)(uint8_t *,float *,float *,uint64_t *,uint32_t *,uint8_t);

static void sprites(void)
{
    sprite_fn fn=(sprite_fn)(im+0x46f19c); static uint8_t a[0xb0],b[0xb0];
    for (int i=0;i<200000;i++) {
        float half[2]={rf(),rf()},pos[2]={rf(),rf()}; uint64_t uv[12]; uint32_t col[4];
        for (int k=0;k<12;k++) uv[k]=(uint64_t)rnd()<<32|rnd();
        for (int k=0;k<4;k++) col[k]=rnd();
        memset(a,0xcd,sizeof a); memset(b,0xcd,sizeof b);
        apply(G_SPRITES,0); fn(a,half,pos,uv,col,i&1);
        apply(G_SPRITES,1); fn(b,half,pos,uv,col,i&1);
        if (memcmp(a,b,sizeof a)) { CHECK(0,"sprite %d differs",i); return; }
    }
    enum { N=600, R=200 };
    uint8_t *wc=VirtualAlloc(NULL,N*0xb0,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE|PAGE_WRITECOMBINE);
    float half[2]={1,2},pos[2]={3,4}; uint64_t uv[12]={0}; uint32_t col[4]={0}; double t[2];
    for (int v=0;v<2;v++) {
        apply(G_SPRITES,v); double s=now();
        for (int r=0;r<R;r++) for (int i=0;i<N;i++) fn(wc+i*0xb0,half,pos,uv,col,0);
        t[v]=(now()-s)*1000/R;
    }
    printf("600 squares into write-combined memory: %.3f ms -> %.3f ms\n",t[0],t[1]);
}

/* Runs image code from `from` up to `to` as a frame would: rbp = frame,
   rsp = frame-0x210, r11 = rsp+0xf8, r13 = 0, rcx = rsi, rbx all ones. */
#define SLOT(fr) ((uint32_t *)((fr)-0x210+0x11c))
typedef struct { uint64_t rsi,rcx,r8,r9,rax,flags; } regs;
static void run(uint32_t from,uint32_t to,uint8_t *frame,regs *r)
{
    uint8_t keep=im[to]; im[to]=0xc3; void *entry=im+from; r->rax=(uint64_t)entry;
    __asm__ volatile(
        "push %%rbp; push %%r12; mov %%rsp,%%r12; push %%r14; mov %%rdi,%%r14;"
        "mov %%rdx,%%rbp; lea -0x200(%%rdx),%%rsp; lea -0x118(%%rdx),%%r11;"
        "mov (%%r14),%%rsi; mov 8(%%r14),%%rcx; mov 16(%%r14),%%r8; mov 24(%%r14),%%r9; mov 32(%%r14),%%rax;"
        "mov $-1,%%rbx; xor %%r13d,%%r13d; mov %%r12,-0x80(%%rdx); push %%r14; call *%%rax;"
        "pushfq; pop %%rdi; pop %%r14; mov %%rcx,8(%%r14); mov %%rax,32(%%r14); mov %%rdi,40(%%r14);"
        "mov 0x180(%%rsp),%%rsp; mov -8(%%rsp),%%r14; pop %%r12; pop %%rbp"
        : "+D"(r),"+d"(frame) : : "rax","rbx","rcx","rsi","r8","r9","r10","r11","r13","r15","xmm0","xmm1","memory","cc");
    im[to]=keep;
}

typedef struct { uint8_t pad[0x14]; uint32_t size; uint8_t pad2[0x18]; void *next; } node;
static uint32_t total(uint8_t *fr,void *str) { regs r={.rsi=(uint64_t)str}; run(0xa0e51,0xa0ecc,fr,&r); return (uint32_t)r.rcx; }
static void scenery(void)
{
    static uint8_t mgr[0x6800],str[0x600],stack[0x8000] __attribute__((aligned(16))); static node nd[60];
    *(void **)(str+0x1c8)=mgr;
    uint8_t *fr=stack+0x4000;
    for (int i=0;i<20000;i++) {
        int k=0; mgr[0x67c0]=(uint8_t)(rnd()%3);
        for (int l=0;l<3;l++) {
            void *head=NULL; int c=(int)(rnd()%20);
            for (;c--;k++) { nd[k].size=rnd()%5000; nd[k].next=head; head=&nd[k]; }
            *(void **)(mgr+0x67a8+8*l)=head;
        }
        uint32_t *slot=SLOT(fr);
        apply(G_SCENERY,0); uint32_t a=total(fr,str);
        apply(G_SCENERY,1); *slot=0; uint32_t b=total(fr,str);
        if (a!=b || *slot!=a) { CHECK(0,"scenery total %u, new %u, kept %u",a,b,*slot); return; }
        *slot=77; CHECK(total(fr,str)==77,"kept total not used"); *slot=0;
    }
    /* Entry edits must clear the slot and the flag byte whatever rbx held. */
    memset(stack,0xcd,sizeof stack);
    regs r={.rcx=(uint64_t)str}; run(0xa0bcd,0xa0bea,fr,&r);
    CHECK(*SLOT(fr)==0 && ((uint8_t *)SLOT(fr))[-4]==0,"entry leaves %08x",*SLOT(fr));
    CHECK(((uint8_t *)SLOT(fr))[4]==0xcd && ((uint8_t *)SLOT(fr))[-5]==0xcd,"entry writes outside its slot");
}

/* The plain reads must give the value the locked reads gave, and the same ZF where it is used. */
static void reads(void)
{
    static uint8_t stack[0x8000] __attribute__((aligned(16))); uint32_t mem[4];
    for (int i=0;i<2000;i++) {
        uint64_t rax[2],zf[2];
        for (int k=0;k<4;k++) mem[k]=rnd()%3 ? rnd() : 0;
        for (int v=0;v<2;v++) {
            apply(G_JOBS,v); regs r={.rcx=(uint64_t)mem,.r8=(uint64_t)(i%4)*4}; run(0x9ba37,0x9ba3f,stack+0x4000,&r);
            rax[v]=r.rax; zf[v]=r.flags>>6&1;
        }
        CHECK(rax[0]==mem[i%4] && rax[0]==rax[1] && zf[0]==zf[1],"queue read");
        for (int v=0;v<2;v++) {
            apply(G_SCENERY,v); regs r={.r9=(uint64_t)&mem[i%4]}; run(0xa0f7f,0xa0f86,stack+0x4000,&r); rax[v]=r.rax;
        }
        CHECK(rax[0]==mem[i%4] && rax[0]==rax[1],"page read");
    }
}

/* Switch groups while other threads run the edited functions without a break. */
static volatile LONG stop_,bad,calls;
static DWORD WINAPI hammer(void *arg)
{
    int me=(int)(INT_PTR)arg; sprite_fn fn=(sprite_fn)(im+0x46f19c);
    uint8_t out[0xb0]; float half[2]={1,2},pos[2]={(float)me,4}; uint64_t uv[12]={0}; uint32_t col[4]={1,2,3,4};
    while (!stop_) {
        memset(out,0xcd,sizeof out); fn(out,half,pos,uv,col,(uint8_t)(me&1));
        for (int v=0;v<4;v++) {
            float *q=(float *)(out+v*0x2c);
            if (q[0]!=(v&1 ? pos[0]+1 : pos[0]-1) || q[1]!=(v&2 ? 2.f : 6.f) || q[2]!=0) InterlockedIncrement(&bad);
        }
        InterlockedIncrement(&calls);
        for (int i=0;i<60;i++) YieldProcessor();    /* in the game one thread is in here about a fifth of the time */
    }
    return 0;
}
static HANDLE ready_;
static DWORD WINAPI parked(void *unused)
{
    (void)unused; volatile uint64_t fake[2]={(uint64_t)(im+0xa0ffd),0};
    SetEvent(ready_); while (!stop_) Sleep(1);
    return (DWORD)fake[1];
}
static void switching(void)
{
    for (int g=0;g<G_WINDOW;g++) apply(g,0);
    HANDLE t[6]; for (int i=0;i<6;i++) t[i]=CreateThread(NULL,0,hammer,(void *)(INT_PTR)i,0,NULL);
    double s=now(); int n=0,bad_swap=0;
    while (now()-s<4) { if (!swap(G_SPRITES,1) || !matches(G_SPRITES,1)) bad_swap++; if (!swap(G_SPRITES,0) || !matches(G_SPRITES,0)) bad_swap++; n+=2; }
    printf("%d switches under load, %ld squares checked, %ld wrong, %d failed switches\n",n,calls,bad,bad_swap);
    CHECK(!bad && n>20 && calls>1000,"switching under load");
    CHECK(!bad_swap,"switch refused under load");
    stop_=1; WaitForMultipleObjects(6,t,TRUE,5000); stop_=0;

    ready_=CreateEventW(NULL,0,0,NULL); HANDLE p=CreateThread(NULL,0,parked,NULL,0,NULL); WaitForSingleObject(ready_,2000);
    CHECK(!swap(G_SCENERY,1) && matches(G_SCENERY,0),"switched under a call that is still running");
    stop_=1; WaitForSingleObject(p,2000);
    CHECK(swap(G_SCENERY,1) && matches(G_SCENERY,1) && swap(G_SCENERY,0),"switch after the call ended");

    for (int g=0;g<G_WINDOW;g++) for (int k=0;k<9;k++) {
        int edits=0; for (size_t i=0;i<N_EDITS;i++) edits+=EDITS[i].group==g;
        if (k>=edits) continue;
        poke_fail_at=k; CHECK(!swap(g,1) && matches(g,0),"failed write %d in group %d left a mix",k,g); poke_fail_at=-1;
    }
    im[EDITS[0].rva]^=1; CHECK(!swap(G_SPRITES,1),"unknown bytes accepted"); im[EDITS[0].rva]^=1;
}

static void clear96(void)
{
    static uint8_t stack[0x8000] __attribute__((aligned(16))); uint8_t *fr=stack+0x4000;
    /* 0x46e793 sets the loop up and 0x46e7a3 zeroes r15, so start there. */
    for (int v=0;v<2;v++) {
        apply(G_SPRITES,v); memset(fr-0x60,0xcd,0xc0);
        regs r={0}; run(0x46e793,0x46e7c6,fr,&r);
        for (int o=-0x60;o<0x60;o++) CHECK(fr[o]==((o>=-0x40 && o<0x20) ? 0 : 0xcd),"clear v%d at %d = %02x",v,o,fr[o]);
    }
}

/* Synthetic worker: 128 lists of jobs with a bitmap, as 0x9c250 reads them. */
static void jobs(void)
{
    typedef void *(*pop_fn)(void *,int); pop_fn pop=(pop_fn)(im+0x9c250);
    static uint8_t w[0x460]; static uint8_t mem[0x10000] __attribute__((aligned(16))); static uint8_t copy[0x10000];
    uint64_t *heads=(uint64_t *)mem; uint32_t *bits=(uint32_t *)(mem+0x8000);
    *(void **)(w+0x418)=heads; *(void **)(w+0x448)=bits;
    for (int i=0;i<200000;i++) {
        memset(mem,0,0x9000);
        for (int c=(int)(rnd()%6);c--;) {
            int p=(int)(rnd()%128); uint8_t *job=mem+0x1000+(rnd()%64)*0x40;
            if (*(uint64_t *)(job+0x38)) continue;
            *(uint64_t *)(job+0x38)=1;
            *(uint64_t *)(job+0x28)=heads[p];
            heads[p]=(uint64_t)((job-(uint8_t *)&heads[p])>>2)|(uint64_t)rnd()<<32;
            bits[p/32]|=1u<<(p%32);
        }
        if (rnd()%4==0) bits[rnd()%4]|=1u<<(rnd()%32);    /* stale bit, empty list */
        int from=(int)(rnd()%128); memcpy(copy,mem,sizeof mem);
        void *r[2]; static uint8_t after[0x10000];
        for (int v=0;v<2;v++) {
            memcpy(mem,copy,sizeof mem); apply(G_JOBS,v); r[v]=pop(w,from);
            if (!v) memcpy(after,mem,sizeof mem);
        }
        if (r[0]!=r[1] || memcmp(after,mem,sizeof mem)) { CHECK(0,"job pop %d differs",i); return; }
    }
}

int main(int c,char **v)
{
    if (c!=2) return 2;
    load(v[1]);
    for (size_t i=0;i<N_EDITS;i++) CHECK(!memcmp(im+EDITS[i].rva,EDITS[i].old,EDITS[i].len),"original bytes at %x",EDITS[i].rva);
    CHECK(im[PEEK_RET-6]==0xff && im[PEEK_RET-5]==0x15 && PEEK_RET+*(int32_t *)(im+PEEK_RET-4)==PEEK_SLOT,"window loop call");
    if (fails) return 1;
    install(); sprites(); scenery(); clear96(); jobs(); reads(); switching();
    printf("TEST_CPU_FIX: %s\n",fails ? "FAIL" : "PASS");
    return fails!=0;
}
