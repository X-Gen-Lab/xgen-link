/**
 * \file            trial.c
 * \brief           Run the same velocity sample workload on every target layout
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "layout.h"

static int trial(uint8_t owner, uint32_t base) {
    m1_sample_t first = {base, -123, 45};
    m1_sample_t second = {base + 1U, -120, 40};
    m1_sample_t third = {base + 2U, -110, 35};
    uint8_t primary[M1_NODES];
    primary[owner] = m1_admit(owner, &first);
    uint8_t extra = m1_admit(owner, &second);
    if (primary[owner] >= M1_FULL || extra >= M1_FULL ||
        m1_admit(owner, &second) != M1_REJECTED ||
        m1_admit(owner, &third) != M1_FULL) {
        return 1;
    }
#if M1_NODES == 2
    uint8_t other = 1U - owner;
    primary[other] = m1_admit(other, &first);
    if (primary[other] >= M1_FULL || m1_return(other, extra, &second)) {
        return 2;
    }
    uint8_t concurrent = m1_admit(other, &second);
#if M1_POOL
    if (concurrent != M1_FULL) {
        return 3;
    }
#else
    if (concurrent >= M1_FULL || !m1_return(other, concurrent, &second)) {
        return 3;
    }
#endif
#endif
    /* Mutating the submitted value cannot mutate the separately held copy. */
    ++second.angular_mrad_s;
    if (m1_return(owner, extra, &second)) {
        return 4;
    }
    --second.angular_mrad_s;
    if (!m1_return(owner, extra, &second)) {
        return 5;
    }
    uint8_t reused = m1_admit(owner, &third);
    if (reused >= M1_FULL || m1_return(owner, extra, &second) ||
        !m1_return(owner, reused, &third) || m1_return(owner, reused, &third)) {
        return 6;
    }
#if M1_NODES == 2
    /* The shared surplus moves to the sibling after its previous owner's
     * second record returns. Both nodes still hold their guaranteed record. */
    uint8_t sibling_extra = m1_admit(other, &third);
    if (sibling_extra >= M1_FULL || m1_return(owner, sibling_extra, &third) ||
        !m1_return(other, sibling_extra, &third)) {
        return 7;
    }
#endif
    for (uint8_t i = 0; i < M1_NODES; ++i) {
        if (!m1_return(i, primary[i], &first)) {
            return 8;
        }
    }
    if (m1_admit(owner, &first) != M1_REJECTED ||
        m1_admit(M1_NODES, &third) != M1_REJECTED ||
        m1_return(owner, M1_REJECTED, &third)) {
        return 9;
    }
    return 0;
}

int main(void) {
    for (uint8_t i = 0; i < M1_NODES; ++i) {
        int result = trial(i, UINT32_C(0x01020304) + 8U * i);
        if (result != 0) {
            return result;
        }
    }
    return 0;
}
