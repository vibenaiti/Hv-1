#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../netspoof/p4_policy.h"

static int failures = 0;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        ++failures; \
    } \
} while (0)

static NS_P4_PATCH_VIEW ValidView()
{
    static std::array<std::uint8_t, 16> buffer{};
    NS_P4_PATCH_VIEW view{};
    view.Enabled = 1;
    view.StatusSuccess = 1;
    view.CloneIsQuery = 1;
    view.OriginalIsQuery = 1;
    view.CloneIsPermanent = 1;
    view.OriginalIsPermanent = 1;
    view.CloneBuffer = buffer.data();
    view.OriginalBuffer = buffer.data();
    view.CloneBufferLength = 16;
    view.OriginalBufferLength = 16;
    view.BytesWritten = NS_ETH_ADDR_LEN;
    return view;
}

static void TestValidViewPatches()
{
    const auto view = ValidView();
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_PATCHED);
}

static void TestEachGateFailsClosed()
{
    NS_P4_PATCH_VIEW view;

    view = ValidView(); view.Enabled = 0;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_DISABLED);

    view = ValidView(); view.StatusSuccess = 0;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BAD_STATUS);

    view = ValidView(); view.CloneIsQuery = 0;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BAD_TYPE);

    view = ValidView(); view.OriginalIsQuery = 0;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BAD_TYPE);

    view = ValidView(); view.CloneIsPermanent = 0;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BAD_OID);

    view = ValidView(); view.OriginalIsPermanent = 0;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BAD_OID);

    view = ValidView(); view.CloneBuffer = nullptr;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_NULL_BUFFER);

    view = ValidView(); view.OriginalBuffer = nullptr;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_NULL_BUFFER);

    std::array<std::uint8_t, 16> other{};
    view = ValidView(); view.OriginalBuffer = other.data();
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BUFFER_MISMATCH);

    for (std::uint32_t length = 0; length < NS_ETH_ADDR_LEN; ++length) {
        view = ValidView(); view.CloneBufferLength = length;
        CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BUFFER_LENGTH);

        view = ValidView(); view.OriginalBufferLength = length;
        CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BUFFER_LENGTH);
    }

    for (std::uint32_t written = 0; written < NS_ETH_ADDR_LEN; ++written) {
        view = ValidView(); view.BytesWritten = written;
        CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BYTES_WRITTEN);
    }

    view = ValidView(); view.BytesWritten = NS_ETH_ADDR_LEN + 1;
    CHECK(NsP4EvaluatePatch(&view) == NS_P4_F_BYTES_WRITTEN);
}

static void TestMacPackingIsExactAndStable()
{
    const std::uint8_t mac[NS_ETH_ADDR_LEN] = {0x02, 0xAC, 0x3E, 0x02, 0xB6, 0x50};
    std::uint8_t output[NS_ETH_ADDR_LEN] = {};

    const std::uint64_t disabled = NsP4PackMac(mac, 0);
    const std::uint64_t enabled = NsP4PackMac(mac, 1);

    CHECK((disabled & NS_MACCFG_ENABLED) == 0);
    CHECK((enabled & NS_MACCFG_ENABLED) != 0);
    CHECK((disabled & NS_MACCFG_MASK) == (enabled & NS_MACCFG_MASK));

    NsP4UnpackMac(enabled, output);
    CHECK(std::memcmp(mac, output, NS_ETH_ADDR_LEN) == 0);
}

static void TestMacPackingMasksUnrelatedBits()
{
    const std::uint8_t mac[NS_ETH_ADDR_LEN] = {0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54};
    std::uint8_t output[NS_ETH_ADDR_LEN] = {};
    const std::uint64_t config = NsP4PackMac(mac, 1);

    CHECK((config & ~(NS_MACCFG_ENABLED | NS_MACCFG_MASK)) == 0);
    NsP4UnpackMac(config | UINT64_C(0x7FFF000000000000), output);
    CHECK(std::memcmp(mac, output, NS_ETH_ADDR_LEN) == 0);
}

static void TestEnableTransitionPreservesMacSnapshot()
{
    const std::uint8_t mac[NS_ETH_ADDR_LEN] = {0x02, 0xAC, 0x3E, 0x02, 0xB6, 0x50};
    const std::uint64_t disabled = NsP4PackMac(mac, 0);
    const std::uint64_t enabled = NsP4ConfigWithEnabled(disabled, 1);
    const std::uint64_t disabledAgain = NsP4ConfigWithEnabled(enabled, 0);

    CHECK((enabled & NS_MACCFG_ENABLED) != 0);
    CHECK((disabledAgain & NS_MACCFG_ENABLED) == 0);
    CHECK((disabled & NS_MACCFG_MASK) == (enabled & NS_MACCFG_MASK));
    CHECK((disabled & NS_MACCFG_MASK) == (disabledAgain & NS_MACCFG_MASK));
}

static void TestMacUpdateIsRejectedWhileEnabled()
{
    const std::uint8_t oldMac[NS_ETH_ADDR_LEN] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};
    const std::uint8_t newMac[NS_ETH_ADDR_LEN] = {0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
    const std::uint64_t enabled = NsP4PackMac(oldMac, 1);
    NS_P4_U64 desired = (NS_P4_U64)0xDEADBEEFDEADBEEFULL;

    CHECK(NsP4PrepareMacUpdate(enabled, newMac, &desired) == 0);
    CHECK(desired == (NS_P4_U64)0xDEADBEEFDEADBEEFULL);
}

static void TestMacUpdateWhileDisabledProducesOneCoherentSnapshot()
{
    const std::uint8_t oldMac[NS_ETH_ADDR_LEN] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};
    const std::uint8_t newMac[NS_ETH_ADDR_LEN] = {0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
    const std::uint64_t disabled = NsP4PackMac(oldMac, 0);
    NS_P4_U64 desired = 0;
    std::uint8_t output[NS_ETH_ADDR_LEN] = {};

    CHECK(NsP4PrepareMacUpdate(disabled, newMac, &desired) == 1);
    CHECK((desired & NS_MACCFG_ENABLED) == 0);
    NsP4UnpackMac(desired, output);
    CHECK(std::memcmp(newMac, output, NS_ETH_ADDR_LEN) == 0);
}

int main()
{
    TestValidViewPatches();
    TestEachGateFailsClosed();
    TestMacPackingIsExactAndStable();
    TestMacPackingMasksUnrelatedBits();
    TestEnableTransitionPreservesMacSnapshot();
    TestMacUpdateIsRejectedWhileEnabled();
    TestMacUpdateWhileDisabledProducesOneCoherentSnapshot();

    if (failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }

    std::puts("p4_policy_test: PASS");
    return 0;
}
