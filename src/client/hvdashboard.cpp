// ============================================================================
// hvdashboard.cpp — Real-Time Telemetry Dashboard for HvCore (P5d)
// ============================================================================
#include "hvcontrol.h"
#include <windows.h>
#include <stdio.h>
#include <conio.h>
#include <time.h>

// ============================================================================
// Dashboard Configuration
// ============================================================================
#define DASHBOARD_REFRESH_MS 1000
#define DASHBOARD_WIDTH 120
#define DASHBOARD_HEIGHT 40

// ============================================================================
// Color Helpers
// ============================================================================
void SetColor(WORD color) {
    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    SetConsoleTextAttribute(hConsole, color);
}

#define COLOR_DEFAULT  0x07
#define COLOR_RED      0x0C
#define COLOR_GREEN    0x0A
#define COLOR_YELLOW   0x0E
#define COLOR_CYAN     0x0B
#define COLOR_MAGENTA  0x0D
#define COLOR_WHITE    0x0F

void ClearScreen() {
    COORD coord = {0, 0};
    DWORD written;
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi);
    FillConsoleOutputCharacter(GetStdHandle(STD_OUTPUT_HANDLE), ' ',
                               csbi.dwSize.X * csbi.dwSize.Y, coord, &written);
    FillConsoleOutputAttribute(GetStdHandle(STD_OUTPUT_HANDLE), COLOR_DEFAULT,
                               csbi.dwSize.X * csbi.dwSize.Y, coord, &written);
    SetConsoleCursorPosition(GetStdHandle(STD_OUTPUT_HANDLE), coord);
}

void PrintHeader(const char* title) {
    SetColor(COLOR_CYAN);
    printf("╔");
    for (int i = 0; i < DASHBOARD_WIDTH - 2; i++) printf("═");
    printf("╗\n");
    
    printf("║ %-*s ║\n", DASHBOARD_WIDTH - 4, title);
    
    printf("╠");
    for (int i = 0; i < DASHBOARD_WIDTH - 2; i++) printf("═");
    printf("╣\n");
    SetColor(COLOR_DEFAULT);
}

void PrintFooter() {
    SetColor(COLOR_CYAN);
    printf("╠");
    for (int i = 0; i < DASHBOARD_WIDTH - 2; i++) printf("═");
    printf("╣\n");
    SetColor(COLOR_YELLOW);
    printf("║ [Q] Quit  [R] Reset Telemetry  [S] Stealth Toggle  [T] Thresholds  [P] Profiles ║\n");
    SetColor(COLOR_CYAN);
    printf("╚");
    for (int i = 0; i < DASHBOARD_WIDTH - 2; i++) printf("═");
    printf("╝\n");
    SetColor(COLOR_DEFAULT);
}

void PrintBar(double value, double max, int width, WORD colorLow, WORD colorHigh) {
    int filled = (int)((value / max) * width);
    if (filled > width) filled = width;
    
    SetColor(value > max * 0.8 ? colorHigh : colorLow);
    for (int i = 0; i < filled; i++) printf("█");
    SetColor(COLOR_DEFAULT);
    for (int i = filled; i < width; i++) printf("░");
}

void PrintSection(const char* name, WORD color) {
    SetColor(color);
    printf("\n┌─ %s ", name);
    for (int i = strlen(name); i < 40; i++) printf("─");
    printf("┐\n");
    SetColor(COLOR_DEFAULT);
}

void PrintKV(const char* key, const char* value, WORD keyColor, WORD valColor) {
    SetColor(keyColor);
    printf("  │ %-30s: ", key);
    SetColor(valColor);
    printf("%s\n", value);
    SetColor(COLOR_DEFAULT);
}

void PrintKVD(const char* key, double value, const char* unit, WORD keyColor, WORD valColor) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%.2f %s", value, unit);
    PrintKV(key, buf, keyColor, valColor);
}

void PrintKVU(const char* key, uint64_t value, WORD keyColor, WORD valColor) {
    char buf[64];
    if (value > 1000000) {
        snprintf(buf, sizeof(buf), "%.2fM", value / 1000000.0);
    } else if (value > 1000) {
        snprintf(buf, sizeof(buf), "%.2fK", value / 1000.0);
    } else {
        snprintf(buf, sizeof(buf), "%llu", value);
    }
    PrintKV(key, buf, keyColor, valColor);
}

void PrintKVI(const char* key, int64_t value, WORD keyColor, WORD valColor) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%lld", value);
    PrintKV(key, buf, keyColor, valColor);
}

// ============================================================================
// Dashboard State
// ============================================================================
HvControl::Telemetry g_telemetry;
HvControl::Controller g_controller;
bool g_running = true;
bool g_paused = false;

