/**
 * engine.h
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ENGINE_H_
#define ENGINE_H_

#include <semaphore.h>

#include <atomic>
#include <thread>
#include <vector>

class Engine {
 public:
    Engine(void);
    ~Engine();

    int send(const void *frame, unsigned int size);
    int receive(void *buffer, unsigned int size);

    const unsigned char *address() const;

    // Registers a callback run on a dedicated thread whenever a frame may be
    // waiting on this engine's socket. SIGIO only wakes the thread (a
    // sem_post(), which is async-signal-safe); the callback itself never
    // runs inside signal handler context, so it is free to allocate, lock,
    // or call into arbitrary observer code.
    void notify(void (*callback)(void));

 private:
    static void handle_sigio(int sig);
    void notify_loop();

    int _socket;
    int _ifindex;
    unsigned char _mac_address[6];
    void (*_callback)(void);

    sem_t _sem;
    std::thread _notify_thread;
    std::atomic<bool> _running;

    static std::vector<Engine *> _instances;
};

#endif  // ENGINE_H_
