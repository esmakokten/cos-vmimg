/* The guest's side of the kernel's flush control (composite: vmx/include/vmx_flush.h, w13). */
#ifndef FLUSH_ABI_H
#define FLUSH_ABI_H
#define FLUSH_IBPB 1UL /* on entry: IBPB + return-stack fill */
#define FLUSH_L1D  2UL /* on return: L1D flush */
#define FLUSH_VERW 4UL /* on return: VERW (ignored when FLUSH_L1D is set) */
#define FLUSH_CTL_SLOT    15
#define FLUSH_CTL_SET     1
#define FLUSH_CTL_SUPPORT 2
#define FLUSH_CTL_COUNT   3
#define FLUSH_CTL_COST    4
#endif
