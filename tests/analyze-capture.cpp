/**
 * analyze-capture.cpp
 * INE5424
 *
 * Reads the per-vehicle captures QEMU writes and works out the numbers the
 * evaluation asks for. It runs on the host, and it is where the latency between
 * vehicles comes from: with clocks unsynchronised there is no common time base
 * inside the guests yet. It also checks the frame layout, so a run with
 * malformed frames fails the build.
 *
 * The latency inside a vehicle never reaches the wire, since it travels through
 * shared memory. Each sensor times it against its own clock and prints the
 * samples once the run is over; they arrive here on standard input, as the
 * LOCAL lines the fleet script collects from the consoles.
 *
 * A vehicle's round trip is measured inside that vehicle's own capture, its
 * question going out and the answers coming back, so nothing here assumes the
 * captures share a clock. They do not: filter-dump stamps each frame with that
 * VM's QEMU_CLOCK_VIRTUAL plus a start_ts taken once from mktime() in whole
 * seconds, so every capture has its own epoch and two of them sit apart by
 * however far apart their VMs booted.
 *
 * Copyright (c) 2026. All rights reserved.
 */

#include <arpa/inet.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Read through the same declarations that write it, so the layout is defined
// once instead of twice in two places that can drift.
#include "app/component.h"

namespace {

// Readings each sensor publishes before anything counts. The first exchanges
// pay for page faults and cold caches.
const std::uint32_t WARMUP_MESSAGES = 2;

const unsigned int MESSAGE_SIZE =
        sizeof(Ethernet::Header) + sizeof(Channel::Header) + sizeof(Payload);

// Nothing this fleet sends is bigger, so a record claiming more means a damaged
// file rather than a frame.
const std::uint32_t MAX_FRAME = sizeof(Ethernet::Frame);

// What every capture, taken together, has to prove about the frames on the bus.
struct Layout {
    unsigned int frames = 0;
    unsigned int ours = 0;
    unsigned int not_broadcast = 0;
    unsigned int malformed = 0;
    unsigned int misaddressed = 0;
    unsigned int addressed_by_ip = 0;
    std::map<std::string, unsigned int> sources;
};

// A reading published by the sensor of `vehicle`, plus, on an answer, which
// vehicle sent that answer.
struct Exchange {
    std::uint8_t vehicle;
    std::uint32_t seq;
    std::uint8_t responder;

    bool operator<(const Exchange &other) const {
        if (vehicle != other.vehicle) {
            return vehicle < other.vehicle;
        }
        if (seq != other.seq) {
            return seq < other.seq;
        }
        return responder < other.responder;
    }
};

// What makes a message unique on the bus, so a second sighting can be told
// apart as the echo of a frame this capture's vehicle sent. Every field matters:
// an ECU answers four vehicles with the same sequence number, and dropping
// `origin` would collapse those four into one message seen four times.
typedef std::pair<std::uint64_t, std::uint32_t> Identity;

Identity identity(const Payload &payload) {
    return Identity(static_cast<std::uint64_t>(payload.kind) << 32 |
                            static_cast<std::uint64_t>(payload.vehicle) << 24 |
                            static_cast<std::uint64_t>(payload.origin) << 16 |
                            ntohs(payload.port),
                    ntohl(payload.seq));
}

// One capture file. It belongs to the vehicle whose frames show up twice in it,
// once outbound and once when the bus echoes them back, and only that vehicle's
// exchanges get timed here.
struct Capture {
    int owner = -1;
    std::map<Identity, unsigned int> occurrences;
    std::map<Exchange, std::int64_t> questions;
    std::map<Exchange, std::int64_t> answers;
};

std::string format_address(const Ethernet::Address &address) {
    const unsigned char *at = address.bytes();
    char text[18];
    std::snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x", at[0], at[1], at[2], at[3],
                  at[4], at[5]);
    return text;
}

template <typename Key>
void record_first(std::map<Key, std::int64_t> *into, const Key &key, std::int64_t at) {
    auto found = into->find(key);
    if (found == into->end() || at < found->second) {
        (*into)[key] = at;
    }
}

