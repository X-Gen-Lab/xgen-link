/**
 * \file            router_internal.h
 * \brief           Private generation retirement for the path owner
 * \author          X-Gen Lab
 */
#ifndef XLINK_NETWORK_ROUTER_INTERNAL_H
#define XLINK_NETWORK_ROUTER_INTERNAL_H

#include <xlink/network/router.h>

xlink_status_t xlink_router_retire_link(xlink_router_t* router, uint8_t link,
                                        uint64_t generation, uint64_t now_us);

#endif /* XLINK_NETWORK_ROUTER_INTERNAL_H */
