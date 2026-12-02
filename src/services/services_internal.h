/**
 * \file            services_internal.h
 * \brief           Durable update dispatch for prevalidated service requests
 * \author          X-Gen Lab
 */
#ifndef XLINK_SERVICES_INTERNAL_H
#define XLINK_SERVICES_INTERNAL_H

#include <xlink/services.h>

#if XLINK_HAS_OTA
xlink_status_t xlink_update_dispatch(const xlink_update_t* update,
                                     const xlink_msg_t* request, uint8_t* reply,
                                     size_t capacity, size_t* length);
#endif

#endif /* XLINK_SERVICES_INTERNAL_H */
