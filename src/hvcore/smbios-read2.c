#include <windows.h>
#include <stdio.h>
#include <stdint.h>

int main(void)
{
    UINT size = GetSystemFirmwareTable('RSMB', 0, NULL, 0);
    printf("GetSystemFirmwareTable size=%u err=%lu\n", size, GetLastError());
    if (size < 8) return 1;

    uint8_t* buf = (uint8_t*)malloc(size);
    UINT got = GetSystemFirmwareTable('RSMB', 0, buf, size);
    printf("GetSystemFirmwareTable got=%u\n", got);
    if (got == 0) { free(buf); return 1; }

    uint8_t* table = buf + 8;
    uint32_t tableLen = got - 8;
    printf("tableLen=%u\n", tableLen);

    uint32_t pos = 0;
    while (pos + 4 <= tableLen) {
        uint8_t type = table[pos];
        uint8_t hlen = table[pos + 1];
        printf("pos=%u type=%u hlen=%u\n", pos, type, hlen);
        if (hlen < 4 || pos + hlen > tableLen) break;
        uint32_t p = pos + hlen;
        while (p + 1 < tableLen && !(table[p] == 0 && table[p + 1] == 0)) {
            while (p < tableLen && table[p]) p++;
            if (p >= tableLen) break;
            p++;
        }
        if (p + 1 >= tableLen) break;
        uint32_t end = p + 2;

        if (type <= 3) {
            uint8_t* st = table + pos;
            printf("Type%u at %u hlen=%u\n", type, pos, hlen);
            for (uint32_t i = hlen; i < end - 2; i++) {
                if (st[i]) printf("%c", st[i]);
                else printf("|");
            }
            printf("|\n");
        }
        if (type == 127) break;
        pos = end;
    }

    free(buf);
    return 0;
}
