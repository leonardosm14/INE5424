/**
 * engine.cpp
 * INE5424
 */

#include "lib/include/engine.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

#include "lib/include/utils/traits.h"

namespace {

// A handler takes no argument; one socket per process, so one pointer.
Semaphore *arrival;

}  // namespace

Engine::Engine() {
    unsigned short protocol = htons(Traits<Engine>::PROTOCOL);
    _socket = socket(AF_PACKET, SOCK_RAW, protocol);
    if (_socket == -1) {
        throw std::runtime_error("failed to create the raw socket");
    }
    _ifindex = if_nametoindex(Traits<Engine>::INTERFACE);
    if (_ifindex == 0) {
        throw std::runtime_error("interface not found");
    }

    sockaddr_ll address = {};
    address.sll_family = AF_PACKET;
    address.sll_protocol = protocol;
    address.sll_ifindex = _ifindex;
    if (bind(_socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
        throw std::runtime_error("failed to bind the raw socket");
    }

    ifreq request = {};
    std::strncpy(request.ifr_name, Traits<Engine>::INTERFACE, IFNAMSIZ - 1);
    if (ioctl(_socket, SIOCGIFHWADDR, &request) < 0) {
        throw std::runtime_error("failed to read the interface address");
    }
    _address = Ethernet::Address(reinterpret_cast<unsigned char *>(request.ifr_hwaddr.sa_data));

    arrival = &_arrival;
    struct sigaction action = {};
    action.sa_handler = &Engine::handle_sigio;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    if (sigaction(SIGIO, &action, nullptr) < 0) {
        throw std::runtime_error("failed to install the SIGIO handler");
    }

    // Only once the handler is in place: an unhandled SIGIO kills the process.
    int flags = fcntl(_socket, F_GETFL);
    if (flags < 0 || fcntl(_socket, F_SETOWN, getpid()) < 0 ||
        fcntl(_socket, F_SETFL, flags | O_ASYNC) < 0) {
        throw std::runtime_error("failed to enable SIGIO on the raw socket");
    }
}

Engine::~Engine() {
    fcntl(_socket, F_SETFL, fcntl(_socket, F_GETFL) & ~O_ASYNC);
    signal(SIGIO, SIG_IGN);
    close(_socket);
}

int Engine::send(const void *frame, unsigned int size) {
    sockaddr_ll to = {};
    to.sll_family = AF_PACKET;
    to.sll_ifindex = _ifindex;
    to.sll_halen = Ethernet::ADDRESS_SIZE;
    std::memcpy(to.sll_addr, static_cast<const Ethernet::Header *>(frame)->dst.bytes(),
                Ethernet::ADDRESS_SIZE);
    return sendto(_socket, frame, size, 0, reinterpret_cast<sockaddr *>(&to), sizeof(to));
}

int Engine::receive(void *frame, unsigned int size) {
    for (;;) {
        int received = recvfrom(_socket, frame, size, MSG_DONTWAIT, nullptr, nullptr);
        if (received == -1) {
            return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
        }
        // QEMU's multicast network echoes our own frames back.
        if (static_cast<const Ethernet::Header *>(frame)->src != _address) {
            return received;
        }
    }
}

void Engine::handle_sigio(int) {
    int saved = errno;
    arrival->v();
    errno = saved;
}
