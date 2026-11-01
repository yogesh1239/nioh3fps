#pragma once
/* Windows x64 TEB layout; checked against the SDK in heartbeat.c. */
#define NATIVE_TLS_INLINE 64
#define NATIVE_TLS_SLOTS 0x1480
#define NATIVE_TLS_EXPANSION 0x1780