void collect(Layout *layout, Capture *capture, const unsigned char *frame, unsigned int size,
             std::int64_t at) {
    ++layout->frames;
    if (size < sizeof(Ethernet::Header)) {
        return;
    }
    Ethernet::Header ethernet;
    std::memcpy(&ethernet, frame, sizeof(ethernet));
    // The guest kernel brings up a link-local IPv6 address by itself. IPv4 or
    // ARP is what would mean the application is using IP.
    if (ntohs(ethernet.prot) == 0x0800 || ntohs(ethernet.prot) == 0x0806) {
        ++layout->addressed_by_ip;
    }
    if (ntohs(ethernet.prot) != Channel::PROTO) {
        return;
    }
    ++layout->ours;

    if (ethernet.dst != Ethernet::Address::BROADCAST) {
        ++layout->not_broadcast;
    }
    layout->sources[format_address(ethernet.src)]++;

    if (size < MESSAGE_SIZE) {
        ++layout->malformed;
        return;
    }

    Channel::Header protocol;
    std::memcpy(&protocol, frame + sizeof(Ethernet::Header), sizeof(protocol));
    if (protocol.to() == Channel::PORT_PTP) {
        return;  // clock sync, not an application message
    }

    Payload payload;
    std::memcpy(&payload, frame + sizeof(Ethernet::Header) + sizeof(Channel::Header),
                sizeof(payload));

    // The launcher hands vehicle N the address 02:00:00:00:00:N and the guest
    // reads its own off the interface, so the last byte of the source has to
    // match the vehicle the message claims. That ties the identity the
    // application uses to the one that actually went on the wire.
    if (ethernet.src.bytes()[Ethernet::ADDRESS_SIZE - 1] != payload.vehicle) {
        ++layout->misaddressed;
    }

    // Only the sender sees its own frame twice, so the first repetition names
    // the owner of this capture, and nothing later changes that.
    if (++capture->occurrences[identity(payload)] == 2 && capture->owner < 0) {
        capture->owner = payload.vehicle;
    }

    if (payload.kind == KIND_DATA && ntohs(payload.port) == ROLE_SENSOR) {
        record_first(&capture->questions, Exchange{payload.vehicle, ntohl(payload.seq), 0}, at);
    } else if (payload.kind == KIND_REPLY) {
        record_first(&capture->answers,
                     Exchange{payload.origin, ntohl(payload.seq), payload.vehicle}, at);
    }
}

bool read_capture(const char *path, Layout *layout, Capture *capture) {
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr) {
        std::fprintf(stderr, "analyze-capture: cannot open %s\n", path);
        return false;
    }

    unsigned char header[24];
    if (std::fread(header, 1, sizeof(header), file) != sizeof(header)) {
        std::fprintf(stderr, "analyze-capture: %s is not a capture file\n", path);
        std::fclose(file);
        return false;
    }

    std::uint32_t magic;
    std::memcpy(&magic, header, sizeof(magic));
    bool swapped = (magic == 0xD4C3B2A1u || magic == 0x4D3CB2A1u);
    bool nanoseconds = (magic == 0xA1B23C4Du || magic == 0x4D3CB2A1u);
    if (!swapped && magic != 0xA1B2C3D4u && magic != 0xA1B23C4Du) {
        std::fprintf(stderr, "analyze-capture: %s has an unknown capture format\n", path);
        std::fclose(file);
        return false;
    }

    unsigned char record[16];
    std::vector<unsigned char> frame;
    unsigned int records = 0;
    while (std::fread(record, 1, sizeof(record), file) == sizeof(record)) {
        std::uint32_t field[4];
        for (unsigned int i = 0; i < 4; ++i) {
            std::memcpy(&field[i], record + i * 4, sizeof(field[i]));
            if (swapped) {
                field[i] = __builtin_bswap32(field[i]);
            }
        }
        std::int64_t at = static_cast<std::int64_t>(field[0]) * 1000000 +
                          (nanoseconds ? field[1] / 1000 : field[1]);

        // incl_len comes straight from the file, so bound it here instead of
        // passing it to resize(). A length no frame of this fleet can have, or a
        // record that ends early, means a damaged file: say so and fail, rather
        // than dying in an unreadable bad_alloc or quietly measuring whatever
        // part happened to parse.
        if (field[2] == 0 || field[2] > MAX_FRAME) {
            std::fprintf(stderr, "analyze-capture: %s claims a %u byte frame at record %u\n", path,
                         field[2], records);
            std::fclose(file);
            return false;
        }
        frame.resize(field[2]);
        if (std::fread(frame.data(), 1, field[2], file) != field[2]) {
            std::fprintf(stderr, "analyze-capture: %s ends in the middle of record %u\n", path,
                         records);
            std::fclose(file);
            return false;
        }
        collect(layout, capture, frame.data(), field[2], at);
        ++records;
    }

    std::fclose(file);
    return true;
}

// Question out and answer back, both stamped by the same capture, so any offset
// between captures cancels out.
// The vehicle's own ECU is left out: its answer comes through shared memory
// and goes on the wire only on its way to the other vehicles, so here it would
// time the two writes of one send rather than a crossing of the network.
void pair_exchanges(const Capture &capture, std::vector<double> *samples) {
    for (const auto &answer : capture.answers) {
        if (answer.first.seq < WARMUP_MESSAGES ||
            static_cast<int>(answer.first.vehicle) != capture.owner ||
            answer.first.responder == answer.first.vehicle) {
            continue;
        }
        auto question = capture.questions.find(Exchange{answer.first.vehicle, answer.first.seq, 0});
        if (question != capture.questions.end() && answer.second >= question->second) {
            samples->push_back((answer.second - question->second) / 1000.0);
        }
    }
}

struct Summary {
    unsigned int count = 0;
    double min = 0;
    double max = 0;
    double mean = 0;
    double deviation = 0;
    double percentile = 0;
};

