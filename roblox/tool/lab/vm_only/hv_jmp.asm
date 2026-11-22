; hv_jmp.asm - par setjmp/longjmp proprio (x64, sem unwind do CRT)
_TEXT SEGMENT
PUBLIC hv_setjmp
hv_setjmp PROC
    mov     rax, [rsp]
    mov     [rcx+0], rax
    mov     [rcx+8], rsp
    mov     [rcx+16], rbp
    mov     [rcx+24], rbx
    mov     [rcx+32], rsi
    mov     [rcx+40], rdi
    mov     [rcx+48], r12
    mov     [rcx+56], r13
    mov     [rcx+64], r14
    mov     [rcx+72], r15
    movups  [rcx+80], xmm6
    movups  [rcx+96], xmm7
    movups  [rcx+112], xmm8
    movups  [rcx+128], xmm9
    movups  [rcx+144], xmm10
    movups  [rcx+160], xmm11
    movups  [rcx+176], xmm12
    movups  [rcx+192], xmm13
    movups  [rcx+208], xmm14
    movups  [rcx+224], xmm15
    xor     eax, eax
    ret
hv_setjmp ENDP
PUBLIC hv_longjmp
hv_longjmp PROC
    movups  xmm6, [rcx+80]
    movups  xmm7, [rcx+96]
    movups  xmm8, [rcx+112]
    movups  xmm9, [rcx+128]
    movups  xmm10, [rcx+144]
    movups  xmm11, [rcx+160]
    movups  xmm12, [rcx+176]
    movups  xmm13, [rcx+192]
    movups  xmm14, [rcx+208]
    movups  xmm15, [rcx+224]
    mov     rsp, [rcx+8]
    mov     rbp, [rcx+16]
    mov     rbx, [rcx+24]
    mov     rsi, [rcx+32]
    mov     rdi, [rcx+40]
    mov     r12, [rcx+48]
    mov     r13, [rcx+56]
    mov     r14, [rcx+64]
    mov     r15, [rcx+72]
    mov     eax, edx
    test    eax, eax
    jnz     hj_done
    mov     eax, 1
hj_done:
    ret
hv_longjmp ENDP
_TEXT ENDS
END
