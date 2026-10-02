// ============================================================================
// hvcontrol_python.py - Python Bindings for HvCore Control Plane (P5d)
// ============================================================================
"""
HvCore User-Mode Control Plane - Python Bindings

Provides high-level Python API for:
- Dynamic profile management
- Stealth mode control
- Threshold configuration
- Real-time telemetry monitoring
- Hardware discovery
- TPM Identity Masking control
- Stress testing automation
"""

import ctypes
import ctypes.wintypes
import sys
import time
import threading
from enum import Enum
from dataclasses import dataclass, field
from typing import List, Optional, Dict, Any
from pathlib import Path

# ============================================================================
# Constants & Types
# ============================================================================

class HvcHardwareType(Enum):
    MAC_ADDRESS = 0
    PCI_CONFIG = 1
    SMBIOS_TABLE = 2
    ACPI_TABLE = 3
    DISK_SERIAL = 4
    TPM_DEVICE = 5

@dataclass
class HvcSpoofProfile:
    name: str = ""
    enabled: bool = True
    
    # MAC
    mac_enable: bool = False
    mac_address: bytes = b'\x00' * 6
    mac_original: bytes = b'\x00' * 6
    
    # PCI
    pci_enable: bool = False
    pci_vendor_id: int = 0
    pci_device_id: int = 0
    pci_sub_vendor_id: int = 0
    pci_sub_device_id: int = 0
    pci_revision_id: int = 0
    pci_class_code: int = 0
    
    # SMBIOS
    smbios_enable: bool = False
    smbios_uuid: bytes = b'\x00' * 16
    smbios_baseboard_serial: str = ""
    smbios_chassis_serial: str = ""
    smbios_bios_version: str = ""
    smbios_processor_id: str = ""
    
    # Disk
    disk_enable: bool = False
    disk_serial: str = ""
    disk_volume_serial: str = ""
    
    # TPM
    tpm_enable: bool = False
    tpm_vendor_id: int = 0
    tpm_device_id: int = 0
    tpm_revision_id: int = 0
    tpm_manufacturer_id: int = 0
    tpm_vendor_string: str = ""
    tpm_firmware_v1: int = 0
    tpm_firmware_v2: int = 0
    tpm_type: int = 0
    tpm_mask_endorsement: bool = True
    tpm_mask_platform: bool = True

@dataclass
class HvcTelemetry:
    # VM-Exit
    vm_exit_count: int = 0
    vm_exit_rate_per_sec: float = 0.0
    
    # VMX Instructions
    vm_instruction_count: int = 0
    vm_instruction_avg_us: float = 0.0
    vm_instruction_max_us: float = 0.0
    vm_instruction_min_us: float = 0.0
    
    # EPT
    ept_violation_count: int = 0
    ept_violation_avg_us: float = 0.0
    ept_violation_max_us: float = 0.0
    ept_sync_operations: int = 0
    ept_sync_failures: int = 0
    ept_recursion_blocks: int = 0
    
    # Nested
    nested_entry_count: int = 0
    nested_entry_avg_us: float = 0.0
    nested_entry_max_us: float = 0.0
    nested_exit_count: int = 0
    nested_exit_avg_us: float = 0.0
    nested_exit_max_us: float = 0.0
    
    # TSC
    current_tsc_drift: int = 0
    max_tsc_drift: int = 0
    drift_corrections: int = 0
    long_term_exit_avg_us: float = 0.0
    
    # Intercepts
    shadow_page_intercepts: int = 0
    shadow_page_avg_us: float = 0.0
    tpm_intercepts: int = 0
    tpm_avg_us: float = 0.0
    
    # Health
    over_threshold: bool = False
    threshold_violations: int = 0
    timestamp: int = 0

@dataclass
class HvcStressThresholds:
    max_vm_exits_per_second: int = 50000
    max_vm_instruction_latency_us: float = 50.0
    max_ept_violation_latency_us: float = 100.0
    max_nested_entry_latency_us: float = 100.0
    max_tsc_drift_cycles: int = 1000000
    auto_disable_on_threshold: bool = True