// ============================================================================
// Main Dashboard Loop
// ============================================================================
int main(int argc, char* argv[]) {
    printf("Initializing HvCore Control Plane...\n");
    
    if (!g_controller.Initialize()) {
        printf("Failed to initialize: %s\n", HvcGetLastError());
        return 1;
    }
    
    printf("Connected to HvCore. Press any key to start dashboard...\n");
    _getch();
    
    // Start hypervisor if not running
    g_controller.Start();
    
    // Enable discovery
    g_controller.StartDiscovery();
    
    // Set default thresholds
    HVC_STRESS_THRESHOLDS thresholds = {
        .MaxVmExitsPerSecond = 50000,
        .MaxVmInstructionLatencyUs = 50.0,
        .MaxEptViolationLatencyUs = 100.0,
        .MaxNestedEntryLatencyUs = 100.0,
        .MaxTscDriftCycles = 1000000,
        .AutoDisableOnThreshold = TRUE
    };
    g_controller.SetThresholds(thresholds);
    
    // Main loop
    while (g_running) {
        if (!g_paused) {
            ClearScreen();
            
            // Refresh telemetry
            g_telemetry.Refresh();
            g_telemetry.RefreshNested();
            
            // ===== HEADER =====
            time_t now = time(NULL);
            char timeStr[64];
            strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", localtime(&now));
            
            char header[256];
            snprintf(header, sizeof(header), "HvCore P5d Telemetry Dashboard  |  %s  |  PID: %u", timeStr, GetCurrentProcessId());
            PrintHeader(header);
            
            // ===== SYSTEM STATUS =====
            PrintSection("SYSTEM STATUS", COLOR_GREEN);
            
            char statusBuf[256];
            snprintf(statusBuf, sizeof(statusBuf), "%s | Thresholds: %s",
                     g_telemetry.IsOverThreshold() ? "OVER THRESHOLD" : "NORMAL",
                     g_telemetry.m_telemetry.OverThreshold ? "ACTIVE" : "OK");
            
            PrintKV("State", g_telemetry.IsOverThreshold() ? "⚠ OVER LIMITS" : "✓ NORMAL",
                    COLOR_YELLOW, g_telemetry.IsOverThreshold() ? COLOR_RED : COLOR_GREEN);
            PrintKV("Stealth Mode", "Active", COLOR_CYAN, COLOR_GREEN);
            PrintKV("Threshold Violations", "", COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("", g_telemetry.m_telemetry.ThresholdViolations, COLOR_YELLOW, COLOR_WHITE);
            
            // ===== VM-EXIT METRICS =====
            PrintSection("VM-EXIT METRICS", COLOR_CYAN);
            
            double exitRate = g_telemetry.GetVmExitRate();
            PrintKVD("VM-Exits/sec", exitRate, "/s", COLOR_YELLOW, 
                     exitRate > 40000 ? COLOR_RED : COLOR_GREEN);
            PrintBar(exitRate, 50000, 40, COLOR_GREEN, COLOR_RED);
            printf("\n");
            
            PrintKVD("VMX Instr Avg Latency", g_telemetry.GetVmInstrAvgUs(), "µs", COLOR_YELLOW,
                     g_telemetry.GetVmInstrAvgUs() > 40 ? COLOR_RED : COLOR_GREEN);
            PrintBar(g_telemetry.GetVmInstrAvgUs(), 50, 40, COLOR_GREEN, COLOR_RED);
            printf("\n");
            
            PrintKVD("VMX Instr Max Latency", g_telemetry.m_telemetry.VmInstructionMaxUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("VMX Instr Min Latency", g_telemetry.m_telemetry.VmInstructionMinUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            
            // ===== EPT VIOLATIONS =====
            PrintSection("EPT VIOLATIONS", COLOR_MAGENTA);
            
            PrintKVD("EPT Viol Avg Latency", g_telemetry.GetEptViolationAvgUs(), "µs", COLOR_YELLOW,
                     g_telemetry.GetEptViolationAvgUs() > 80 ? COLOR_RED : COLOR_GREEN);
            PrintBar(g_telemetry.GetEptViolationAvgUs(), 100, 40, COLOR_GREEN, COLOR_RED);
            printf("\n");
            
            PrintKVD("EPT Viol Max Latency", g_telemetry.m_telemetry.EptViolationMaxUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("EPT Sync Operations", g_telemetry.m_nestedTelemetry.EptSyncOperations, COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("EPT Sync Failures", g_telemetry.m_nestedTelemetry.EptSyncFailures, COLOR_YELLOW, 
                     g_telemetry.m_nestedTelemetry.EptSyncFailures > 0 ? COLOR_RED : COLOR_GREEN);
            PrintKVU("EPT Recursion Blocks", g_telemetry.m_nestedTelemetry.EptRecursionBlocks, COLOR_YELLOW,
                     g_telemetry.m_nestedTelemetry.EptRecursionBlocks > 0 ? COLOR_RED : COLOR_GREEN);
            
            // ===== NESTED VIRTUALIZATION =====
            PrintSection("NESTED VIRTUALIZATION (L0→L1)", COLOR_CYAN);
            
            PrintKVD("Nested Entry Avg", g_telemetry.m_nestedTelemetry.NestedEntryAvgUs, "µs", COLOR_YELLOW,
                     g_telemetry.m_nestedTelemetry.NestedEntryAvgUs > 80 ? COLOR_RED : COLOR_GREEN);
            PrintBar(g_telemetry.m_nestedTelemetry.NestedEntryAvgUs, 100, 40, COLOR_GREEN, COLOR_RED);
            printf("\n");
            
            PrintKVD("Nested Entry Max", g_telemetry.m_nestedTelemetry.NestedEntryMaxUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("Nested Exit Avg", g_telemetry.m_nestedTelemetry.NestedExitAvgUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("Nested Exit Max", g_telemetry.m_nestedTelemetry.NestedExitMaxUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("Nested Entries", g_telemetry.m_nestedTelemetry.NestedEntryCount, COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("Nested Exits", g_telemetry.m_nestedTelemetry.NestedExitCount, COLOR_YELLOW, COLOR_WHITE);
            
            // ===== TSC DRIFT =====
            PrintSection("TSC DRIFT MONITORING", COLOR_MAGENTA);
            
            int64_t drift = g_telemetry.GetTscDrift();
            PrintKVI("Current Drift", drift, COLOR_YELLOW,
                     llabs(drift) > 500000 ? COLOR_RED : COLOR_GREEN);
            PrintBar((double)llabs(drift), 1000000, 40, COLOR_GREEN, COLOR_RED);
            printf("\n");
            
            PrintKVI("Max Drift", g_telemetry.m_nestedTelemetry.MaxTscDrift, COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("Drift Corrections", g_telemetry.m_nestedTelemetry.DriftCorrections, COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("Long-term Avg Exit", g_telemetry.m_nestedTelemetry.LongTermExitAvgUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            
            // ===== HARDWARE INTERCEPTS =====
            PrintSection("HARDWARE INTERCEPTS", COLOR_GREEN);
            
            PrintKVU("Shadow Page Intercepts", g_telemetry.m_nestedTelemetry.ShadowPageIntercepts, COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("Shadow Page Avg", g_telemetry.m_nestedTelemetry.ShadowPageAvgUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("TPM Intercepts", g_telemetry.m_nestedTelemetry.TpmIntercepts, COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("TPM Avg", g_telemetry.m_nestedTelemetry.TpmAvgUs, "µs", COLOR_YELLOW, COLOR_WHITE);
            
            // ===== NESTED EPT =====
            PrintSection("NESTED EPT COHERENCE GUARD", COLOR_CYAN);
            
            PrintKVU("Dirty Pages Tracked", g_telemetry.m_nestedTelemetry.DirtyPagesTracked, COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("EPT Sync Ops", g_telemetry.m_nestedTelemetry.EptSyncOperations, COLOR_YELLOW, COLOR_WHITE);
            PrintKVU("EPT Sync Failures", g_telemetry.m_nestedTelemetry.EptSyncFailures, COLOR_YELLOW,
                     g_telemetry.m_nestedTelemetry.EptSyncFailures > 0 ? COLOR_RED : COLOR_GREEN);
            PrintKVU("Recursion Blocks", g_telemetry.m_nestedTelemetry.EptRecursionBlocks, COLOR_YELLOW,
                     g_telemetry.m_nestedTelemetry.EptRecursionBlocks > 0 ? COLOR_RED : COLOR_GREEN);
            
            // ===== THRESHOLDS =====
            PrintSection("STRESS THRESHOLDS", COLOR_YELLOW);
            
            PrintKVD("Max VM-Exits/sec", 50000.0, "/s", COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("Max VMX Instr Latency", 50.0, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("Max EPT Viol Latency", 100.0, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVD("Max Nested Entry Latency", 100.0, "µs", COLOR_YELLOW, COLOR_WHITE);
            PrintKVI("Max TSC Drift", 1000000, COLOR_YELLOW, COLOR_WHITE);
            
            // ===== FOOTER =====
            PrintFooter();
            
            // Handle keyboard input
            if (_kbhit()) {
                int ch = _getch();
                switch (ch) {
                    case 'q': case 'Q':
                        g_running = false;
                        break;
                    case 'r': case 'R':
                        HvcResetTelemetry();
                        break;
                    case 's': case 'S':
                        // Toggle stealth - would need implementation
                        break;
                    case 't': case 'T':
                        // Show thresholds config
                        break;
                    case 'p': case 'P':
                        // Show profiles
                        break;
                    case ' ': // Space = pause
                        g_paused = !g_paused;
                        break;
                }
            }
        }
        
        Sleep(DASHBOARD_REFRESH_MS);
    }
    
    printf("\nShutting down dashboard...\n");
    g_controller.Stop();
    return 0;
}