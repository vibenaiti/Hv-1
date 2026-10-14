; ============================================================================
; smbios_hook_asm.asm — Naked entry stub for ExGetSystemFirmwareTable hook
; Preserves all non-volatile registers and forwards arguments to the C handler.
; ============================================================================
.code

EXTERN SmbiosHookHandler:PROC

SmbiosHookEntry PROC

    ; Establish frame pointer BEFORE touching the stack further.  On entry:
    ;   [rsp]      = return address to the original caller
    ;   [rsp + 8]  = 5th argument (ReturnLength pointer)
    push rbp
    mov rbp, rsp

    ; Save all non-volatile registers (x64 Windows ABI)
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15

    ; Allocate shadow space + slot for the 5th argument.
    sub rsp, 40h

    ; The 5th original argument is at [rbp + 10h].  Place it where the C
    ; handler expects its 5th argument after the upcoming CALL pushes a
    ; return address: [rsp + 20h] now == [rsp + 28h] inside the callee.
    mov rax, [rbp + 10h]
    mov [rsp + 20h], rax

    ; Forward the first four arguments already in registers.
    call SmbiosHookHandler

    add rsp, 40h

    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    pop rbp

    ret

SmbiosHookEntry ENDP

END
