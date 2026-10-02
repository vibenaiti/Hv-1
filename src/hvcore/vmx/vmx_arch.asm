; ============================================================================
; arch.asm — stubs de launch/exit/eject + helpers de segmento (ml64)
;
; Contratos (ver hvcore.h e skill windows-hypervisor-dev):
;  - Launch transparente: push dos 15 GPRs -> GUEST_RSP=rsp, GUEST_RIP=label
;    dos pops. O guest "nasce" desempilhando; retorno TRUE/FALSE é o único
;    testemunho da virtualização.
;  - Host RSP = stack dedicada por vCPU com PVCPU gravado no topo.
;  - Eject: VMCALL -> handler (root) faz VMXOFF -> salto manual p/ a
;    continuação gravada pelo stub (voláteis mortos, nonvolatiles na stack
;    do worker — o stub tratou o hypervisor como callee).
;  - Falha de VMRESUME é fatal (HvFatalResumeError lê 0x4400 e bugchecka).
; ============================================================================

EXTERN HvSetGuestEntryPoint : PROC
EXTERN HvDispatchExit       : PROC
EXTERN HvVmxOff             : PROC
EXTERN HvFatalResumeError   : PROC

HV_ACTION_EJECT EQU 2

.CODE

; ----------------------------------------------------------------------------
; BOOLEAN HvAsmLaunchGuest(VOID)
;   TRUE  = esta CPU agora é guest (não retorna ao modo nativo por este caminho)
;   FALSE = VMLAUNCH falhou (caller faz rollback)
; ----------------------------------------------------------------------------
HvAsmLaunchGuest PROC
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    ; entrada rsp ≡ 8 (mod 16); 15 pushes (120) => ≡ 0 (mod 16)
    sub rsp, 20h
    mov rcx, rsp
    add rcx, 20h                  ; rcx = rsp real do frame (após os pushes)
    lea rdx, HvGuestEntry
    call HvSetGuestEntryPoint     ; vmwrite GUEST_RSP/GUEST_RIP
    add rsp, 20h
    test al, al
    jz  HvLaunchFail
    vmlaunch
    ; Só chega aqui se VMLAUNCH falhar (VMfail/VMfailValid)
HvLaunchFail:
    add rsp, 15*8                 ; descarta o frame de GPRs
    xor eax, eax
    ret
HvGuestEntry:
    ; Nasceu como guest: desempilha os 15 GPRs e retorna TRUE ao worker
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    mov eax, 1
    ret
HvAsmLaunchGuest ENDP

