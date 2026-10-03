; AMD x64 hypercall bridge for the pre-PKI HIC transport.
; RCX = command, RDX = packet pointer.

option casemap:none

.code

HicAsmHypercall proc
    mov rax, rcx
    mov rcx, rdx
    vmmcall
    ret
HicAsmHypercall endp

end
