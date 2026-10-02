# ============================================================================
# CMakeLists.txt — Sprint 22: HvCore driver build configuration
# ============================================================================
cmake_minimum_required(VERSION 3.20)
project(HvCore LANGUAGES C ASM)

# Windows Kernel Mode Driver settings
if(WIN32)
    set(CMAKE_SYSTEM_NAME Windows)
    set(CMAKE_SYSTEM_VERSION 10.0)
    
    # WDK paths (adjust for your environment)
    set(WDK_ROOT "$ENV{WDK_ROOT}" "C:/Program Files (x86)/Windows Kits/10")
    set(SDK_ROOT "$ENV{SDK_ROOT}" "C:/Program Files (x86)/Windows Kits/10")
    
    # Compiler flags for kernel driver
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /kernel /W4 /WX /sdl /GS /guard:cf /Zc:strictStrings")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /D_KERNEL_MODE /DNTDDI_VERSION=0x0A00000A /DWINVER=0x0A00")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /D_WIN32_WINNT=0x0A00 /DNT_PROCESSOR_GROUPS /DNTDDI_WIN10_RS5")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /I\"${WDK_ROOT}/Include/km/crt\" /I\"${WDK_ROOT}/Include/km/api\"")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /I\"${SDK_ROOT}/Include/10.0.19041.0/km\" /I\"${SDK_ROOT}/Include/10.0.19041.0/shared\"")
    
    # Spectre mitigations
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /Qspectre /Qspectre-load")
    
    # Linker flags
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /SUBSYSTEM:NATIVE /DRIVER /ENTRY:DriverEntry")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /INTEGRITYCHECK /NXCOMPAT /DYNAMICBASE")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /SAFESEH:NO /LARGEADDRESSAWARE:NO")
    
    # Libraries
    set(KERNEL_LIBS
        "${WDK_ROOT}/Lib/10.0.19041.0/km/x64/ntoskrnl.lib"
        "${WDK_ROOT}/Lib/10.0.19041.0/km/x64/hal.lib"
        "${WDK_ROOT}/Lib/10.0.19041.0/km/x64/wdm.lib"
    )
endif()

# Architecture
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_definitions(-D_AMD64_ -DWIN64)
else()
    message(FATAL_ERROR "Only x64 supported")
endif()

# Include directories
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${CMAKE_CURRENT_SOURCE_DIR}/vmx
    ${CMAKE_CURRENT_SOURCE_DIR}/svm
)

// ============================================================================
// Sprint 22 Module Sources
// ============================================================================
set(SPRINT22_SOURCES
    # Code Synthesis Engine (Polymorphic Engine 2.0)
    hv_synthesis.c

    # TPM Attestation Emulation
    tpm_attestation.c

    # SEV-SNP / AMD-V Hardening
    sev_snp.c

    # DMA Covert Channel
    dma_channel.c

    # Dynamic Function Re-mapping
    hv_remap.c

    # Performance Profiling & Stress Testing
    hv_profiling.c

    // Policy Engine (Sprint 23)
        hv_policy_engine.c

        # Instinct Engine (Sprint 26)
        hv_instinct.c

    # Sprint 22 Integration
    sprint22.c
)

# ============================================================================
// Existing Core Sources (from previous sprints)
// ============================================================================
set(CORE_SOURCES
    # VMX
    vmx/vmcs.c
    vmx/vmexit.c
    vmx/ept.c
    vmx/ept_shadow.c
    vmx/hv_interceptor.c
    vmx/hv_hypercall.c
    vmx/nested_vmx.c
    vmx/timing_comp.c
    vmx/hv_stress_test.c
    vmx/hv_resilience.c
    vmx/security_emulation.c
    vmx/hw_discovery.c
    vmx/hv_chaos_engine.c
    vmx/hv_peripheral_spoof.c
    vmx/shadow_branch.c
    vmx/vmm_transparency.c
    vmx/hw_self_diagnostic.c
    vmx/tpm_mask.c
    vmx/sprint3/hv_sprint3_stress.c
    vmx/sprint4/hv_spoofing_engine.c
    vmx/sprint5/hv_anti_detection.c
    
    # SVM
    svm/svm.c
    svm/npt.c
    svm/shadow.c
    svm/svm_phaseC.c
    svm/probe.c
    
    # Core HV
    driver.c
    lifecycle.c
    hal.c
    hardware_identity.c
    smbios.c
    hv_relocation.c
    hv_polymorphic.c
    hic_mutation_engine.c
    hv_obfuscation.c
    hv_hotpatch.c
    hv_telemetry.c
    hv_mission.c
    hv_sidechannel.c
    stealth_comm.c
    hic_comm.c
    hic_mem_guard.c
    hic_policy_dsl.c
    hic_profile_db.c
    hv_integrity_monitor.c
    hv_self_healing.c
    hv_etw_evasion.c
    ghost_mode_engine.c
    combat_adversary_engine.c
    hv_ai_combat.c
    hv_uefi.c
    hv_combat.c
    hv_gatekeeper.c
    hv_validation.c
    hv_timing_switch.c
    hv_spoofing_payloads.c
    hv_forensics.c
    
    # Disk/Network spoofing
    diskspoof/diskspoof.c
    netspoof/netspoof.c
    netspooflf/netspooflf.c
    macspoof/macspoof.c
)

