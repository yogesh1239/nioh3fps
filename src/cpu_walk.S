/* Replaces 0xa0e51..0xa0ecc in the scenery streamer (rsi = streamer, ecx = result).
   The heap total is summed once per call and kept at [rsp+0x11c], the unused half
   of the r9 home slot, which the entry edit clears. Clobbers rax, rcx, rdx and
   flags, as the original does. Must stay within 123 bytes. */
.intel_syntax noprefix
.section .rdata,"dr"
.globl walk_new
walk_new:
    mov ecx, [rsp+0x11c]
    test ecx, ecx
    jnz 9f
    mov rdx, [rsi+0x1c8]
    mov rax, [rdx+0x67a8]
    jmp 2f
1:  add ecx, [rax+0x14]
    mov rax, [rax+0x30]
2:  test rax, rax
    jnz 1b
    cmp byte ptr [rdx+0x67c0], 0
    jne 8f
    mov rax, [rdx+0x67b0]
    jmp 4f
3:  add ecx, [rax+0x14]
    mov rax, [rax+0x30]
4:  test rax, rax
    jnz 3b
    mov rax, [rdx+0x67b8]
    jmp 6f
5:  add ecx, [rax+0x14]
    mov rax, [rax+0x30]
6:  test rax, rax
    jnz 5b
8:  mov [rsp+0x11c], ecx
    jmp 9f
    .fill (walk_new + 123 - .), 1, 0x90
9:
