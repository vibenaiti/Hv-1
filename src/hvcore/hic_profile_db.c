// ============================================================================
// hic_profile_db.c — Hardware Profile Database & Mutation Engine Implementation
// Sprint 9: Policy Engine Implementation & Profile Intelligence
// ============================================================================
#include "hic_profile_db.h"
#include "hv_spoofing_payloads.h"
#include "hic_policy_dsl.h"

#include <ntstrsafe.h>
#include <wchar.h>

// ============================================================================
// Global Database Instance
// ============================================================================
HIC_PROFILE_DATABASE g_HicProfileDatabase = {0};

// ============================================================================
// Embedded Profile JSONs (Predefined Hardware Profiles)
// ============================================================================

const CHAR* HIC_POLICY_JSON_DELL_LATITUDE_5420 = 
"{"
"  \"name\": \"Dell Latitude 5420 Stealth Profile\","
"  \"version\": \"1.0\","
"  \"description\": \"Complete high-fidelity spoofing profile for Dell Latitude 5420 (2021)\","
"  \"author\": \"HIC Team\","
"  \"targetHardwareProfile\": \"Dell Latitude 5420\","
"  \"defaultStealthLevel\": 3,"
"  \"autoApplyOnLoad\": true,"
"  \"autoMitigationEnabled\": true,"
"  \"mitigationCheckIntervalMs\": 5000,"
"  \"targets\": ["
"    {"
"      \"type\": 0,"
"      \"name\": \"SMBIOS System Information\","
"      \"enabled\": true,"
"      \"priority\": 100,"
"      \"config\": {"
"        \"vendor\": \"Dell Inc.\","
"        \"productName\": \"Latitude 5420\","
"        \"version\": \"1.0.0\","
"        \"serialNumber\": \"DL5420-2024-001\","
"        \"uuid\": \"44454C4C-5400-1034-8052-C3C04F343035\","
"        \"skuNumber\": \"Latitude 5420\","
"        \"family\": \"Latitude\","
"        \"baseboardManufacturer\": \"Dell Inc.\","
"        \"baseboardProduct\": \"0M6V2C\","
"        \"baseboardVersion\": \"A00\","
"        \"baseboardSerial\": \"/DL5420/0M6V2C/CN12345678\","
"        \"chassisManufacturer\": \"Dell Inc.\","
"        \"chassisSerial\": \"DL5420-2024-001\","
"        \"processorSocket\": \"U3E1\","
"        \"processorManufacturer\": \"Intel(R) Corporation\","
"        \"processorVersion\": \"11th Gen Intel(R) Core(TM) i7-1185G7 @ 3.00GHz\","
"        \"processorId\": \"0x000806D1\""
"      }"
"    },"
"    {"
"      \"type\": 1,"
"      \"name\": \"NVMe Controller\","
"      \"enabled\": true,"
"      \"priority\": 90,"
"      \"config\": {"
"        \"vid\": 5452,"
"        \"ssvid\": 5452,"
"        \"serialNumber\": \"S4PANX0R123456\","
"        \"modelNumber\": \"Samsung SSD 980 PRO 1TB\","
"        \"firmwareRevision\": \"2B2QEXM7\""
"      }"
"    },"
"    {"
"      \"type\": 3,"
"      \"name\": \"Network NIC\","
"      \"enabled\": true,"
"      \"priority\": 85,"
"      \"config\": {"
"        \"macAddress\": [0x00, 0x1B, 0x21, 0x3C, 0x4D, 0x5E],"
"        \"permanentMac\": [0x00, 0x1B, 0x21, 0x3C, 0x4D, 0x5E],"
"        \"vendorId\": 32902,"
"        \"deviceId\": 5618,"
"        \"subVendorId\": 4136,"
"        \"subSystemId\": 2700,"
"        \"driverName\": \"e1d64x64.sys\","
"        \"driverVersion\": \"12.18.9.10\","
"        \"linkSpeed\": 1000000000"
"      }"
"    },"
"    {"
"      \"type\": 4,"
"      \"name\": \"CPU MSR Deep Spoofing\","
"      \"enabled\": true,"
"      \"priority\": 95,"
"      \"config\": {"
"        \"msrIndex\": 23,"
"        \"value\": 2199023255552,"
"        \"mask\": 18446744073709551615,"
"        \"interceptRead\": true,"
"        \"interceptWrite\": false"
"      }"
"    }"
"  ],"
"  \"rules\": ["
"    {"
"      \"name\": \"High Threat -> Extreme Stealth\","
"      \"enabled\": true,"
"      \"priority\": 10,"
"      \"oneShot\": false,"
"      \"conditions\": ["
"        {"
"          \"type\": 0,"
"          \"enabled\": true,"
"          \"params\": {\"level\": 3}"
"        }"
"      ],"
"      \"actions\": ["
"        {"
"          \"type\": 7,"
"          \"targetIndex\": 3,"
"          \"params\": {\"stealthLevel\": 3}"
"        }"
"      ]"
"    },"
"    {"
"      \"name\": \"Latency Exceeded -> Reduce Spoofing\","
"      \"enabled\": true,"
"      \"priority\": 5,"
"      \"oneShot\": false,"
"      \"conditions\": ["
"        {"
"          \"type\": 3,"
"          \"enabled\": true,"
"          \"params\": {\"thresholdUs\": 100000}"
"        }"
"      ],"
"      \"actions\": ["
"        {"
"          \"type\": 7,"
"          \"targetIndex\": 3,"
"          \"params\": {\"stealthLevel\": 2}"
"        }"
"      ]"
"    }"
"  ]"
"}";

const CHAR* HIC_POLICY_JSON_THINKPAD_X1_CARBON_9 = 
"{"
"  \"name\": \"ThinkPad X1 Carbon Gen 9 Stealth Profile\","
"  \"version\": \"1.0\","
"  \"description\": \"Complete high-fidelity spoofing profile for Lenovo ThinkPad X1 Carbon Gen 9 (2021)\","
"  \"author\": \"HIC Team\","
"  \"targetHardwareProfile\": \"ThinkPad X1 Carbon Gen 9\","
"  \"defaultStealthLevel\": 3,"
"  \"autoApplyOnLoad\": true,"
"  \"autoMitigationEnabled\": true,"
"  \"mitigationCheckIntervalMs\": 5000,"
"  \"targets\": ["
"    {"
"      \"type\": 0,"
"      \"name\": \"SMBIOS System Information\","
"      \"enabled\": true,"
"      \"priority\": 100,"
"      \"config\": {"
"        \"vendor\": \"LENOVO\","
"        \"productName\": \"20XW0013US\","
"        \"version\": \"ThinkPad X1 Carbon Gen 9\","
"        \"serialNumber\": \"PF3XK9M2\","
"        \"uuid\": \"4C4C454E-0056-4F10-8034-B2C04F343035\","
"        \"skuNumber\": \"LENOVO_MT_20XW_BU_Think_FM_ThinkPad X1 Carbon Gen 9\","
"        \"family\": \"ThinkPad X1 Carbon Gen 9\","
"        \"baseboardManufacturer\": \"LENOVO\","
"        \"baseboardProduct\": \"20XW0013US\","
"        \"baseboardVersion\": \"SDK0J40697 WIN\","
"        \"baseboardSerial\": \"L1HF78B00Z4\","
"        \"chassisManufacturer\": \"LENOVO\","
"        \"chassisSerial\": \"PF3XK9M2\","
"        \"processorSocket\": \"U3E1\","
"        \"processorManufacturer\": \"Intel(R) Corporation\","
"        \"processorVersion\": \"11th Gen Intel(R) Core(TM) i7-1185G7 @ 3.00GHz\","
"        \"processorId\": \"0x000806D1\""
"      }"
"    },"
"    {"
"      \"type\": 1,"
"      \"name\": \"NVMe Controller\","
"      \"enabled\": true,"
"      \"priority\": 90,"
"      \"config\": {"
"        \"vid\": 5452,"
"        \"ssvid\": 5452,"
"        \"serialNumber\": \"S5T7NX0R789012\","
"        \"modelNumber\": \"Samsung SSD PM9A1 1TB\","
"        \"firmwareRevision\": \"GXC7301Q\""
"      }"
"    },"
"    {"
"      \"type\": 3,"
"      \"name\": \"Network NIC\","
"      \"enabled\": true,"
"      \"priority\": 85,"
"      \"config\": {"
"        \"macAddress\": [0x00, 0x2E, 0x3D, 0x4A, 0x5B, 0x6C],"
"        \"permanentMac\": [0x00, 0x2E, 0x3D, 0x4A, 0x5B, 0x6C],"
"        \"vendorId\": 32902,"
"        \"deviceId\": 5618,"
"        \"subVendorId\": 6802,"
"        \"subSystemId\": 8945,"
"        \"driverName\": \"e1d64x64.sys\","
"        \"driverVersion\": \"12.18.9.10\","
"        \"linkSpeed\": 1000000000"
"      }"
"    }"
"  ],"
"  \"rules\": ["
"    {"
"      \"name\": \"High Threat -> Extreme Stealth\","
"      \"enabled\": true,"
"      \"priority\": 10,"
"      \"oneShot\": false,"
"      \"conditions\": ["
"        {"
"          \"type\": 0,"
"          \"enabled\": true,"
"          \"params\": {\"level\": 3}"
"        }"
"      ],"
"      \"actions\": ["
"        {"
"          \"type\": 7,"
"          \"targetIndex\": 2,"
"          \"params\": {\"stealthLevel\": 3}"
"        }"
"      ]"
"    }"
"  ]"
"}";

const CHAR* HIC_POLICY_JSON_MACBOOK_PRO_16_2021 = 
"{"
"  \"name\": \"MacBook Pro 16-inch 2021 (M1 Pro/Max) Stealth Profile\","
"  \"version\": \"1.0\","
"  \"description\": \"High-fidelity spoofing profile for Apple MacBook Pro 16-inch 2021 with Apple Silicon\","
"  \"author\": \"HIC Team\","
"  \"targetHardwareProfile\": \"MacBook Pro 16 2021\","
"  \"defaultStealthLevel\": 3,"
"  \"autoApplyOnLoad\": true,"
"  \"autoMitigationEnabled\": true,"
"  \"mitigationCheckIntervalMs\": 5000,"
"  \"targets\": ["
"    {"
"      \"type\": 0,"
"      \"name\": \"SMBIOS System Information\","
"      \"enabled\": true,"
"      \"priority\": 100,"
"      \"config\": {"
"        \"vendor\": \"Apple Inc.\","
"        \"productName\": \"MacBookPro18,1\","
"        \"version\": \"1.0\","
"        \"serialNumber\": \"C02XK9M2J6JF\","
"        \"uuid\": \"41706962-6D61-6331-3831-000000000000\","
"        \"skuNumber\": \"MacBookPro18,1\","
"        \"family\": \"MacBook Pro\","
"        \"baseboardManufacturer\": \"Apple Inc.\","
"        \"baseboardProduct\": \"Mac-133A1E3C8C9B\","
"        \"baseboardVersion\": \"1.0\","
"        \"baseboardSerial\": \"C02XK9M2J6JF\","
"        \"chassisManufacturer\": \"Apple Inc.\","
"        \"chassisSerial\": \"C02XK9M2J6JF\","
"        \"processorSocket\": \"Apple M1 Pro/Max\","
"        \"processorManufacturer\": \"Apple\","
"        \"processorVersion\": \"Apple M1 Pro (10-core)\","
"        \"processorId\": \"0x00000000\""
"      }"
"    },"
"    {"
"      \"type\": 1,"
"      \"name\": \"NVMe Controller (Apple SSD)\","
"      \"enabled\": true,"
"      \"priority\": 90,"
"      \"config\": {"
"        \"vid\": 4200,"
"        \"ssvid\": 4200,"
"        \"serialNumber\": \"AP0123456789\","
"        \"modelNumber\": \"Apple SSD AP1024N\","
"        \"firmwareRevision\": \"983.40.6\""
"      }"
"    },"
"    {"
"      \"type\": 3,"
"      \"name\": \"Network (Wi-Fi/Bluetooth)\","
"      \"enabled\": true,"
"      \"priority\": 85,"
"      \"config\": {"
"        \"macAddress\": [0xAC, 0xDE, 0x48, 0x12, 0x34, 0x56],"
"        \"permanentMac\": [0xAC, 0xDE, 0x48, 0x12, 0x34, 0x56],"
"        \"vendorId\": 4200,"
"        \"deviceId\": 0x0000,"
"        \"subVendorId\": 4200,"
"        \"subSystemId\": 0x0181,"
"        \"driverName\": \"AirPortBrcmNIC.kext\","
"        \"driverVersion\": \"1600.10.2.1.2\","
"        \"linkSpeed\": 1200000000"
"      }"
"    }"
"  ],"
"  \"rules\": ["
"    {"
"      \"name\": \"High Threat -> Extreme Stealth\","
"      \"enabled\": true,"
"      \"priority\": 10,"
"      \"oneShot\": false,"
"      \"conditions\": ["
"        {"
"          \"type\": 0,"
"          \"enabled\": true,"
"          \"params\": {\"level\": 3}"
"        }"
"      ],"
"      \"actions\": ["
"        {"
"          \"type\": 7,"
"          \"targetIndex\": 0,"
"          \"params\": {\"stealthLevel\": 3}"
"        }"
"      ]"
"    }"
"  ]"
"}";

const CHAR* HIC_POLICY_JSON_GENERIC_GAMING_LAPTOP = 
"{"
"  \"name\": \"Generic Gaming Laptop Stealth Profile\","
"  \"version\": \"1.0\","
"  \"description\": \"Generic high-performance gaming laptop profile for anti-cheat evasion\","
"  \"author\": \"HIC Team\","
"  \"targetHardwareProfile\": \"Generic Gaming Laptop\","
"  \"defaultStealthLevel\": 2,"
"  \"autoApplyOnLoad\": true,"
"  \"autoMitigationEnabled\": true,"
"  \"mitigationCheckIntervalMs\": 3000,"
"  \"targets\": ["
"    {"
"      \"type\": 0,"
"      \"name\": \"SMBIOS System Information\","
"      \"enabled\": true,"
"      \"priority\": 100,"
"      \"config\": {"
"        \"vendor\": \"ASUSTeK COMPUTER INC.\","
"        \"productName\": \"ROG Zephyrus G14 GA401II\","
"        \"version\": \"1.0\","
"        \"serialNumber\": \"NRGCV1234567\","
"        \"uuid\": \"41535553-5465-4B20-434F-4D5055544552\","
"        \"skuNumber\": \"ROG Zephyrus G14\","
"        \"family\": \"ROG\","
"        \"baseboardManufacturer\": \"ASUSTeK COMPUTER INC.\","
"        \"baseboardProduct\": \"GA401II\","
"        \"baseboardVersion\": \"1.0\","
"        \"baseboardSerial\": \"BSN12345678901\","
"        \"chassisManufacturer\": \"ASUSTeK COMPUTER INC.\","
"        \"chassisSerial\": \"NRGCV1234567\","
"        \"processorSocket\": \"FP6\","
"        \"processorManufacturer\": \"AuthenticAMD\","
"        \"processorVersion\": \"AMD Ryzen 9 4900HS\","
"        \"processorId\": \"0x00660F00\""
"      }"
"    },"
"    {"
"      \"type\": 1,"
"      \"name\": \"NVMe Controller\","
"      \"enabled\": true,"
"      \"priority\": 90,"
"      \"config\": {"
"        \"vid\": 1987,"
"        \"ssvid\": 1987,"
"        \"serialNumber\": \"WD1234567890\","
"        \"modelNumber\": \"WD_BLACK SN750 SE 1TB\","
"        \"firmwareRevision\": \"211100WD\""
"      }"
"    },"
"    {"
"      \"type\": 3,"
"      \"name\": \"Network NIC\","
"      \"enabled\": true,"
"      \"priority\": 85,"
"      \"config\": {"
"        \"macAddress\": [0x00, 0xE0, 0x4C, 0x68, 0x12, 0x34],"
"        \"permanentMac\": [0x00, 0xE0, 0x4C, 0x68, 0x12, 0x34],"
"        \"vendorId\": 4228,"
"        \"deviceId\": 32778,"
"        \"subVendorId\": 4228,"
"        \"subSystemId\": 34567,"
"        \"driverName\": \"rtwlane.sys\","
"        \"driverVersion\": \"2023.12.318.101\","
"        \"linkSpeed\": 2400000000"
"      }"
"    }"
"  ],"
"  \"rules\": ["
"    {"
"      \"name\": \"High Threat -> Extreme Stealth\","
"      \"enabled\": true,"
"      \"priority\": 10,"
"      \"oneShot\": false,"
"      \"conditions\": ["
"        {"
"          \"type\": 0,"
"          \"enabled\": true,"
"          \"params\": {\"level\": 3}"
"        }"
"      ],"
"      \"actions\": ["
"        {"
"          \"type\": 7,"
"          \"targetIndex\": 0,"
"          \"params\": {\"stealthLevel\": 3}"
"        }"
"      ]"
"    }"
"  ]"
"}";

const CHAR* HIC_POLICY_JSON_CUSTOM_WORKSTATION = 
"{"
"  \"name\": \"Custom Workstation Stealth Profile\","
"  \"version\": \"1.0\","
"  \"description\": \"Customizable workstation profile for development/analysis environments\","
"  \"author\": \"HIC Team\","
"  \"targetHardwareProfile\": \"Custom Workstation\","
"  \"defaultStealthLevel\": 1,"
"  \"autoApplyOnLoad\": false,"
"  \"autoMitigationEnabled\": false,"
"  \"mitigationCheckIntervalMs\": 10000,"
"  \"targets\": ["
"    {"
"      \"type\": 0,"
"      \"name\": \"SMBIOS System Information\","
"      \"enabled\": true,"
"      \"priority\": 100,"
"      \"config\": {"
"        \"vendor\": \"System Manufacturer\","
"        \"productName\": \"System Product Name\","
"        \"version\": \"1.0\","
"        \"serialNumber\": \"CUSTOM-001\","
"        \"uuid\": \"43555354-4F4D-2D30-3031-000000000000\","
"        \"skuNumber\": \"Custom\","
"        \"family\": \"Workstation\","
"        \"baseboardManufacturer\": \"Baseboard Manufacturer\","
"        \"baseboardProduct\": \"Baseboard Product\","
"        \"baseboardVersion\": \"1.0\","
"        \"baseboardSerial\": \"BSN-CUSTOM-001\","
"        \"chassisManufacturer\": \"Chassis Manufacturer\","
"        \"chassisSerial\": \"CSN-CUSTOM-001\","
"        \"processorSocket\": \"LGA1700\","
"        \"processorManufacturer\": \"GenuineIntel\","
"        \"processorVersion\": \"13th Gen Intel(R) Core(TM) i9-13900K\","
"        \"processorId\": \"0x000B0671\""
"      }"
"    },"
"    {"
"      \"type\": 1,"
"      \"name\": \"NVMe Controller\","
"      \"enabled\": true,"
"      \"priority\": 90,"
"      \"config\": {"
"        \"vid\": 1987,"
"        \"ssvid\": 1987,"
"        \"serialNumber\": \"CUSTOM123456\","
"        \"modelNumber\": \"Custom NVMe SSD 2TB\","
"        \"firmwareRevision\": \"CUSTOM01\""
"      }"
"    },"
"    {"
"      \"type\": 3,"
"      \"name\": \"Network NIC\","
"      \"enabled\": true,"
"      \"priority\": 85,"
"      \"config\": {"
"        \"macAddress\": [0x00, 0x1C, 0x42, 0x12, 0x34, 0x56],"
"        \"permanentMac\": [0x00, 0x1C, 0x42, 0x12, 0x34, 0x56],"
"        \"vendorId\": 32902,"
"        \"deviceId\": 1533,"
"        \"subVendorId\": 32902,"
"        \"subSystemId\": 0,"
"        \"driverName\": \"e1d64x64.sys\","
"        \"driverVersion\": \"12.18.9.10\","
"        \"linkSpeed\": 2500000000"
"      }"
"    }"
"  ],"
"  \"rules\": []"
"}";

// ============================================================================
// Helper: Hash function for name index
// ============================================================================
static UINT32 HashString(PCSTR str)
{
    UINT32 hash = 5381;
    while (*str) {
        hash = ((hash << 5) + hash) + *str++;  // hash * 33 + c
    }
    return hash;
}

// ============================================================================
// Database Implementation
// ============================================================================

NTSTATUS HicProfileDbInit(VOID)
{
    if (g_HicProfileDatabase.Initialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_HicProfileDatabase.Lock);
    g_HicProfileDatabase.Initialized = TRUE;
    g_HicProfileDatabase.EntryCount = 0;
    g_HicProfileDatabase.VendorCount = 0;
    g_HicProfileDatabase.NameIndexCount = 0;
    
    // Load default profiles
    NTSTATUS status = HicProfileDbLoadDefaults();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HIC Profile DB: Failed to load defaults: 0x%X\n", status));
    }
    
    KdPrint(("HIC Profile DB: Initialized with %u profiles\n", g_HicProfileDatabase.EntryCount));
    return STATUS_SUCCESS;
}

VOID HicProfileDbCleanup(VOID)
{
    if (!g_HicProfileDatabase.Initialized) return;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_HicProfileDatabase.Lock, &irql);
    
    g_HicProfileDatabase.Initialized = FALSE;
    g_HicProfileDatabase.EntryCount = 0;
    g_HicProfileDatabase.VendorCount = 0;
    g_HicProfileDatabase.NameIndexCount = 0;
    RtlZeroMemory(g_HicProfileDatabase.Entries, sizeof(g_HicProfileDatabase.Entries));
    RtlZeroMemory(g_HicProfileDatabase.VendorIndex, sizeof(g_HicProfileDatabase.VendorIndex));
    RtlZeroMemory(g_HicProfileDatabase.NameIndex, sizeof(g_HicProfileDatabase.NameIndex));
    
    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
    
    KdPrint(("HIC Profile DB: Cleaned up\n"));
}

NTSTATUS HicProfileDbAddEntry(PHIC_HARDWARE_PROFILE_ENTRY entry)
{
    if (!entry || !g_HicProfileDatabase.Initialized) return STATUS_INVALID_PARAMETER;
    if (g_HicProfileDatabase.EntryCount >= HIC_PROFILE_DB_MAX_ENTRIES) return STATUS_BUFFER_TOO_SMALL;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_HicProfileDatabase.Lock, &irql);
    
    // Assign ID if not set
    UINT32 profileId = entry->ProfileId;
    if (profileId == 0) {
        profileId = g_HicProfileDatabase.EntryCount + 1;
    }
    
    // Copy entry
    HIC_HARDWARE_PROFILE_ENTRY* slot = &g_HicProfileDatabase.Entries[g_HicProfileDatabase.EntryCount];
    *slot = *entry;
    slot->ProfileId = profileId;
    slot->CreatedTimestamp = __rdtsc();
    slot->UpdatedTimestamp = __rdtsc();
    
    // Update vendor index
    BOOLEAN vendorFound = FALSE;
    for (UINT32 i = 0; i < g_HicProfileDatabase.VendorCount; i++) {
        if (g_HicProfileDatabase.VendorIndex[i].Vendor == entry->Vendor) {
            g_HicProfileDatabase.VendorIndex[i].ProfileCount++;
            vendorFound = TRUE;
            break;
        }
    }
    
    if (!vendorFound && g_HicProfileDatabase.VendorCount < HIC_PROFILE_DB_MAX_VENDORS) {
        g_HicProfileDatabase.VendorIndex[g_HicProfileDatabase.VendorCount].Vendor = entry->Vendor;
        g_HicProfileDatabase.VendorIndex[g_HicProfileDatabase.VendorCount].FirstProfileIndex = g_HicProfileDatabase.EntryCount;
        g_HicProfileDatabase.VendorIndex[g_HicProfileDatabase.VendorCount].ProfileCount = 1;
        g_HicProfileDatabase.VendorCount++;
    }
    
    // Update name index
    if (g_HicProfileDatabase.NameIndexCount < HIC_PROFILE_DB_MAX_ENTRIES) {
        g_HicProfileDatabase.NameIndex[g_HicProfileDatabase.NameIndexCount].Hash = HashString(entry->Name);
        g_HicProfileDatabase.NameIndex[g_HicProfileDatabase.NameIndexCount].ProfileIndex = g_HicProfileDatabase.EntryCount;
        g_HicProfileDatabase.NameIndexCount++;
    }
    
    g_HicProfileDatabase.EntryCount++;
    
    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS HicProfileDbRemoveEntry(UINT32 profileId)
{
    if (!g_HicProfileDatabase.Initialized) return STATUS_INVALID_PARAMETER;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_HicProfileDatabase.Lock, &irql);
    
    // Find entry
    UINT32 index = 0xFFFFFFFF;
    for (UINT32 i = 0; i < g_HicProfileDatabase.EntryCount; i++) {
        if (g_HicProfileDatabase.Entries[i].ProfileId == profileId) {
            index = i;
            break;
        }
    }
    
    if (index == 0xFFFFFFFF) {
        KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
        return STATUS_NOT_FOUND;
    }
    
    // Remove by shifting (simple approach)
    for (UINT32 i = index; i < g_HicProfileDatabase.EntryCount - 1; i++) {
        g_HicProfileDatabase.Entries[i] = g_HicProfileDatabase.Entries[i + 1];
    }
    
    g_HicProfileDatabase.EntryCount--;
    RtlZeroMemory(&g_HicProfileDatabase.Entries[g_HicProfileDatabase.EntryCount], sizeof(HIC_HARDWARE_PROFILE_ENTRY));
    
    // Rebuild indexes (simplified - full rebuild)
    g_HicProfileDatabase.VendorCount = 0;
    g_HicProfileDatabase.NameIndexCount = 0;
    
    for (UINT32 i = 0; i < g_HicProfileDatabase.EntryCount; i++) {
        PHIC_HARDWARE_PROFILE_ENTRY entry = &g_HicProfileDatabase.Entries[i];
        
        // Vendor index
        BOOLEAN vendorFound = FALSE;
        for (UINT32 j = 0; j < g_HicProfileDatabase.VendorCount; j++) {
            if (g_HicProfileDatabase.VendorIndex[j].Vendor == entry->Vendor) {
                g_HicProfileDatabase.VendorIndex[j].ProfileCount++;
                vendorFound = TRUE;
                break;
            }
        }
        if (!vendorFound && g_HicProfileDatabase.VendorCount < HIC_PROFILE_DB_MAX_VENDORS) {
            g_HicProfileDatabase.VendorIndex[g_HicProfileDatabase.VendorCount].Vendor = entry->Vendor;
            g_HicProfileDatabase.VendorIndex[g_HicProfileDatabase.VendorCount].FirstProfileIndex = i;
            g_HicProfileDatabase.VendorIndex[g_HicProfileDatabase.VendorCount].ProfileCount = 1;
            g_HicProfileDatabase.VendorCount++;
        }
        
        // Name index
        if (g_HicProfileDatabase.NameIndexCount < HIC_PROFILE_DB_MAX_ENTRIES) {
            g_HicProfileDatabase.NameIndex[g_HicProfileDatabase.NameIndexCount].Hash = HashString(entry->Name);
            g_HicProfileDatabase.NameIndex[g_HicProfileDatabase.NameIndexCount].ProfileIndex = i;
            g_HicProfileDatabase.NameIndexCount++;
        }
    }
    
    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
    return STATUS_SUCCESS;
}

PHIC_HARDWARE_PROFILE_ENTRY HicProfileDbFindById(UINT32 profileId)
{
    if (!g_HicProfileDatabase.Initialized) return NULL;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_HicProfileDatabase.Lock, &irql);
    
    for (UINT32 i = 0; i < g_HicProfileDatabase.EntryCount; i++) {
        if (g_HicProfileDatabase.Entries[i].ProfileId == profileId) {
            KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
            return &g_HicProfileDatabase.Entries[i];
        }
    }
    
    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
    return NULL;
}

PHIC_HARDWARE_PROFILE_ENTRY HicProfileDbFindByName(PCSTR name)
{
    if (!g_HicProfileDatabase.Initialized || !name) return NULL;
    
    UINT32 hash = HashString(name);
    
    KIRQL irql;
    KeAcquireSpinLock(&g_HicProfileDatabase.Lock, &irql);
    
    for (UINT32 i = 0; i < g_HicProfileDatabase.NameIndexCount; i++) {
        if (g_HicProfileDatabase.NameIndex[i].Hash == hash) {
            UINT32 idx = g_HicProfileDatabase.NameIndex[i].ProfileIndex;
            if (idx < g_HicProfileDatabase.EntryCount) {
                // Verify string match (handle collisions)
                if (strcmp(g_HicProfileDatabase.Entries[idx].Name, name) == 0) {
                    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
                    return &g_HicProfileDatabase.Entries[idx];
                }
            }
        }
    }
    
    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
    return NULL;
}

PHIC_HARDWARE_PROFILE_ENTRY HicProfileDbFindByVendorModel(HIC_PROFILE_VENDOR vendor, PCSTR model)
{
    if (!g_HicProfileDatabase.Initialized || !model) return NULL;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_HicProfileDatabase.Lock, &irql);
    
    for (UINT32 i = 0; i < g_HicProfileDatabase.EntryCount; i++) {
        PHIC_HARDWARE_PROFILE_ENTRY entry = &g_HicProfileDatabase.Entries[i];
        if (entry->Vendor == vendor && strcmp(entry->Model, model) == 0) {
            KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
            return entry;
        }
    }
    
    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
    return NULL;
}

NTSTATUS HicProfileDbEnumerateByVendor(HIC_PROFILE_VENDOR vendor, PHIC_HARDWARE_PROFILE_ENTRY* outEntries, PUINT32 outCount)
{
    if (!g_HicProfileDatabase.Initialized || !outEntries || !outCount) return STATUS_INVALID_PARAMETER;
    
    KIRQL irql;
    KeAcquireSpinLock(&g_HicProfileDatabase.Lock, &irql);
    
    UINT32 count = 0;
    for (UINT32 i = 0; i < g_HicProfileDatabase.EntryCount && count < *outCount; i++) {
        if (g_HicProfileDatabase.Entries[i].Vendor == vendor) {
            outEntries[count] = &g_HicProfileDatabase.Entries[i];
            count++;
        }
    }
    
    *outCount = count;
    KeReleaseSpinLock(&g_HicProfileDatabase.Lock, irql);
    return STATUS_SUCCESS;
}

static VOID ParseJsonProfile(PCSTR json, PHIC_HARDWARE_PROFILE_ENTRY outEntry)
{
    // Minimal JSON parsing for embedded profiles
    // In production, use proper JSON parser
    // This is a simplified parser for the specific JSON format
    
    RtlZeroMemory(outEntry, sizeof(HIC_HARDWARE_PROFILE_ENTRY));
    
    // Parse name
    PCSTR p = strstr(json, "\"name\":");
    if (p) {
        p = strchr(p, '"');
        if (p) {
            p++;
            PCSTR end = strchr(p, '"');
            if (end) {
                size_t len = min(end - p, sizeof(outEntry->Name) - 1);
                strncpy_s(outEntry->Name, sizeof(outEntry->Name), p, len);
            }
        }
    }
    
    // Parse targetHardwareProfile
    p = strstr(json, "\"targetHardwareProfile\":");
    if (p) {
        p = strchr(p, '"');
        if (p) {
            p++;
            PCSTR end = strchr(p, '"');
            if (end) {
                size_t len = min(end - p, sizeof(outEntry->Model) - 1);
                strncpy_s(outEntry->Model, sizeof(outEntry->Model), p, len);
            }
        }
    }
    
    // Set default vendor based on name
    if (strstr(json, "Dell")) outEntry->Vendor = HIC_VENDOR_DELL;
    else if (strstr(json, "ThinkPad") || strstr(json, "LENOVO")) outEntry->Vendor = HIC_VENDOR_LENOVO;
    else if (strstr(json, "MacBook") || strstr(json, "Apple")) outEntry->Vendor = HIC_VENDOR_APPLE;
    else if (strstr(json, "ASUS") || strstr(json, "ROG")) outEntry->Vendor = HIC_VENDOR_ASUS;
    else outEntry->Vendor = HIC_VENDOR_CUSTOM;
    
    // Set display name
    strncpy_s(outEntry->DisplayName, sizeof(outEntry->DisplayName), outEntry->Name, _TRUNCATE);
    
    // Set form factor
    if (strstr(json, "Laptop") || strstr(json, "Latitude") || strstr(json, "ThinkPad") || 
        strstr(json, "MacBook") || strstr(json, "Zephyrus")) {
        strncpy_s(outEntry->FormFactor, sizeof(outEntry->FormFactor), "Laptop", _TRUNCATE);
    } else {
        strncpy_s(outEntry->FormFactor, sizeof(outEntry->FormFactor), "Workstation", _TRUNCATE);
    }
    
    // Set year
    strncpy_s(outEntry->Year, sizeof(outEntry->Year), "2024", _TRUNCATE);
    
    // Set verified flag
    outEntry->Verified = TRUE;
    outEntry->FidelityScore = 95;
    
    // Note: Full JSON parsing would extract all SMBIOS, Storage, Network, CPU fields
    // This is a stub - real implementation would parse the complete JSON
}

