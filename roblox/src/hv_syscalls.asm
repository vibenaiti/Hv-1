; hv_syscalls.asm - stubs de syscall com SSN FIXO (imm32), lidos do stub real da ntdll DO DISCO.
; Gerado por C:/hv/gen_stubs.py - nao editar a mao (rode o script).
.code

HvNtAllocateVirtualMemory proc
    mov r10, rcx
    mov eax, 18h
    syscall
    ret
HvNtAllocateVirtualMemory endp

HvNtWriteVirtualMemory proc
    mov r10, rcx
    mov eax, 3Ah
    syscall
    ret
HvNtWriteVirtualMemory endp

HvNtProtectVirtualMemory proc
    mov r10, rcx
    mov eax, 50h
    syscall
    ret
HvNtProtectVirtualMemory endp

HvNtCreateThreadEx proc
    mov r10, rcx
    mov eax, C2h
    syscall
    ret
HvNtCreateThreadEx endp

HvNtCreateSection proc
    mov r10, rcx
    mov eax, 4Ah
    syscall
    ret
HvNtCreateSection endp

HvNtMapViewOfSection proc
    mov r10, rcx
    mov eax, 28h
    syscall
    ret
HvNtMapViewOfSection endp

HvNtUnmapViewOfSection proc
    mov r10, rcx
    mov eax, 2Ah
    syscall
    ret
HvNtUnmapViewOfSection endp

HvNtQueueApcThread proc
    mov r10, rcx
    mov eax, 45h
    syscall
    ret
HvNtQueueApcThread endp

HvNtSuspendThread proc
    mov r10, rcx
    mov eax, 1BEh
    syscall
    ret
HvNtSuspendThread endp

HvNtResumeThread proc
    mov r10, rcx
    mov eax, 52h
    syscall
    ret
HvNtResumeThread endp

HvNtGetContextThread proc
    mov r10, rcx
    mov eax, F3h
    syscall
    ret
HvNtGetContextThread endp

HvNtSetContextThread proc
    mov r10, rcx
    mov eax, 18Dh
    syscall
    ret
HvNtSetContextThread endp

HvNtClose proc
    mov r10, rcx
    mov eax, Fh
    syscall
    ret
HvNtClose endp

HvNtOpenProcess proc
    mov r10, rcx
    mov eax, 26h
    syscall
    ret
HvNtOpenProcess endp

HvNtOpenThread proc
    mov r10, rcx
    mov eax, 12Fh
    syscall
    ret
HvNtOpenThread endp

end