Summary summarise(std::vector<double> *samples) {
    Summary summary;
    if (samples->empty()) {
        return summary;
    }
    std::sort(samples->begin(), samples->end());

    double total = 0;
    for (double sample : *samples) {
        total += sample;
    }
    summary.count = static_cast<unsigned int>(samples->size());
    summary.mean = total / summary.count;
    summary.min = samples->front();
    summary.max = samples->back();

    double squares = 0;
    for (double sample : *samples) {
        squares += (sample - summary.mean) * (sample - summary.mean);
    }
    summary.deviation = summary.count > 1 ? std::sqrt(squares / (summary.count - 1)) : 0;
    // Nearest rank: the smallest sample at or above 95% of them, ceil(0.95n)
    // counting from one, which is this index plus one. Where 0.95n is a whole
    // number, and the fleet's sample count is, taking floor(0.95n) as the index
    // instead would land one place higher.
    summary.percentile = (*samples)[(summary.count * 95 + 99) / 100 - 1];
    return summary;
}

void print(const Summary &summary) {
    std::printf("  samples %u  min %.3f ms  mean %.3f ms  p95 %.3f ms  max %.3f ms  stddev %.3f ms\n",
                summary.count, summary.min, summary.mean, summary.percentile, summary.max,
                summary.deviation);
}

}  // namespace

int main(int argc, char *argv[]) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: analyze-capture <capture.pcap>...\n");
        return 1;
    }

    Layout layout;
    std::vector<double> samples;
    for (int i = 1; i < argc; ++i) {
        Capture capture;
        if (!read_capture(argv[i], &layout, &capture)) {
            return 1;
        }
        if (capture.owner < 0) {
            std::fprintf(stderr, "analyze-capture: %s holds no frame sent by its own vehicle\n",
                         argv[i]);
            return 1;
        }
        pair_exchanges(capture, &samples);
    }

    if (layout.ours == 0) {
        std::fprintf(stderr, "analyze-capture: the capture holds no frame of protocol 0x%04x\n",
                     Channel::PROTO);
        return 1;
    }
    if (layout.not_broadcast != 0) {
        std::fprintf(stderr, "analyze-capture: %u frames were not sent to ff:ff:ff:ff:ff:ff\n",
                     layout.not_broadcast);
        return 1;
    }
    if (layout.malformed != 0) {
        std::fprintf(stderr, "analyze-capture: %u frames were shorter than a full message\n",
                     layout.malformed);
        return 1;
    }
    if (layout.addressed_by_ip != 0) {
        std::fprintf(stderr, "analyze-capture: %u frames carried IPv4 or ARP\n",
                     layout.addressed_by_ip);
        return 1;
    }
    if (layout.misaddressed != 0) {
        std::fprintf(stderr,
                     "analyze-capture: %u frames came from an address that is not the one of the "
                     "vehicle the message says sent them\n",
                     layout.misaddressed);
        return 1;
    }
    // Every capture records the whole bus, so this is the set of addresses that
    // transmitted, not one per file. With one capture per vehicle, as many
    // distinct sources as files means everybody transmitted and no two vehicles
    // share a MAC.
    std::size_t fleet = static_cast<std::size_t>(argc - 1);
    if (layout.sources.size() != fleet) {
        std::fprintf(stderr,
                     "analyze-capture: the bus carried frames from %zu distinct source "
                     "addresses; one capture was given per vehicle, so %zu were expected\n",
                     layout.sources.size(), fleet);
        return 1;
    }

    std::printf("captures: %d files, %u frame sightings, %u of protocol 0x%04x, all to "
                "ff:ff:ff:ff:ff:ff, from",
                argc - 1, layout.frames, layout.ours, Channel::PROTO);
    for (const auto &source : layout.sources) {
        std::printf(" %s", source.first.c_str());
    }
    std::printf("\n");

    Summary latency = summarise(&samples);
    if (latency.count == 0) {
        std::fprintf(stderr, "analyze-capture: no question could be paired with its answer\n");
        return 1;
    }

    std::vector<double> local;
    char line[256];
    while (std::fgets(line, sizeof(line), stdin) != nullptr) {
        unsigned int vehicle = 0;
        unsigned int seq = 0;
        long long nanoseconds = 0;
        if (std::sscanf(line, "LOCAL vm=%u seq=%u rtt_ns=%lld", &vehicle, &seq, &nanoseconds) == 3 &&
            seq >= WARMUP_MESSAGES) {
            local.push_back(nanoseconds / 1e6);
        }
    }
    Summary inside = summarise(&local);
    if (inside.count == 0) {
        std::fprintf(stderr, "analyze-capture: no sensor reported a round trip inside its vehicle\n");
        return 1;
    }

    std::printf("latency between vehicles: a sensor reading and the answer of a remote ECU, both\n");
    std::printf("         stamped by the capture of the vehicle that asked, warm-up discarded\n");
    print(latency);
    std::printf("latency inside a vehicle: a sensor reading and the answer of its own ECU, both\n");
    std::printf("         through shared memory, timed by the sensor, warm-up discarded\n");
    print(inside);
    return 0;
}
