/**
 * \file            status.h
 * \brief           Operation results shared by the communication APIs
 * \author          X-Gen Lab
 */
#ifndef XLINK_BASE_STATUS_H
#define XLINK_BASE_STATUS_H

/** \brief           Stable status values. BUSY allows retry with the same
 * input. */
typedef enum {
    XLINK_OK = 0,
    XLINK_INVALID,
    XLINK_NO_SPACE,
    XLINK_BUSY,
    XLINK_NOT_FOUND,
    XLINK_UNSUPPORTED,
    XLINK_IO,
    XLINK_TIMEOUT,
    XLINK_DENIED,
    XLINK_CORRUPT,
    XLINK_DUPLICATE,
    XLINK_EXHAUSTED,
    XLINK_CANCELLED
} xlink_status_t;

#endif /* XLINK_BASE_STATUS_H */