; ----------------------------------------------------------------------------
; BOOLEAN HvAsmEject(PVCPU vcpu)   [rcx = vcpu]
;   Roda em guest (worker IPI). Grava continuação em vcpu->EjectRsp/EjectRip
;   (offsets 0 e 8) e executa VMCALL. O handler de eject (root) faz VMXOFF e
;   salta para HvEjectReturn com rsp=vcpu->EjectRsp.
; ----------------------------------------------------------------------------
HvAsmEject PROC
    push rbx
    push rbp
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    mov [rcx], rsp                ; vcpu->EjectRsp = rsp (topo dos salvos)
    lea rax, HvEjectReturn
    mov [rcx+8], rax              ; vcpu->EjectRip = continuação
    vmcall
    ; VMCALL nunca "retorna" por aqui: a ejeção aterrissa em HvEjectReturn.
    ; (VMCALL em CPU não-lançada = #UD — o caller garante Launched==TRUE)
HvEjectReturn:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    mov eax, 1
    ret
HvAsmEject ENDP

; ----------------------------------------------------------------------------
; HvAsmExitEntry — HOST_RIP de todo VM-exit.
;   Entra com rsp = topo da stack dedicada - 8; [rsp] = PVCPU.
;   Salva 15 GPRs (layout GUEST_REGS), chama o dispatcher C e:
;     HV_ACTION_RESUME -> restaura GPRs + VMRESUME (falha = fatal)
;     HV_ACTION_EJECT  -> VMXOFF + salto manual p/ vcpu->EjectRip
; ----------------------------------------------------------------------------
HvAsmExitEntry PROC
    ; entrada: rsp = topo da stack dedicada - 8; [rsp] = PVCPU; rsp ≡ 8 (mod 16)
    sub rsp, 136                  ; frame 128 + 8 => rsp ≡ 0 (mod 16) no call
    mov [rsp+060h], rdx           ; guest rdx ANTES de qualquer clobber
    mov [rsp+068h], rcx
    mov [rsp+070h], rax
    mov [rsp+000h], r15
    mov [rsp+008h], r14
    mov [rsp+010h], r13
    mov [rsp+018h], r12
    mov [rsp+020h], r11
    mov [rsp+028h], r10
    mov [rsp+030h], r9
    mov [rsp+038h], r8
    mov [rsp+040h], rdi
    mov [rsp+048h], rsi
    mov [rsp+050h], rbp
    mov [rsp+058h], rbx
    mov rcx, rsp                  ; arg1 = GUEST_REGS*
    mov rdx, [rsp+136]            ; arg2 = PVCPU (topo da host stack)
    mov rbx, rdx                  ; PVCPU em reg estável (rbx do guest está salvo)
    call HvDispatchExit
    cmp eax, HV_ACTION_EJECT
    je  HvExitEject
    ; ---- resume ----
    mov r15, [rsp+000h]
    mov r14, [rsp+008h]
    mov r13, [rsp+010h]
    mov r12, [rsp+018h]
    mov r11, [rsp+020h]
    mov r10, [rsp+028h]
    mov r9,  [rsp+030h]
    mov r8,  [rsp+038h]
    mov rdi, [rsp+040h]
    mov rsi, [rsp+048h]
    mov rbp, [rsp+050h]
    mov rbx, [rsp+058h]
    mov rdx, [rsp+060h]
    mov rcx, [rsp+068h]
    mov rax, [rsp+070h]
    add rsp, 136
    vmresume
    ; VMRESUME falhou: handlers já aplicaram estado parcial — sem rollback.
    sub rsp, 8                    ; realinhar p/ ABI (call exige rsp ≡ 0 mod 16)
    call HvFatalResumeError       ; não retorna
HvExitEject:
    ; rbx = PVCPU; frame do guest descartável (ABI callee do stub)
    call HvVmxOff
    mov rsp, [rbx]                ; vcpu->EjectRsp
    jmp qword ptr [rbx+8]         ; vcpu->EjectRip (HvEjectReturn)
HvAsmExitEntry ENDP

; ----------------------------------------------------------------------------
; Helpers de segmento p/ captura de estado (lar/lsl/str/sldt)
; ----------------------------------------------------------------------------
HvAsmLar PROC
    lar rax, rcx
    jz  HvLarDone
    mov rax, -1
HvLarDone:
    ret
HvAsmLar ENDP

HvAsmLsl PROC
    lsl rax, rcx
    jz  HvLslDone
    mov rax, -1
HvLslDone:
    ret
HvAsmLsl ENDP

HvAsmStr PROC
    xor eax, eax
    str ax
    ret
HvAsmStr ENDP

HvAsmSldt PROC
    xor eax, eax
    sldt ax
    ret
HvAsmSldt ENDP

HvAsmReadCs PROC
    xor eax, eax
    mov ax, cs
    ret
HvAsmReadCs ENDP

HvAsmReadSs PROC
    xor eax, eax
    mov ax, ss
    ret
HvAsmReadSs ENDP

HvAsmReadDs PROC
    xor eax, eax
    mov ax, ds
    ret
HvAsmReadDs ENDP

HvAsmReadEs PROC
    xor eax, eax
    mov ax, es
    ret
HvAsmReadEs ENDP

HvAsmReadFs PROC
    xor eax, eax
    mov ax, fs
    ret
HvAsmReadFs ENDP

HvAsmReadGs PROC
    xor eax, eax
    mov ax, gs
    ret
HvAsmReadGs ENDP

; BOOLEAN HvAsmInvept(UINT64 type, PINVEPT_DESCRIPTOR descriptor)
; TRUE em sucesso; FALSE em VMfailInvalid/VMfailValid.
HvAsmInvept PROC
    invept rcx, oword ptr [rdx]
    setnbe al
    ret
HvAsmInvept ENDP

END