@dataclass
class HvcHwTarget:
    gpa: int = 0
    page_count: int = 0
    type: HvcHardwareType = HvcHardwareType.MAC_ADDRESS
    spoof_data: bytes = b'\x00' * 64
    spoof_data_len: int = 0
    offset_in_page: int = 0
    target_size: int = 0
    confirmed: bool = False
    registered: bool = False
    shadow_region_id: int = 0

# ============================================================================
# DLL Loader
# ============================================================================

class HvControlError(Exception):
    """HvControl exception"""
    pass

class HvControl:
    """High-level Python wrapper for HvCore control plane"""
    
    def __init__(self, dll_path: Optional[str] = None):
        """Initialize the control plane
        
        Args:
            dll_path: Path to hvcontrol.dll (None = auto-detect)
        """
        self._dll = None
        self._initialized = False
        self._lock = threading.Lock()
        
        if dll_path:
            self._load_dll(dll_path)
        else:
            self._auto_load_dll()
    
    def _auto_load_dll(self):
        """Auto-detect and load hvcontrol.dll"""
        search_paths = [
            Path.cwd() / "hvcontrol.dll",
            Path(__file__).parent / "hvcontrol.dll",
            Path("C:/hv/bin/hvcontrol.dll"),
            Path("C:/Windows/System32/hvcontrol.dll"),
        ]
        
        for path in search_paths:
            if path.exists():
                try:
                    self._load_dll(str(path))
                    return
                except:
                    continue
        
        raise HvControlError("Could not find hvcontrol.dll")
    
    def _load_dll(self, path: str):
        """Load the DLL and setup function signatures"""
        self._dll = ctypes.CDLL(path)
        self._setup_signatures()
    
    def _setup_signatures(self):
        """Setup ctypes function signatures"""
        dll = self._dll
        
        # Core
        dll.HvcInitialize.restype = ctypes.c_bool
        dll.HvcCleanup.restype = None
        dll.HvcGetLastError.restype = ctypes.c_char_p
        dll.HvcGetVersion.restype = ctypes.c_uint32
        
        # Connection
        dll.HvcGetDeviceHandle.restype = ctypes.c_void_p
        dll.HvcIsConnected.restype = ctypes.c_bool
        
        # HV Control
        dll.HvcStart.restype = ctypes.c_bool
        dll.HvcStop.restype = ctypes.c_bool
        dll.HvcGetStatus.argtypes = [ctypes.c_void_p]
        dll.HvcGetStatus.restype = ctypes.c_bool
        
        # Profiles
        dll.HvcLoadProfile.argtypes = [ctypes.c_void_p]
        dll.HvcLoadProfile.restype = ctypes.c_bool
        dll.HvcUnloadProfile.argtypes = [ctypes.c_char_p]
        dll.HvcUnloadProfile.restype = ctypes.c_bool
        dll.HvcSetActiveProfile.argtypes = [ctypes.c_char_p]
        dll.HvcSetActiveProfile.restype = ctypes.c_bool
        
        # Stealth
        dll.HvcEnableStealthMode.restype = ctypes.c_bool
        dll.HvcDisableStealthMode.restype = ctypes.c_bool
        dll.HvcIsStealthModeEnabled.restype = ctypes.c_bool
        
        # Thresholds
        dll.HvcSetStressThresholds.argtypes = [ctypes.c_void_p]
        dll.HvcSetStressThresholds.restype = ctypes.c_bool
        dll.HvcGetStressThresholds.argtypes = [ctypes.c_void_p]
        dll.HvcGetStressThresholds.restype = ctypes.c_bool
        dll.HvcResetStressThresholds.restype = ctypes.c_bool
        
        # Telemetry
        dll.HvcGetTelemetry.argtypes = [ctypes.c_void_p]
        dll.HvcGetTelemetry.restype = ctypes.c_bool
        dll.HvcGetNestedTelemetry.argtypes = [ctypes.c_void_p]
        dll.HvcGetNestedTelemetry.restype = ctypes.c_bool
        dll.HvcResetTelemetry.restype = None
        dll.HvcCheckThresholds.restype = ctypes.c_bool
        
        # Discovery
        dll.HvcStartDiscovery.restype = ctypes.c_bool
        dll.HvcStopDiscovery.restype = ctypes.c_bool
        dll.HvcGetDiscoveredTargets.argtypes = [ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
        dll.HvcGetDiscoveredTargets.restype = ctypes.c_uint32
        dll.HvcRescanType.argtypes = [ctypes.c_int]
        dll.HvcRescanType.restype = ctypes.c_bool
        
        # TPM
        dll.HvcTpmGetProfile.argtypes = [ctypes.c_void_p]
        dll.HvcTpmGetProfile.restype = ctypes.c_bool
        dll.HvcTpmSetProfile.argtypes = [ctypes.c_void_p]
        dll.HvcTpmSetProfile.restype = ctypes.c_bool
        dll.HvcTpmGetState.argtypes = [ctypes.c_void_p]
        dll.HvcTpmGetState.restype = ctypes.c_bool
        dll.HvcTpmRegisterMmio.argtypes = [ctypes.c_uint64, ctypes.c_uint32]
        dll.HvcTpmRegisterMmio.restype = ctypes.c_bool
    
    def initialize(self) -> bool:
        """Initialize the control plane connection"""
        with self._lock:
            if self._initialized:
                return True
            
            result = self._dll.HvcInitialize()
            if result:
                self._initialized = True
            else:
                error = self._dll.HvcGetLastError()
                raise HvControlError(f"Initialization failed: {error.decode()}")
            return result
    
    def cleanup(self):
        """Cleanup resources"""
        with self._lock:
            if self._initialized:
                self._dll.HvcCleanup()
                self._initialized = False
    
    def __enter__(self):
        self.initialize()
        return self
    
    def __exit__(self, exc_type, exc_val, exc_tb):
        self.cleanup()
    
    # ========================================================================
    # HV Control
    # ========================================================================
    
    def start(self) -> bool:
        """Start the hypervisor"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcStart()
    
    def stop(self) -> bool:
        """Stop the hypervisor"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcStop()
    
    def get_status(self) -> dict:
        """Get hypervisor status"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        
        # HV_STATUS structure
        class HV_STATUS(ctypes.Structure):
            _fields_ = [
                ("State", ctypes.c_uint32),
                ("CpuCount", ctypes.c_uint32),
                ("GuestCount", ctypes.c_uint32),
                ("VmxOnCount", ctypes.c_uint32),
                ("LastStartStatus", ctypes.c_uint32),
                ("Vendor", ctypes.c_uint32),
                ("WorkerCode", ctypes.c_uint32 * 64),
                ("LaunchError", ctypes.c_uint32 * 64),
                ("ExitCounts", ctypes.c_uint64 * 64),
                ("TscOffset", ctypes.c_int64 * 64),
                ("BackendPageAlloc", ctypes.c_uint64),
                ("BackendPageFree", ctypes.c_uint64),
                ("VmEntryCount", ctypes.c_uint64),
                ("VmExitCount", ctypes.c_uint64),
                ("EjectCount", ctypes.c_uint64),
            ]
        
        status = HV_STATUS()
        if self._dll.HvcGetStatus(ctypes.byref(status)):
            return {
                "state": status.State,
                "cpu_count": status.CpuCount,
                "guest_count": status.GuestCount,
                "vmx_on_count": status.VmxOnCount,
                "last_start_status": status.LastStartStatus,
                "vendor": status.Vendor,
                "worker_code": list(status.WorkerCode[:status.CpuCount]),
                "launch_error": list(status.LaunchError[:status.CpuCount]),
                "exit_counts": list(status.ExitCounts[:64]),
                "tsc_offset": list(status.TscOffset[:status.CpuCount]),
                "backend_page_alloc": status.BackendPageAlloc,
                "backend_page_free": status.BackendPageFree,
                "vm_entry_count": status.VmEntryCount,
                "vm_exit_count": status.VmExitCount,
                "eject_count": status.EjectCount,
            }
        raise HvControlError("Failed to get status")
    
    # ========================================================================
    # Profile Management
    # ========================================================================
    
    def load_profile(self, profile: HvcSpoofProfile) -> bool:
        """Load a spoofing profile"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        
        # Convert to C structure
        c_profile = self._profile_to_c(profile)
        return self._dll.HvcLoadProfile(ctypes.byref(c_profile))
    
    def unload_profile(self, name: str) -> bool:
        """Unload a profile by name"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcUnloadProfile(name.encode('utf-8'))
    
    def set_active_profile(self, name: str) -> bool:
        """Set active profile"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcSetActiveProfile(name.encode('utf-8'))
    
    def _profile_to_c(self, profile: HvcSpoofProfile) -> ctypes.Structure:
        """Convert Python profile to C structure"""
        # This is a simplified version - full implementation would map all fields
        class CProfile(ctypes.Structure):
            _fields_ = [
                ("Name", ctypes.c_char * 64),
                ("Enabled", ctypes.c_bool),
                # ... all other fields
            ]
        
        c_profile = CProfile()
        c_profile.Name = profile.name.encode('utf-8')[:63]
        c_profile.Enabled = profile.enabled
        # ... map other fields
        return c_profile
    
    # ========================================================================
    # Stealth Mode
    # ========================================================================
    
    def enable_stealth_mode(self) -> bool:
        """Enable stealth mode (strict timing, all spoofing active)"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcEnableStealthMode()
    
    def disable_stealth_mode(self) -> bool:
        """Disable stealth mode"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcDisableStealthMode()
    
    def is_stealth_enabled(self) -> bool:
        """Check if stealth mode is active"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcIsStealthModeEnabled()
    
    # ========================================================================
    # Thresholds
    # ========================================================================
    
    def set_thresholds(self, thresholds: HvcStressThresholds) -> bool:
        """Set stress test thresholds"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        
        class CThresholds(ctypes.Structure):
            _fields_ = [
                ("MaxVmExitsPerSecond", ctypes.c_uint64),
                ("MaxVmInstructionLatencyUs", ctypes.c_double),
                ("MaxEptViolationLatencyUs", ctypes.c_double),
                ("MaxNestedEntryLatencyUs", ctypes.c_double),
                ("MaxTscDriftCycles", ctypes.c_int64),
                ("AutoDisableOnThreshold", ctypes.c_bool),
            ]
        
        c_thresh = CThresholds()
        c_thresh.MaxVmExitsPerSecond = thresholds.max_vm_exits_per_second
        c_thresh.MaxVmInstructionLatencyUs = thresholds.max_vm_instruction_latency_us
        c_thresh.MaxEptViolationLatencyUs = thresholds.max_ept_violation_latency_us
        c_thresh.MaxNestedEntryLatencyUs = thresholds.max_nested_entry_latency_us
        c_thresh.MaxTscDriftCycles = thresholds.max_tsc_drift_cycles
        c_thresh.AutoDisableOnThreshold = thresholds.auto_disable_on_threshold
        
        return self._dll.HvcSetStressThresholds(ctypes.byref(c_thresh))
    
    def get_thresholds(self) -> HvcStressThresholds:
        """Get current thresholds"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        
        class CThresholds(ctypes.Structure):
            _fields_ = [
                ("MaxVmExitsPerSecond", ctypes.c_uint64),
                ("MaxVmInstructionLatencyUs", ctypes.c_double),
                ("MaxEptViolationLatencyUs", ctypes.c_double),
                ("MaxNestedEntryLatencyUs", ctypes.c_double),
                ("MaxTscDriftCycles", ctypes.c_int64),
                ("AutoDisableOnThreshold", ctypes.c_bool),
            ]
        
        c_thresh = CThresholds()
        if self._dll.HvcGetStressThresholds(ctypes.byref(c_thresh)):
            return HvcStressThresholds(
                max_vm_exits_per_second=c_thresh.MaxVmExitsPerSecond,
                max_vm_instruction_latency_us=c_thresh.MaxVmInstructionLatencyUs,
                max_ept_violation_latency_us=c_thresh.MaxEptViolationLatencyUs,
                max_nested_entry_latency_us=c_thresh.MaxNestedEntryLatencyUs,
                max_tsc_drift_cycles=c_thresh.MaxTscDriftCycles,
                auto_disable_on_threshold=c_thresh.AutoDisableOnThreshold,
            )
        raise HvControlError("Failed to get thresholds")
    
    def reset_thresholds(self) -> bool:
        """Reset thresholds to defaults"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcResetStressThresholds()
    
    # ========================================================================
    # Telemetry
    # ========================================================================
    
    def get_telemetry(self) -> HvcTelemetry:
        """Get basic telemetry"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        
        # Use nested telemetry which includes base
        nested = self.get_nested_telemetry()
        return nested.base
    
    def get_nested_telemetry(self) -> HvcTelemetry:
        """Get extended nested telemetry"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        
        class CNestedTelemetry(ctypes.Structure):
            _fields_ = [
                # Base telemetry
                ("VmExitCount", ctypes.c_uint64),
                ("VmExitRatePerSec", ctypes.c_double),
                ("VmInstructionCount", ctypes.c_uint64),
                ("VmInstructionAvgUs", ctypes.c_double),
                ("VmInstructionMaxUs", ctypes.c_double),
                ("VmInstructionMinUs", ctypes.c_double),
                ("EptViolationCount", ctypes.c_uint64),
                ("EptViolationAvgUs", ctypes.c_double),
                ("EptViolationMaxUs", ctypes.c_double),
                ("EptSyncOperations", ctypes.c_uint64),
                ("EptSyncFailures", ctypes.c_uint64),
                ("EptRecursionBlocks", ctypes.c_uint64),
                ("NestedEntryCount", ctypes.c_uint64),
                ("NestedEntryAvgUs", ctypes.c_double),
                ("NestedEntryMaxUs", ctypes.c_double),
                ("NestedExitCount", ctypes.c_uint64),
                ("NestedExitAvgUs", ctypes.c_double),
                ("NestedExitMaxUs", ctypes.c_double),
                ("CurrentTscDrift", ctypes.c_int64),
                ("MaxTscDrift", ctypes.c_int64),
                ("DriftCorrections", ctypes.c_uint64),
                ("LongTermExitAvgUs", ctypes.c_double),
                ("ShadowPageIntercepts", ctypes.c_uint64),
                ("ShadowPageAvgUs", ctypes.c_double),
                ("TpmIntercepts", ctypes.c_uint64),
                ("TpmAvgUs", ctypes.c_double),
                ("OverThreshold", ctypes.c_bool),
                ("ThresholdViolations", ctypes.c_uint64),
                ("Timestamp", ctypes.c_uint64),
                # Nested-specific
                ("NestedEntryCount2", ctypes.c_uint64),
                ("NestedEntryAvgUs2", ctypes.c_double),
                ("NestedEntryMaxUs2", ctypes.c_double),
                ("NestedExitCount2", ctypes.c_uint64),
                ("NestedExitAvgUs2", ctypes.c_double),
                ("NestedExitMaxUs2", ctypes.c_double),
                ("EptSyncOperations2", ctypes.c_uint64),
                ("EptSyncFailures2", ctypes.c_uint64),
                ("EptRecursionBlocks", ctypes.c_uint64),
                ("DirtyPagesTracked", ctypes.c_uint64),
                ("CurrentTscDrift2", ctypes.c_int64),
                ("MaxTscDrift2", ctypes.c_int64),
                ("DriftCorrections2", ctypes.c_uint64),
                ("LongTermExitAvgUs2", ctypes.c_double),
                ("ShadowPageIntercepts2", ctypes.c_uint64),
                ("ShadowPageAvgUs2", ctypes.c_double),
                ("TpmIntercepts2", ctypes.c_uint64),
                ("TpmAvgUs2", ctypes.c_double),
                ("OverThreshold2", ctypes.c_bool),
                ("ThresholdViolations2", ctypes.c_uint64),
                ("Timestamp2", ctypes.c_uint64),
            ]
        
        c_telemetry = CNestedTelemetry()
        if self._dll.HvcGetNestedTelemetry(ctypes.byref(c_telemetry)):
            return HvcTelemetry(
                vm_exit_count=c_telemetry.VmExitCount,
                vm_exit_rate_per_sec=c_telemetry.VmExitRatePerSec,
                vm_instruction_count=c_telemetry.VmInstructionCount,
                vm_instruction_avg_us=c_telemetry.VmInstructionAvgUs,
                vm_instruction_max_us=c_telemetry.VmInstructionMaxUs,
                vm_instruction_min_us=c_telemetry.VmInstructionMinUs,
                ept_violation_count=c_telemetry.EptViolationCount,
                ept_violation_avg_us=c_telemetry.EptViolationAvgUs,
                ept_violation_max_us=c_telemetry.EptViolationMaxUs,
                ept_sync_operations=c_telemetry.EptSyncOperations,
                ept_sync_failures=c_telemetry.EptSyncFailures,
                ept_recursion_blocks=c_telemetry.EptRecursionBlocks,
                nested_entry_count=c_telemetry.NestedEntryCount,
                nested_entry_avg_us=c_telemetry.NestedEntryAvgUs,
                nested_entry_max_us=c_telemetry.NestedEntryMaxUs,
                nested_exit_count=c_telemetry.NestedExitCount,
                nested_exit_avg_us=c_telemetry.NestedExitAvgUs,
                nested_exit_max_us=c_telemetry.NestedExitMaxUs,
                current_tsc_drift=c_telemetry.CurrentTscDrift,
                max_tsc_drift=c_telemetry.MaxTscDrift,
                drift_corrections=c_telemetry.DriftCorrections,
                long_term_exit_avg_us=c_telemetry.LongTermExitAvgUs,
                shadow_page_intercepts=c_telemetry.ShadowPageIntercepts,
                shadow_page_avg_us=c_telemetry.ShadowPageAvgUs,
                tpm_intercepts=c_telemetry.TpmIntercepts,
                tpm_avg_us=c_telemetry.TpmAvgUs,
                over_threshold=c_telemetry.OverThreshold,
                threshold_violations=c_telemetry.ThresholdViolations,
                timestamp=c_telemetry.Timestamp,
            )
        raise HvControlError("Failed to get telemetry")
    
    def reset_telemetry(self):
        """Reset telemetry counters"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        self._dll.HvcResetTelemetry()
    
    def check_thresholds(self) -> bool:
        """Check if any thresholds are exceeded"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcCheckThresholds()
    
    # ========================================================================
    # Hardware Discovery
    # ========================================================================
    
    def start_discovery(self) -> bool:
        """Start hardware discovery scan"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcStartDiscovery()
    
    def stop_discovery(self) -> bool:
        """Stop hardware discovery scan"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcStopDiscovery()
    
    def get_discovered_targets(self, hw_type: HvcHardwareType) -> List[HvcHwTarget]:
        """Get discovered hardware targets"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        
        class CHwTarget(ctypes.Structure):
            _fields_ = [
                ("Gpa", ctypes.c_uint64),
                ("PageCount", ctypes.c_uint32),
                ("Type", ctypes.c_int),
                ("SpoofData", ctypes.c_uint8 * 64),
                ("SpoofDataLen", ctypes.c_uint32),
                ("OffsetInPage", ctypes.c_uint64),
                ("TargetSize", ctypes.c_uint32),
                ("Confirmed", ctypes.c_bool),
                ("Registered", ctypes.c_bool),
                ("ShadowRegionId", ctypes.c_uint32),
            ]
        
        max_targets = 32
        targets_array = (CHwTarget * max_targets)()
        count = self._dll.HvcGetDiscoveredTargets(
            hw_type.value, ctypes.byref(targets_array), max_targets
        )
        
        results = []
        for i in range(count):
            t = targets_array[i]
            results.append(HvcHwTarget(
                gpa=t.Gpa,
                page_count=t.PageCount,
                type=HvcHardwareType(t.Type),
                spoof_data=bytes(t.SpoofData[:t.SpoofDataLen]),
                spoof_data_len=t.SpoofDataLen,
                offset_in_page=t.OffsetInPage,
                target_size=t.TargetSize,
                confirmed=t.Confirmed,
                registered=t.Registered,
                shadow_region_id=t.ShadowRegionId,
            ))
        return results
    
    def rescan_type(self, hw_type: HvcHardwareType) -> bool:
        """Force rescan of specific hardware type"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcRescanType(hw_type.value)
    
    # ========================================================================
    # TPM Mask
    # ========================================================================
    
    def tpm_get_profile(self) -> Optional[HvcSpoofProfile]:
        """Get TPM fake profile"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        # Would need profile structure mapping
        return None
    
    def tpm_set_profile(self, profile: HvcSpoofProfile) -> bool:
        """Set TPM fake profile"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        c_profile = self._profile_to_c(profile)
        return self._dll.HvcTpmSetProfile(ctypes.byref(c_profile))
    
    def tpm_register_mmio(self, gpa_base: int, pages: int) -> bool:
        """Register TPM MMIO region for interception"""
        if not self._initialized:
            raise HvControlError("Not initialized")
        return self._dll.HvcTpmRegisterMmio(gpa_base, pages)
    
    # ========================================================================
    # Stress Testing Helpers
    # ========================================================================
    
    def run_stress_test(self, duration_sec: int = 60, cpu_threads: int = 8) -> Dict[str, Any]:
        """Run automated stress test (requires hvstress.exe)"""
        import subprocess
        
        cmd = ["hvstress.exe", str(duration_sec), str(cpu_threads)]
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=duration_sec + 30)
        
        return {
            "returncode": result.returncode,
            "stdout": result.stdout,
            "stderr": result.stderr,
            "passed": result.returncode == 0,
        }
    
    def start_dashboard(self) -> subprocess.Popen:
        """Launch real-time dashboard (requires hvdashboard.exe)"""
        import subprocess
        return subprocess.Popen(["hvdashboard.exe"])