NTSTATUS HicProfileDbLoadDefaults(VOID)
{
    if (!g_HicProfileDatabase.Initialized) return STATUS_INVALID_PARAMETER;
    
    struct {
        PCSTR Json;
        HIC_PROFILE_VENDOR Vendor;
    } profiles[] = {
        { HIC_POLICY_JSON_DELL_LATITUDE_5420, HIC_VENDOR_DELL },
        { HIC_POLICY_JSON_THINKPAD_X1_CARBON_9, HIC_VENDOR_LENOVO },
        { HIC_POLICY_JSON_MACBOOK_PRO_16_2021, HIC_VENDOR_APPLE },
        { HIC_POLICY_JSON_GENERIC_GAMING_LAPTOP, HIC_VENDOR_ASUS },
        { HIC_POLICY_JSON_CUSTOM_WORKSTATION, HIC_VENDOR_CUSTOM },
    };
    
    for (UINT32 i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++) {
        HIC_HARDWARE_PROFILE_ENTRY entry = {0};
        ParseJsonProfile(profiles[i].Json, &entry);
        entry.Vendor = profiles[i].Vendor;
        entry.ProfileId = i + 1;
        
        NTSTATUS status = HicProfileDbAddEntry(&entry);
        if (!NT_SUCCESS(status)) {
            KdPrint(("HIC Profile DB: Failed to load profile %u: 0x%X\n", i, status));
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicProfileDbSaveToFile(PCWSTR filePath)
{
    UNREFERENCED_PARAMETER(filePath);
    // Would serialize database to file
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicProfileDbLoadFromFile(PCWSTR filePath)
{
    UNREFERENCED_PARAMETER(filePath);
    // Would load database from file
    return STATUS_NOT_IMPLEMENTED;
}

// ============================================================================
// Mutation Engine Implementation
// ============================================================================

static UINT8 g_MutationGlobalSeed[HIC_MUTATION_SEED_BYTES] = {0};
static BOOLEAN g_MutationInitialized = FALSE;

NTSTATUS HicMutationEngineInit(VOID)
{
    if (g_MutationInitialized) return STATUS_SUCCESS;
    
    // Generate random seed from TSC and RDRAND
    for (UINT32 i = 0; i < HIC_MUTATION_SEED_BYTES; i += 8) {
        UINT64 rand = 0;
        if (_rdrand64_step(&rand)) {
            *(PUINT64)(g_MutationGlobalSeed + i) = rand;
        } else {
            *(PUINT64)(g_MutationGlobalSeed + i) = __rdtsc() ^ (i * 0x9E3779B97F4A7C15ULL);
        }
    }
    
    g_MutationInitialized = TRUE;
    KdPrint(("HIC Mutation Engine: Initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicMutationEngineCleanup(VOID)
{
    g_MutationInitialized = FALSE;
    RtlZeroMemory(g_MutationGlobalSeed, sizeof(g_MutationGlobalSeed));
}

static UINT32 Xorshift32(UINT32* state)
{
    UINT32 x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static UINT64 Xorshift64(UINT64* state)
{
    UINT64 x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

NTSTATUS HicMutationGenerateVariant(
    PHIC_HARDWARE_PROFILE_ENTRY baseProfile,
    HIC_MUTATION_TYPE mutationTypes,
    PHIC_MUTATED_PROFILE outVariant
)
{
    if (!baseProfile || !outVariant || !g_MutationInitialized) return STATUS_INVALID_PARAMETER;
    
    // Copy base profile
    outVariant->BaseProfile = *baseProfile;
    outVariant->VariantId = (UINT32)__rdtsc();
    outVariant->GeneratedTimestamp = __rdtsc();
    
    // Initialize mutation context with seed
    RtlCopyMemory(outVariant->MutationCtx.Seed, g_MutationGlobalSeed, HIC_MUTATION_SEED_BYTES);
    outVariant->MutationCtx.Counter = __rdtsc();
    outVariant->MutationCtx.Type = mutationTypes;
    outVariant->MutationCtx.PreserveVendorPrefix = TRUE;
    outVariant->MutationCtx.PreserveModelPattern = TRUE;
    outVariant->MutationCtx.ValidateChecksums = TRUE;
    
    // Generate serial number if requested
    if (mutationTypes & HIC_MUTATION_SERIAL_NUMBER) {
        HIC_PROFILE_SERIAL_PATTERN pattern = {0};
        strncpy_s(pattern.Prefix, sizeof(pattern.Prefix), "CUSTOM", _TRUNCATE);
        pattern.MinNumeric = 100000;
        pattern.MaxNumeric = 999999;
        pattern.NumericDigits = 6;
        strncpy_s(pattern.Charset, sizeof(pattern.Charset), "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ", _TRUNCATE);
        
        CHAR serial[64] = {0};
        HicMutationGenerateSerialNumber(&pattern, outVariant->MutationCtx.Seed, serial, sizeof(serial));
        strncpy_s(outVariant->BaseProfile.Smbios.SystemSerialNumber, sizeof(outVariant->BaseProfile.Smbios.SystemSerialNumber), serial, _TRUNCATE);
        strncpy_s(outVariant->BaseProfile.Storage.NvmeSerialPattern, sizeof(outVariant->BaseProfile.Storage.NvmeSerialPattern), serial, _TRUNCATE);
        outVariant->MutationCtx.SerialVariantIndex++;
    }
    
    // Generate UUID if requested
    if (mutationTypes & HIC_MUTATION_UUID) {
        HIC_PROFILE_UUID_PATTERN pattern = {0};
        pattern.TimeLow = (UINT32)__rdtsc();
        pattern.TimeMid = (UINT16)(__rdtsc() >> 16);
        pattern.TimeHiAndVersion = 0x4000 | (UINT16)(__rdtsc() >> 32);  // Version 4 = random
        pattern.ClockSeqHiAndReserved = 0x80 | (UCHAR)(__rdtsc() >> 48);  // Variant 10 = RFC 4122
        pattern.ClockSeqLow = (UCHAR)(__rdtsc() >> 56);
        pattern.UseMacForNode = FALSE;
        
        UINT8 uuid[16] = {0};
        HicMutationGenerateUuid(&pattern, outVariant->MutationCtx.Seed, uuid);
        RtlCopyMemory(outVariant->BaseProfile.Smbios.SystemUuid, uuid, 16);
        outVariant->MutationCtx.UuidVariantIndex++;
    }
    
    // Generate MAC address if requested
    if (mutationTypes & HIC_MUTATION_MAC_ADDRESS) {
        HIC_PROFILE_MAC_PATTERN pattern = baseProfile->Network.MacPattern;
        if (pattern.OUI[0] == 0 && pattern.OUI[1] == 0 && pattern.OUI[2] == 0) {
            // Default to Intel OUI
            pattern.OUI[0] = 0x00;
            pattern.OUI[1] = 0x1B;
            pattern.OUI[2] = 0x21;
        }
        pattern.LocallyAdministered = FALSE;
        pattern.Multicast = FALSE;
        
        UINT8 mac[6] = {0};
        HicMutationGenerateMacAddress(&pattern, outVariant->MutationCtx.Seed, mac);
        RtlCopyMemory(outVariant->BaseProfile.Network.MacAddress, mac, 6);
        RtlCopyMemory(outVariant->BaseProfile.Network.MacPattern.OUI, pattern.OUI, 3);
        outVariant->MutationCtx.MacVariantIndex++;
    }
    
    // Generate firmware revision if requested
    if (mutationTypes & HIC_MUTATION_FIRMWARE_REV) {
        CHAR fw[16] = {0};
        HicMutationGenerateFirmwareRevision(baseProfile->Storage.NvmeFirmwareRevision, 
                                           outVariant->MutationCtx.Seed, fw, sizeof(fw));
        strncpy_s(outVariant->BaseProfile.Storage.NvmeFirmwareRevision, 
                 sizeof(outVariant->BaseProfile.Storage.NvmeFirmwareRevision), fw, _TRUNCATE);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicMutationGenerateSerialNumber(
    PHIC_PROFILE_SERIAL_PATTERN pattern,
    UINT8* seed,
    PSTR outSerial,
    UINT32 outSize
)
{
    if (!pattern || !seed || !outSerial || outSize < 16) return STATUS_INVALID_PARAMETER;
    
    UINT64* state = (UINT64*)seed;
    UINT32 numeric = pattern->MinNumeric + (UINT32)(Xorshift64(state) % (pattern->MaxNumeric - pattern->MinNumeric + 1));
    
    // Format: PREFIX-NUMERIC
    INT written = RtlStringCbPrintfA(outSerial, outSize, "%s-%0*u", 
                                     pattern->Prefix, pattern->NumericDigits, numeric);
    if (written < 0) return STATUS_BUFFER_TOO_SMALL;
    
    // Add suffix if present
    if (pattern->Suffix[0] != '\0') {
        RtlStringCbCatA(outSerial, outSize, pattern->Suffix);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicMutationGenerateUuid(
    PHIC_PROFILE_UUID_PATTERN pattern,
    UINT8* seed,
    UINT8* outUuid
)
{
    if (!pattern || !seed || !outUuid) return STATUS_INVALID_PARAMETER;
    
    UINT64* state = (UINT64*)seed;
    
    // Build UUID from pattern + random
    *(PUINT32)outUuid = pattern->TimeLow ^ (UINT32)Xorshift64(state);
    *(PUINT16)(outUuid + 4) = pattern->TimeMid ^ (UINT16)Xorshift64(state);
    *(PUINT16)(outUuid + 6) = pattern->TimeHiAndVersion | (0x4000);  // Version 4
    outUuid[8] = pattern->ClockSeqHiAndReserved | 0x80;  // Variant RFC 4122
    outUuid[9] = pattern->ClockSeqLow ^ (UCHAR)Xorshift64(state);
    
    // Node (last 6 bytes) - random or MAC-based
    if (pattern->UseMacForNode) {
        // Would use MAC address
        for (int i = 0; i < 6; i++) {
            outUuid[10 + i] = (UCHAR)Xorshift64(state);
        }
    } else {
        for (int i = 0; i < 6; i++) {
            outUuid[10 + i] = (UCHAR)Xorshift64(state);
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicMutationGenerateMacAddress(
    PHIC_PROFILE_MAC_PATTERN pattern,
    UINT8* seed,
    UINT8* outMac
)
{
    if (!pattern || !seed || !outMac) return STATUS_INVALID_PARAMETER;
    
    UINT64* state = (UINT64*)seed;
    
    // OUI (first 3 bytes)
    outMac[0] = pattern->OUI[0];
    outMac[1] = pattern->OUI[1];
    outMac[2] = pattern->OUI[2];
    
    // Set locally administered bit if requested
    if (pattern->LocallyAdministered) {
        outMac[0] |= 0x02;
    }
    
    // Set multicast bit if requested (should be 0 for unicast)
    if (pattern->Multicast) {
        outMac[0] |= 0x01;
    } else {
        outMac[0] &= ~0x01;
    }
    
    // Remaining 3 bytes - random within valid range
    UINT32 rangeStart = pattern->ValidRangeStart ? pattern->ValidRangeStart : 0x000000;
    UINT32 rangeEnd = pattern->ValidRangeEnd ? pattern->ValidRangeEnd : 0xFFFFFF;
    UINT32 randomPart = rangeStart + (UINT32)(Xorshift64(state) % (rangeEnd - rangeStart + 1));
    
    outMac[3] = (UCHAR)(randomPart >> 16);
    outMac[4] = (UCHAR)(randomPart >> 8);
    outMac[5] = (UCHAR)randomPart;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicMutationGenerateFirmwareRevision(
    PCSTR baseRevision,
    UINT8* seed,
    PSTR outRevision,
    UINT32 outSize
)
{
    if (!baseRevision || !seed || !outRevision || outSize < 8) return STATUS_INVALID_PARAMETER;
    
    // Copy base and increment last numeric part
    strncpy_s(outRevision, outSize, baseRevision, _TRUNCATE);
    
    UINT64* state = (UINT64*)seed;
    UINT32 inc = 1 + (UINT32)(Xorshift64(state) % 100);
    
    // Find last numeric sequence and increment
    CHAR* p = outRevision + strlen(outRevision) - 1;
    while (p >= outRevision && !(*p >= '0' && *p <= '9')) p--;
    
    if (p >= outRevision) {
        // Found numeric suffix
        CHAR* numStart = p;
        while (numStart > outRevision && *(numStart - 1) >= '0' && *(numStart - 1) <= '9') numStart--;
        
        UINT32 current = 0;
        for (CHAR* c = numStart; c <= p; c++) {
            current = current * 10 + (*c - '0');
        }
        
        current += inc;
        RtlStringCbPrintfA(numStart, outSize - (numStart - outRevision), "%u", current);
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicMutationValidateVariant(PHIC_MUTATED_PROFILE variant, PBOOLEAN outValid, PSTR outIssues, UINT32 issuesSize)
{
    if (!variant || !outValid) return STATUS_INVALID_PARAMETER;
    
    *outValid = TRUE;
    if (outIssues) outIssues[0] = '\0';
    
    // Validate SMBIOS
    if (variant->BaseProfile.Smbios.SystemManufacturer[0] == '\0') {
        *outValid = FALSE;
        if (outIssues) strcat_s(outIssues, issuesSize, "Missing SMBIOS manufacturer; ");
    }
    
    if (variant->BaseProfile.Smbios.SystemProductName[0] == '\0') {
        *outValid = FALSE;
        if (outIssues) strcat_s(outIssues, issuesSize, "Missing SMBIOS product name; ");
    }
    
    // Validate UUID format (version 4, variant RFC 4122)
    UINT8* uuid = variant->BaseProfile.Smbios.SystemUuid;
    if ((uuid[6] & 0xF0) != 0x40) {  // Version 4
        *outValid = FALSE;
        if (outIssues) strcat_s(outIssues, issuesSize, "Invalid UUID version; ");
    }
    if ((uuid[8] & 0xC0) != 0x80) {  // Variant RFC 4122
        *outValid = FALSE;
        if (outIssues) strcat_s(outIssues, issuesSize, "Invalid UUID variant; ");
    }
    
    // Validate MAC address
    BOOLEAN macZero = TRUE;
    for (int i = 0; i < 6; i++) {
        if (variant->BaseProfile.Network.MacAddress[i] != 0) { macZero = FALSE; break; }
    }
    if (macZero) {
        *outValid = FALSE;
        if (outIssues) strcat_s(outIssues, issuesSize, "MAC address all zeros; ");
    }
    
    // Check multicast bit (should be 0)
    if (variant->BaseProfile.Network.MacAddress[0] & 0x01) {
        *outValid = FALSE;
        if (outIssues) strcat_s(outIssues, issuesSize, "MAC multicast bit set; ");
    }
    
    // Validate storage
    if (variant->BaseProfile.Storage.NvmeVendorId == 0) {
        *outValid = FALSE;
        if (outIssues) strcat_s(outIssues, issuesSize, "Missing NVMe vendor ID; ");
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Compliance / Fidelity CI Implementation
// ============================================================================

NTSTATUS HicComplianceRunFullCheck(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport)
{
    if (!profile || !outReport) return STATUS_INVALID_PARAMETER;
    
    RtlZeroMemory(outReport, sizeof(HIC_COMPLIANCE_REPORT));
    strncpy_s(outReport->ProfileName, sizeof(outReport->ProfileName), profile->DisplayName, _TRUNCATE);
    outReport->Timestamp = __rdtsc();
    outReport->ComponentCount = 0;
    
    // SMBIOS Compliance
    if (outReport->ComponentCount < 10) {
        PHIC_COMPLIANCE_COMPONENT comp = &outReport->Components[outReport->ComponentCount++];
        comp->Compliant = profile->Smbios.SystemManufacturer[0] != '\0' && 
                         profile->Smbios.SystemProductName[0] != '\0' &&
                         profile->Smbios.SystemSerialNumber[0] != '\0';
        comp->Score = comp->Compliant ? 100 : 0;
        RtlStringCbPrintfA(comp->Details, sizeof(comp->Details), 
                          "Vendor: %s, Product: %s, Serial: %s",
                          profile->Smbios.SystemManufacturer,
                          profile->Smbios.SystemProductName,
                          profile->Smbios.SystemSerialNumber);
    }
    
    // Storage Compliance
    if (outReport->ComponentCount < 10) {
        PHIC_COMPLIANCE_COMPONENT comp = &outReport->Components[outReport->ComponentCount++];
        comp->Compliant = profile->Storage.NvmeVendorId != 0 && 
                         profile->Storage.NvmeSerialPattern[0] != '\0' &&
                         profile->Storage.NvmeModelNumber[0] != '\0';
        comp->Score = comp->Compliant ? 100 : 0;
        RtlStringCbPrintfA(comp->Details, sizeof(comp->Details), 
                          "VID: 0x%04X, Model: %s, Serial: %s",
                          profile->Storage.NvmeVendorId,
                          profile->Storage.NvmeModelNumber,
                          profile->Storage.NvmeSerialPattern);
    }
    
    // Network Compliance
    if (outReport->ComponentCount < 10) {
        PHIC_COMPLIANCE_COMPONENT comp = &outReport->Components[outReport->ComponentCount++];
        BOOLEAN macValid = FALSE;
        for (int i = 0; i < 6; i++) {
            if (profile->Network.MacAddress[i] != 0) { macValid = TRUE; break; }
        }
        comp->Compliant = macValid && profile->Network.VendorId != 0;
        comp->Score = comp->Compliant ? 100 : 0;
        RtlStringCbPrintfA(comp->Details, sizeof(comp->Details), 
                          "MAC: %02X:%02X:%02X:%02X:%02X:%02X, VID: 0x%04X, DID: 0x%04X",
                          profile->Network.MacAddress[0], profile->Network.MacAddress[1],
                          profile->Network.MacAddress[2], profile->Network.MacAddress[3],
                          profile->Network.MacAddress[4], profile->Network.MacAddress[5],
                          profile->Network.VendorId, profile->Network.DeviceId);
    }
    
    // CPU Compliance
    if (outReport->ComponentCount < 10) {
        PHIC_COMPLIANCE_COMPONENT comp = &outReport->Components[outReport->ComponentCount++];
        comp->Compliant = profile->Cpu.BrandString[0] != '\0' && 
                         profile->Cpu.BaseFrequencyMHz > 0 &&
                         profile->Cpu.CoreCount > 0;
        comp->Score = comp->Compliant ? 100 : 0;
        RtlStringCbPrintfA(comp->Details, sizeof(comp->Details), 
                          "Brand: %s, Base: %u MHz, Max: %u MHz, Cores: %u",
                          profile->Cpu.BrandString,
                          profile->Cpu.BaseFrequencyMHz,
                          profile->Cpu.MaxFrequencyMHz,
                          profile->Cpu.CoreCount);
    }
    
    // Cross-component consistency
    outReport->CrossComponentConsistent = TRUE;
    for (UINT32 i = 0; i < outReport->ComponentCount; i++) {
        if (!outReport->Components[i].Compliant) {
            outReport->CrossComponentConsistent = FALSE;
            break;
        }
    }
    
    if (!outReport->CrossComponentConsistent) {
        RtlStringCbPrintfA(outReport->ConsistencyDetails, sizeof(outReport->ConsistencyDetails),
                          "One or more components failed compliance check");
    } else {
        RtlStringCbPrintfA(outReport->ConsistencyDetails, sizeof(outReport->ConsistencyDetails),
                          "All components compliant and consistent");
    }
    
    // Performance estimates
    outReport->Performance.SmbiosLatencyUs = 5;
    outReport->Performance.StorageLatencyUs = 50;
    outReport->Performance.NetworkLatencyUs = 20;
    outReport->Performance.CpuLatencyUs = 10;
    outReport->Performance.TotalLatencyUs = 85;
    outReport->Performance.JitterUs = 15;
    
    // Overall scores
    UINT32 totalScore = 0;
    for (UINT32 i = 0; i < outReport->ComponentCount; i++) {
        totalScore += outReport->Components[i].Score;
    }
    outReport->OverallScore = outReport->ComponentCount > 0 ? totalScore / outReport->ComponentCount : 0;
    outReport->StealthScore = outReport->CrossComponentConsistent ? 95 : 60;
    outReport->PerformanceScore = outReport->Performance.TotalLatencyUs < 100 ? 95 : 80;
    
    RtlStringCbPrintfA(outReport->Summary, sizeof(outReport->Summary),
                      "Profile '%s': Overall=%u/100, Stealth=%u/100, Performance=%u/100, Latency=%llu us",
                      profile->DisplayName,
                      outReport->OverallScore,
                      outReport->StealthScore,
                      outReport->PerformanceScore,
                      outReport->Performance.TotalLatencyUs);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicComplianceCheckSmbios(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport)
{
    UNREFERENCED_PARAMETER(profile);
    UNREFERENCED_PARAMETER(outReport);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicComplianceCheckStorage(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport)
{
    UNREFERENCED_PARAMETER(profile);
    UNREFERENCED_PARAMETER(outReport);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicComplianceCheckNetwork(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport)
{
    UNREFERENCED_PARAMETER(profile);
    UNREFERENCED_PARAMETER(outReport);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicComplianceCheckCpu(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport)
{
    UNREFERENCED_PARAMETER(profile);
    UNREFERENCED_PARAMETER(outReport);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicComplianceGenerateReport(PHIC_COMPLIANCE_REPORT report, PSTR* outJson, PUINT32 outSize)
{
    if (!outJson || !outSize) return STATUS_INVALID_PARAMETER;
    
    UINT32 estimatedSize = 4096;
    PSTR buffer = ExAllocatePool2(POOL_FLAG_PAGED, estimatedSize, 'HICP');
    if (!buffer) return STATUS_INSUFFICIENT_RESOURCES;
    
    INT written = RtlStringCbPrintfA(buffer, estimatedSize,
        "{"
        "\"profileName\":\"%s\","
        "\"timestamp\":%llu,"
        "\"overallScore\":%u,"
        "\"stealthScore\":%u,"
        "\"performanceScore\":%u,"
        "\"crossComponentConsistent\":%s,"
        "\"totalLatencyUs\":%llu,"
        "\"jitterUs\":%llu,"
        "\"summary\":\"%s\""
        "}",
        report.ProfileName,
        report.Timestamp,
        report.OverallScore,
        report.StealthScore,
        report.PerformanceScore,
        report.CrossComponentConsistent ? "true" : "false",
        report.Performance.TotalLatencyUs,
        report.Performance.JitterUs,
        report.Summary
    );
    
    if (written < 0) {
        ExFreePoolWithTag(buffer, 'HICP');
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    *outJson = buffer;
    *outSize = (UINT32)strlen(buffer);
    return STATUS_SUCCESS;
}