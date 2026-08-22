/**
 * traits.h
 * INE5424
 *
 * Per-class configuration constants, referenced by name so each class can
 * pick up its own settings (e.g. NIC's buffer pool size)
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef UTILS_TRAITS_H_
#define UTILS_TRAITS_H_

template <typename T>
struct Traits;

template <typename Engine>
class NIC;

template <typename Engine>
struct Traits<NIC<Engine>> {
    static const unsigned int SEND_BUFFERS = 16;
    static const unsigned int RECEIVE_BUFFERS = 16;
};

#endif  // UTILS_TRAITS_H_