# ============================================================================
# Convenience Functions
# ============================================================================

def create_default_profile() -> HvcSpoofProfile:
    """Create a default spoofing profile"""
    return HvcSpoofProfile(
        name="Default",
        enabled=True,
        mac_enable=True,
        mac_address=bytes([0x02, 0xAC, 0x3E, 0x02, 0xB6, 0x50]),
        pci_enable=True,
        pci_vendor_id=0x15D1,  # Infineon
        pci_device_id=0x9670,  # SLB9670
        smbios_enable=True,
        smbios_uuid=bytes([0x00] * 16),
        tpm_enable=True,
        tpm_vendor_id=0x15D1,
        tpm_device_id=0x9670,
        tpm_mask_endorsement=True,
        tpm_mask_platform=True,
    )

def create_stealth_thresholds() -> HvcStressThresholds:
    """Create strict stealth mode thresholds"""
    return HvcStressThresholds(
        max_vm_exits_per_second=30000,
        max_vm_instruction_latency_us=30.0,
        max_ept_violation_latency_us=50.0,
        max_nested_entry_latency_us=50.0,
        max_tsc_drift_cycles=100000,
        auto_disable_on_threshold=False,
    )

# ============================================================================
# Example Usage
# ============================================================================

def main():
    """Example usage of the HvControl Python API"""
    print("HvCore P5d Python Control Plane Example")
    print("=" * 50)
    
    try:
        with HvControl() as hv:
            print(f"Version: {hv._dll.HvcGetVersion():06X}")
            
            # Get status
            status = hv.get_status()
            print(f"HV Status: CPU={status['cpu_count']}, State={status['state']}")
            
            # Start hypervisor
            if hv.start():
                print("Hypervisor started")
                
                # Enable stealth mode
                hv.enable_stealth_mode()
                print("Stealth mode enabled")
                
                # Set strict thresholds
                hv.set_thresholds(create_stealth_thresholds())
                print("Strict thresholds configured")
                
                # Start discovery
                hv.start_discovery()
                print("Hardware discovery started")
                
                # Wait for discovery
                time.sleep(2)
                
                # Get discovered targets
                for hw_type in HvcHardwareType:
                    targets = hv.get_discovered_targets(hw_type)
                    if targets:
                        print(f"Found {len(targets)} {hw_type.name} targets")
                        for t in targets[:3]:
                            print(f"  GPA=0x{t.gpa:X}, Size={t.target_size}, Confirmed={t.confirmed}")
                
                # Monitor telemetry
                print("\nMonitoring telemetry (press Ctrl+C to stop)...")
                try:
                    for i in range(10):
                        telemetry = hv.get_nested_telemetry()
                        print(f"VM-Exits: {telemetry.vm_exit_rate_per_sec:.0f}/s | "
                              f"VMX: {telemetry.vm_instruction_avg_us:.1f}µs | "
                              f"EPT: {telemetry.ept_violation_avg_us:.1f}µs | "
                              f"TSC Drift: {telemetry.current_tsc_drift} | "
                              f"Threshold: {'OVER' if telemetry.over_threshold else 'OK'}")
                        time.sleep(1)
                except KeyboardInterrupt:
                    print("\nStopping...")
                
                # Stop
                hv.stop()
                print("Hypervisor stopped")
            else:
                print("Failed to start hypervisor")
    
    except HvControlError as e:
        print(f"Error: {e}")
    except Exception as e:
        print(f"Unexpected error: {e}")

if __name__ == "__main__":
    main()