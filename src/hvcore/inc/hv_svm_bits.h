#pragma once

/*
 * LAR returns access rights in bits 8..15 and descriptor flags
 * AVL/L/D/G in bits 20..23. AMD VMCB segment attributes compress those
 * groups into bits 0..7 and 8..11 respectively.
 */
#define SVM_LAR_TO_ATTR(Lar) \
    ((unsigned short)((((unsigned long long)(Lar) >> 8) & 0x00FFULL) | \
                      (((unsigned long long)(Lar) >> 12) & 0x0F00ULL)))
