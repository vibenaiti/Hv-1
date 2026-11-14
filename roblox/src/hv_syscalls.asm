; hv_syscalls.asm - stubs de syscall com SSN FIXO (imm32), lidos do stub real da ntdll DO DISCO.
; Gerado por C:/hv/gen_stubs.py - nao editar a mao (rode o script).
.code

HvNtAllocateVirtualMemory proc
    mov r10, rcx
    mov eax, 018h
    syscall
    ret
HvNtAllocateVirtualMemory endp

HvNtWriteVirtualMemory proc
    mov r10, rcx
    mov eax, 03Ah
    syscall
    ret
HvNtWriteVirtualMemory endp

HvNtProtectVirtualMemory proc
    mov r10, rcx
    mov eax, 050h
    syscall
    ret
HvNtProtectVirtualMemory endp

HvNtCreateThreadEx proc
    mov r10, rcx
    mov eax, 0C2h
    syscall
    ret
HvNtCreateThreadEx endp

HvNtCreateSection proc
    mov r10, rcx
    mov eax, 04Ah
    syscall
    ret
HvNtCreateSection endp

HvNtMapViewOfSection proc
    mov r10, rcx
    mov eax, 028h
    syscall
    ret
HvNtMapViewOfSection endp

HvNtUnmapViewOfSection proc
    mov r10, rcx
    mov eax, 02Ah
    syscall
    ret
HvNtUnmapViewOfSection endp

HvNtQueueApcThread proc
    mov r10, rcx
    mov eax, 045h
    syscall
    ret
HvNtQueueApcThread endp

HvNtSuspendThread proc
    mov r10, rcx
    mov eax, 01BEh
    syscall
    ret
HvNtSuspendThread endp

HvNtResumeThread proc
    mov r10, rcx
    mov eax, 052h
    syscall
    ret
HvNtResumeThread endp

HvNtGetContextThread proc
    mov r10, rcx
    mov eax, 0F3h
    syscall
    ret
HvNtGetContextThread endp

HvNtSetContextThread proc
    mov r10, rcx
    mov eax, 018Dh
    syscall
    ret
HvNtSetContextThread endp

HvNtClose proc
    mov r10, rcx
    mov eax, 0Fh
    syscall
    ret
HvNtClose endp

HvNtOpenProcess proc
    mov r10, rcx
    mov eax, 026h
    syscall
    ret
HvNtOpenProcess endp

HvNtOpenThread proc
    mov r10, rcx
    mov eax, 012Fh
    syscall
    ret
HvNtOpenThread endp

end
