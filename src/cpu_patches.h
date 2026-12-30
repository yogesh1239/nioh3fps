/* Byte edits for Nioh3.exe 3.1.1.0. Every edit keeps its original length.
   Each group's comment says what it saves; nioh3cpu docs/DESIGN.md has the proofs. */
#pragma once
#include <stdint.h>
#define EXE_TIMESTAMP 0x6b2d0427u
enum { G_SPRITES, G_SCENERY, G_JOBS, G_WINDOW, G_COUNT };
typedef struct {
    uint8_t group, len;
    uint32_t rva;
    const char *old, *new;
} edit;
extern const char walk_new[];

static const edit EDITS[] = {
    /* 2D squares: store y and z=0 together, then drop the `and [z],0` that reads graphics memory. */
    {G_SPRITES,5,0x46f1f4,"\xf3\x0f\x11\x43\x04","\x66\x0f\xd6\x43\x04"},
    {G_SPRITES,5,0x46f23e,"\xf3\x0f\x11\x4b\x30","\x66\x0f\xd6\x4b\x30"},
    {G_SPRITES,5,0x46f289,"\xf3\x0f\x11\x4b\x5c","\x66\x0f\xd6\x4b\x5c"},
    {G_SPRITES,8,0x46f2db,"\xf3\x0f\x11\x8b\x88\0\0\0","\x66\x0f\xd6\x8b\x88\0\0\0"},
    {G_SPRITES,4,0x46f1eb,"\x83\x63\x08\0","\x0f\x1f\x40\0"},
    {G_SPRITES,4,0x46f235,"\x83\x63\x34\0","\x0f\x1f\x40\0"},
    {G_SPRITES,4,0x46f280,"\x83\x63\x60\0","\x0f\x1f\x40\0"},
    {G_SPRITES,7,0x46f2ca,"\x83\xa3\x8c\0\0\0\0","\x0f\x1f\x80\0\0\0\0"},
    /* Same thread: clear 96 stack bytes with six stores instead of twelve calls. */
    {G_SPRITES,32,0x46e7a6,
        "\x48\xff\xcf\x48\x8d\x05\x70\xa6\xbd\xff\x48\x3b\xf0\x0f\x85\xe5\x04\0\0\x44\x89\x7b\x0c\x48\x83\xc3\x08\x48\x85\xff\x75\xe0",
        "\x0f\x57\xc0\x0f\x11\x45\xc0\x0f\x11\x45\xd0\x0f\x11\x45\xe0\x0f\x11\x45\xf0\x0f\x11\x45\0\x0f\x11\x45\x10\x0f\x1f\x44\0\0"},
    /* Scenery: clear the cache slot on entry, then sum the heap list once per call. */
    {G_SCENERY,2,0xa0bcd,"\x32\xdb","\x33\xdb"},
    {G_SCENERY,7,0xa0be3,"\x88\x9c\x24\x18\x01\0\0","\x49\x89\x5b\x20\x0f\x1f\0"},
    {G_SCENERY,123,0xa0e51,
        "\x48\x8b\x96\xc8\x01\x00\x00\x41\x8b\xcd\x48\x8b\x82\xa8\x67\x00\x00\x38\x8a\xc0"
        "\x67\x00\x00\x74\x14\x48\x85\xc0\x74\x5d\x90\x03\x48\x14\x48\x8b\x40\x30\x48\x85"
        "\xc0\x75\xf4\xeb\x4e\x48\x85\xc0\x74\x0c\x03\x48\x14\x48\x8b\x40\x30\x48\x85\xc0"
        "\x75\xf4\x48\x8b\x82\xb0\x67\x00\x00\x48\x85\xc0\x74\x11\x0f\x1f\x44\x00\x00\x03"
        "\x48\x14\x48\x8b\x40\x30\x48\x85\xc0\x75\xf4\x48\x8b\x82\xb8\x67\x00\x00\x48\x85"
        "\xc0\x74\x14\x0f\x1f\x84\x00\x00\x00\x00\x00\x03\x48\x14\x48\x8b\x40\x30\x48\x85"
        "\xc0\x75\xf4",
        walk_new},
    /* Scenery: plain read of the page bitmap; the lock cmpxchg after it still decides. */
    {G_SCENERY,7,0xa0f7f,"\x33\xc0\xf0\x45\x0f\xb1\x29","\x41\x8b\x01\x0f\x1f\x40\0"},
    /* Job queues: plain read plus test in place of `lock cmpxchg [m],0`. */
    {G_JOBS,8,0x9c2fd,"\x33\xc0\xf0\x42\x0f\xb1\x1c\x19","\x42\x8b\x04\x19\x85\xc0\x66\x90"},
    {G_JOBS,8,0x9c2bc,"\x33\xc0\xf0\x42\x0f\xb1\x1c\x19","\x42\x8b\x04\x19\x85\xc0\x66\x90"},
    {G_JOBS,8,0x9ba37,"\x33\xc0\xf0\x42\x0f\xb1\x34\x01","\x42\x8b\x04\x01\x85\xc0\x66\x90"},
};
#define N_EDITS (sizeof EDITS/sizeof *EDITS)
/* Code no thread may be in, or return to, while a group is switched. Whole
   functions where an edit depends on an earlier one in the same call; for the
   job queues the edited instructions alone, as workers run jobs inside 0x9b990. */
static const struct { uint8_t group; uint32_t from, to; } KEEP_OUT[] = {
    {G_SPRITES,0x46f19c,0x46f324},{G_SPRITES,0x46e793,0x46e7c6},{G_SPRITES,0x46ec9e,0x46ecc3},
    {G_SCENERY,0xa0bb0,0xa1151},
    {G_JOBS,0x9c2bc,0x9c2c4},{G_JOBS,0x9c2fd,0x9c305},{G_JOBS,0x9ba37,0x9ba3f},
};
/* Window loop: PeekMessageA import slot, and the return address of the loop's own call. */
#define PEEK_SLOT 0x3bf59c8u
#define PEEK_RET  0x1c69c87u