# All sources
set(ALL_SOURCES ${CORE_SOURCES} ${SPRINT22_SOURCES})

# ============================================================================
// Build Targets
// ============================================================================

# Static library for linking into other projects
add_library(HvCoreStatic STATIC ${ALL_SOURCES})
target_include_directories(HvCoreStatic PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_definitions(HvCoreStatic PRIVATE _KERNEL_MODE=1)

# Driver executable (for testing/signing)
add_executable(HvCoreDriver ${ALL_SOURCES})
target_include_directories(HvCoreDriver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/inc)
target_compile_definitions(HvCoreDriver PRIVATE _KERNEL_MODE=1 DRIVER_ENTRY=DriverEntry)
target_link_libraries(HvCoreDriver PRIVATE ${KERNEL_LIBS})

# Set output names
set_target_properties(HvCoreStatic PROPERTIES OUTPUT_NAME "hvcore")
set_target_properties(HvCoreDriver PROPERTIES OUTPUT_NAME "hvcore.sys")

# ============================================================================
// Assembly sources (VMX/SVM entry points)
// ============================================================================
file(GLOB ASM_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/vmx/*.asm" "${CMAKE_CURRENT_SOURCE_DIR}/svm/*.asm")
if(ASM_SOURCES)
    target_sources(HvCoreStatic PRIVATE ${ASM_SOURCES})
    target_sources(HvCoreDriver PRIVATE ${ASM_SOURCES})
    
    # MASM/NASM configuration
    enable_language(ASM_MASM)
    set(CMAKE_ASM_MASM_FLAGS "/x64 /c /Cp /Sg /nologo")
endif()

# ============================================================================
// Sprint 22 specific definitions
// ============================================================================
target_compile_definitions(HvCoreStatic PRIVATE
    SPRINT22_VERSION=0x2200
    SPRINT22_BUILD_DATE=20260921
    HV_SYNTHESIS_ENABLED=1
    HV_TPM_ATTESTATION_ENABLED=1
    HV_SEV_SNP_ENABLED=1
    HV_DMA_CHANNEL_ENABLED=1
    HV_REMAP_ENABLED=1
)

target_compile_definitions(HvCoreDriver PRIVATE
    SPRINT22_VERSION=0x2200
    SPRINT22_BUILD_DATE=20260921
    HV_SYNTHESIS_ENABLED=1
    HV_TPM_ATTESTATION_ENABLED=1
    HV_SEV_SNP_ENABLED=1
    HV_DMA_CHANNEL_ENABLED=1
    HV_REMAP_ENABLED=1
)

# ============================================================================
// Testing
// ============================================================================
enable_testing()

# Unit test executable (user-mode, links static lib)
file(GLOB TEST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.c" "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
if(TEST_SOURCES)
    add_executable(HvCoreTests ${TEST_SOURCES})
    target_link_libraries(HvCoreTests PRIVATE HvCoreStatic)
    target_compile_definitions(HvCoreTests PRIVATE HV_TEST_BUILD=1)
    add_test(NAME HvCoreUnitTests COMMAND HvCoreTests)
endif()

# ============================================================================
// Installation
// ============================================================================
install(TARGETS HvCoreStatic ARCHIVE DESTINATION lib)
install(TARGETS HvCoreDriver RUNTIME DESTINATION drivers)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/inc/ DESTINATION include/hvcore
    FILES_MATCHING PATTERN "*.h")

# ============================================================================
// Custom targets
// ============================================================================
add_custom_target(sprint22_all DEPENDS HvCoreStatic HvCoreDriver)
add_custom_target(sprint22_clean COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR})