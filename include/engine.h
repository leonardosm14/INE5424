/**
 * engine.h
 * INE5424
 *
 * Copyright (c) 2026. All rights reserved.
 */

#ifndef ENGINE_H_
#define ENGINE_H_
class Engine {
 public:
    Engine(void);
    ~Engine();

    int send(const void *frame, unsigned int size);
    int receive(void *buffer, unsigned int size);

    const unsigned char *address() const;

 private:
    int _socket;
    int _ifindex;
    unsigned char _mac_address[6];
};

#endif  // ENGINE_H_
