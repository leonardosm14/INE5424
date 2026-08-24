/**
 * analyze-capture.cpp
 * INE5424 - P1 (Stage 1)
 *
 * Reads the captures QEMU writes for each vehicle and derives the numbers the
 * evaluation asks for. It runs on the host and is the only source of latency:
 * before clocks are synchronised there is no common time base inside the guests.
 * The capture also proves the frame layout, so a run whose frames are malformed
 * fails the build.
 *
 * The round trip of a vehicle is measured entirely inside that vehicle's own
 * capture - its question going out and the answers coming back - so it needs no
 * assumption about the captures sharing a clock. They do not: filter-dump stamps
 * a frame with that VM's QEMU_CLOCK_VIRTUAL plus a start_ts taken once from
 * mktime(), in whole seconds (net/dump.c), so each capture has an epoch of its
 * own and two of them drift by however far apart their VMs booted.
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

// The wire format is read through the same declarations that write it, so there
// is one definition of it and not two that can drift apart.
#include "app/component.h"

namespace {

// Readings each sensor publishes before its measurements count: the first
// exchanges pay for page faults and cold caches.
const std::uint32_t WARMUP_MESSAGES = 2;

const unsigned int MESSAGE_SIZE =
        sizeof(Ethernet::Header) + sizeof(Channel::Header) + sizeof(Payload);

// Nothing this fleet puts on the bus is larger, so a record claiming more is a
// damaged file and not a frame.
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

// A reading published by the sensor of `vehicle`, and - for an answer - which
// vehicle acknowledged it.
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

// What makes a message unique on the bus, so the second sighting of one can be
// recognised as the echo of a frame this capture's own vehicle sent. Every field
// counts: an ECU answers the sensors of four vehicles with the same sequence
// number, and leaving `origin` out would make those four look like one message
// seen four times.
typedef std::pair<std::uint64_t, std::uint32_t> Identity;

Identity identity(const Payload &payload) {
    return Identity(static_cast<std::uint64_t>(payload.kind) << 32 |
                            static_cast<std::uint64_t>(payload.vehicle) << 24 |
                            static_cast<std::uint64_t>(payload.origin) << 16 |
                            ntohs(payload.port),
                    ntohl(payload.seq));
}

// One capture file. The vehicle it belongs to is the one whose frames appear
// twice in it - once on the way out and once when the bus echoes them back - and
// only that vehicle's exchanges are timed here.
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
    // The guest kernel autoconfigures a link-local IPv6 address on its own; what
    // would mean the application is using guest IP is IPv4 or ARP.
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

    Payload payload;
    std::memcpy(&payload, frame + sizeof(Ethernet::Header) + sizeof(Channel::Header),
                sizeof(payload));

    // The launcher gives vehicle N the address 02:00:00:00:00:N, and the guest
    // reads its own from the interface. So the last byte of the source address
    // has to be the vehicle the message says it came from: that is what ties the
    // identity the application uses to the one that went on the wire.
    if (ethernet.src.bytes()[Ethernet::ADDRESS_SIZE - 1] != payload.vehicle) {
        ++layout->misaddressed;
    }

    // Only the vehicle that sent a frame sees it twice, so the first repetition
    // names the owner of this capture and nothing after it can change that.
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

        // incl_len comes from the file, so it is bounded here rather than
        // handed to resize(): a length no frame of this fleet can have, or a
        // record that ends early, means a damaged file. Both say so and fail the
        // build, instead of dying in a bad_alloc nobody can read or, worse,
        // quietly measuring the part that was readable.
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

// The question left this vehicle and the answer came back to it, both stamped by
// the same capture, so whatever offset exists between captures cancels.
void pair_exchanges(const Capture &capture, std::vector<double> *samples) {
    for (const auto &answer : capture.answers) {
        if (answer.first.seq < WARMUP_MESSAGES ||
            static_cast<int>(answer.first.vehicle) != capture.owner) {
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
    // Nearest rank: the smallest sample at or above 95% of them, which is
    // ceil(0.95n) counting from one. Taking floor(0.95n) as a zero-based index
    // lands one place higher, and on a small sample that is simply the maximum.
    summary.percentile = (*samples)[(summary.count * 95 + 99) / 100 - 1];
    return summary;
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
    // transmitted on it, not one address per file. One capture is given per
    // vehicle, so as many distinct sources as files means every vehicle
    // transmitted and no two of them share a MAC.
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

    std::printf("latency: round-trip of a sensor reading and the acknowledgement of a remote ECU,\n");
    std::printf("         both stamped by the capture of the vehicle that asked, warm-up discarded\n");
    std::printf("  samples %u  min %.3f ms  mean %.3f ms  p95 %.3f ms  max %.3f ms  stddev %.3f ms\n",
                latency.count, latency.min, latency.mean, latency.percentile, latency.max,
                latency.deviation);
    return 0;
}
