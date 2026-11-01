#include "common.h"
#include "heartbeat.h"
#include "lockstep.h"
#include <winternl.h>
#include <string.h>
#include <stdio.h>
hb_rec g_hb_ring[HB_COUNT] __attribute__((aligned(64)));
volatile LONG64 g_hb_write, g_render_seq, g_render_qpc, g_render_conflict;
volatile LONG64 g_take_seq;
volatile uintptr_t g_expected_mailbox, g_previous_packet;
volatile uint32_t g_previous_frame;
volatile uintptr_t g_published_mailbox;
volatile LONG64 g_hb_relatches;
volatile LONG g_render_tid;
DWORD g_gate_tls=TLS_OUT_OF_INDEXES;
volatile LONG g_gate_tls_failed;
BOOL (WINAPI *g_tls_set_value)(DWORD,LPVOID)=TlsSetValue;
int g_heartbeat_source;
void *g_qpc_fn=(void *)QueryPerformanceCounter;
_Static_assert(offsetof(TEB,TlsSlots)==NATIVE_TLS_SLOTS,"native TLS slot offset");
_Static_assert(offsetof(TEB,TlsExpansionSlots)==NATIVE_TLS_EXPANSION,"native TLS expansion offset");
/* Keep reads allocation-free; Windows initialises expansion storage on the
   first write in each thread. Never use GCC's emutls allocator on game threads. */
static uintptr_t *native_tls_slot(void)
{
    if (g_gate_tls==TLS_OUT_OF_INDEXES) return NULL;
    TEB *teb; __asm__("movq %%gs:0x30,%0":"=r"(teb));
    if (g_gate_tls<NATIVE_TLS_INLINE) return (uintptr_t *)&teb->TlsSlots[g_gate_tls];
    uintptr_t *slots=teb->TlsExpansionSlots;
    return slots ? slots+(g_gate_tls-NATIVE_TLS_INLINE) : NULL;
}
int gate_tls_get(void)
{
    if (__atomic_load_n(&g_gate_tls_failed,__ATOMIC_ACQUIRE)) return 1;
    uintptr_t *slot=native_tls_slot();
    return slot ? (int)*slot : 0;
}
int gate_tls_set(int v)
{
    DWORD saved=GetLastError(),failure=ERROR_INVALID_PARAMETER;
    if (__atomic_load_n(&g_gate_tls_failed,__ATOMIC_ACQUIRE)) return 0;
    uintptr_t *slot=native_tls_slot();
    if (!slot && g_gate_tls!=TLS_OUT_OF_INDEXES) {
        if (g_tls_set_value(g_gate_tls,(void *)(uintptr_t)v)) {
            slot=native_tls_slot(); failure=ERROR_INVALID_DATA;
        } else failure=GetLastError();
    }
    if (slot) *slot=(uintptr_t)v;
    else if (!InterlockedExchange(&g_gate_tls_failed,1)) {
        InterlockedExchange(&g_l3_tick,0);
        log_printf("STATUS: PASSIVE (native TLS write failed; slot=%lu Windows error=%lu)",
                   (unsigned long)g_gate_tls,(unsigned long)failure);
    }
    SetLastError(saved);
    return slot!=NULL;
}
int heartbeat_build(uint8_t *a, uintptr_t site, const uint8_t *ui,
                    RUNTIME_FUNCTION **tbl, char *err, size_t n)
{
    size_t len; int32_t d; uintptr_t fn=(uintptr_t)heartbeat_leaf;
    /* Exactly one complete, non-RIP-relative instruction. Refuse another
       layout instead of copying partial instructions or changing stack bases. */
    if (memcmp((void *)site,"\x48\x8B\x4C\x24\x78",5)) {
        snprintf(err,n,"unsupported gameplay take instruction"); return -1;
    }
    if (stubs_transform_unwind(ui,a+0x100,&len,err,n)) return -1;
    /* Original instruction uses the original host rsp. The call gives the
       separately unwindable helper a normal return address. Conditional jumps
       avoid the unwinder's tail-jump epilogue heuristic without a scratch GPR. */
    memcpy(a,(void *)site,5);
    memcpy(a+5,"\xFF\x15",2); d=12; memcpy(a+7,&d,4); /* pointer at +23 */
    memcpy(a+11,"\x0F\x84",2); d=(int32_t)(site+5-(uintptr_t)(a+17)); memcpy(a+13,&d,4);
    memcpy(a+17,"\x0F\x85",2); d=(int32_t)(site+5-(uintptr_t)(a+23)); memcpy(a+19,&d,4);
    memcpy(a+23,&fn,8);
    *tbl=(void *)(a+0x200);
    (*tbl)[0]=(RUNTIME_FUNCTION){0,23,0x100};
    return 0;
}
