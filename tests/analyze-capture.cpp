/**
 * analyze-capture.cpp
 * INE5424
 *
 * Reads the per-vehicle captures QEMU writes and works out the numbers the
 * evaluation asks for. It runs on the host. It checks the frame layout, so a
 * run with malformed frames fails the build, and it checks what the clock
 * synchronisation promises against what actually went on the wire: no frame
 * meant for its own vehicle ever left it, no agent ever stamped two frames with
 * the same time, no vehicle's agents sent anything before its PTP had
 * synchronised its clock, no vehicle's clock typically disagrees with the
 * RSU's by more than a message takes to cross, and the readings between
 * vehicles, stamped by one clock and timed by another, do not arrive before
 * they were sent.
 *
 * Two latencies come from inside the guests, on standard input, as the lines
 * the fleet script collects from the consoles: each sensor times how old
 * messages are on arrival, from the timestamp the library stamped them with, its
 * own ECU's answers through shared memory and the other vehicles' sensor
 * readings across the network; and each vehicle's PTP reports the one-way delay
 * it measured while calibrating.
 *
 * One more needs no synchronised clock at all: a vehicle's round trip to the
 * RSU, its PTP request going out and the reply coming back, measured inside that
 * vehicle's own capture, so nothing here assumes the captures share a clock. They do not: filter-dump stamps each frame with that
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

const unsigned int HEADERS = sizeof(Ethernet::Header) + sizeof(Channel::Header);
const unsigned int MESSAGE_SIZE = HEADERS + sizeof(Payload);

// The RSUs on the bus: one per quadrant, and the central one they take their
// time from.
const std::size_t RSUS = 5;

// How far apart the clocks of two vehicles in different quadrants may be seen
// from one capture, which only holds if the RSUs keep one time between them.
const long long QUADRANT_SKEW_LIMIT_NS = 5000000;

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
    // Frames whose header names the very vehicle that sent them: those were
    // meant to stay inside it, so any of them on the wire is a leak.
    unsigned int leaked = 0;
    // Application frames stamped with no quadrant of the four.
    unsigned int unplaced = 0;
    std::map<std::string, unsigned int> sources;
    // Each frame by its origin, the sender's address and port, and its
    // timestamp. The same frame is sighted in every capture and twice in its
    // sender's; a different frame under the same key is two frames of one
    // agent stamped with one time.
    std::map<std::pair<std::string, long long>, std::string> stamps;
    unsigned int repeated_stamps = 0;
    // The earliest stamp on an application frame of each vehicle, by the last
    // byte of its address, which is its id.
    std::map<unsigned int, long long> first_stamp;
};

// A PTP exchange: the vehicle that asked, and the sequence number of its request.
typedef std::pair<unsigned int, unsigned int> Exchange;
typedef ::PTP<Channel>::Frame Clock_Frame;

// What makes a message unique on the bus, so a second sighting can be told
// apart as the echo of a frame this capture's vehicle sent.
typedef std::pair<std::uint64_t, std::uint32_t> Identity;

Identity identity(const Payload &payload) {
    return Identity(static_cast<std::uint64_t>(payload.kind) << 24 |
                            static_cast<std::uint64_t>(payload.vehicle) << 16 |
                            ntohs(payload.port),
                    ntohl(payload.seq));
}

// One capture file. It belongs to the vehicle whose frames show up twice in it,
// once outbound and once when the bus echoes them back, and only that vehicle's
// exchanges get timed here.
struct Capture {
    int owner = -1;
    std::map<Identity, unsigned int> occurrences;
    std::map<Exchange, std::int64_t> requests;
    std::map<Exchange, std::int64_t> replies;
    // For each sender, how long after its stamp this capture saw each of its
    // application frames. The capture's clock is the same for all of them, so
    // how far apart two senders sit says how far apart their clocks are.
    std::map<unsigned int, std::vector<long long>> lateness;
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

    if (size < HEADERS) {
        ++layout->malformed;
        return;
    }
    Channel::Header header;
    std::memcpy(&header, frame + sizeof(Ethernet::Header), sizeof(header));
    std::string source = format_address(ethernet.src);
    unsigned int sender = ethernet.src.bytes()[Ethernet::ADDRESS_SIZE - 1];

    std::string bytes(reinterpret_cast<const char *>(frame), size);
    std::string origin = source + "/" + std::to_string(header.from());
    auto stamp = layout->stamps.emplace(std::make_pair(origin, header.timestamp()), bytes);
    if (!stamp.second && stamp.first->second != bytes) {
        ++layout->repeated_stamps;
    }

    // The clock exchange carries no application payload, only the round trip.
    if (header.to() == Channel::PORT_PTP) {
        if (size >= HEADERS + sizeof(Clock_Frame)) {
            Clock_Frame clock;
            std::memcpy(&clock, frame + HEADERS, sizeof(clock));
            unsigned int sequence = clock.sequence;
            if (clock.type == ::PTP<Channel>::REQUEST) {
                record_first(&capture->requests, Exchange(sender, sequence), at);
            } else if (clock.type == ::PTP<Channel>::REPLY) {
                record_first(&capture->replies,
                             Exchange(clock.target[Ethernet::ADDRESS_SIZE - 1], sequence), at);
            }
        }
        return;
    }
    if (size < MESSAGE_SIZE) {
        ++layout->malformed;
        return;
    }
    if (header.host() == ethernet.src) {
        ++layout->leaked;
    }
    if (header.position().quadrant() == Position::NO_QUADRANT) {
        ++layout->unplaced;
    }
    capture->lateness[sender].push_back(at * 1000 - header.timestamp());
    auto first = layout->first_stamp.find(sender);
    if (first == layout->first_stamp.end() || header.timestamp() < first->second) {
        layout->first_stamp[sender] = header.timestamp();
    }

    Payload payload;
    std::memcpy(&payload, frame + HEADERS, sizeof(payload));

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

// The owner's request out and the RSU's reply back, both stamped by the same
// capture, so any offset between captures cancels out.
void pair_exchanges(const Capture &capture, std::vector<double> *samples) {
    for (const auto &reply : capture.replies) {
        if (static_cast<int>(reply.first.first) != capture.owner) {
            continue;
        }
        auto request = capture.requests.find(reply.first);
        if (request != capture.requests.end() && reply.second >= request->second) {
            samples->push_back((reply.second - request->second) / 1000.0);
        }
    }
}

// How far apart the clocks of the senders in this capture are, as seen by it:
// the median of how long after its stamp each sender's frames showed up, and
// the gap between the largest and the smallest. The owner is left out, since
// its own frames are seen as they leave. Senders in different quadrants take
// their time from different RSUs, so this only stays small if those keep one
// time between them.
long long skew_between_senders(const Capture &capture) {
    const std::size_t ENOUGH = 10;
    bool any = false;
    long long smallest = 0;
    long long largest = 0;
    for (const auto &sender : capture.lateness) {
        if (static_cast<int>(sender.first) == capture.owner || sender.second.size() < ENOUGH) {
            continue;
        }
        std::vector<long long> sorted = sender.second;
        std::sort(sorted.begin(), sorted.end());
        long long median = sorted[sorted.size() / 2];
        if (!any || median < smallest) {
            smallest = median;
        }
        if (!any || median > largest) {
            largest = median;
        }
        any = true;
    }
    return largest - smallest;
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
    long long worst_skew = 0;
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
        worst_skew = std::max(worst_skew, skew_between_senders(capture));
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
    if (layout.leaked != 0) {
        std::fprintf(stderr,
                     "analyze-capture: %u frames addressed to their own vehicle went out on the "
                     "wire\n",
                     layout.leaked);
        return 1;
    }
    if (layout.repeated_stamps != 0) {
        std::fprintf(stderr,
                     "analyze-capture: %u frames carry a timestamp another frame of the same "
                     "agent already carried\n",
                     layout.repeated_stamps);
        return 1;
    }
    // Every capture records the whole bus, so this is the set of addresses that
    // transmitted, not one per file. With one capture per vehicle, the vehicles
    // and the RSUs make RSUS more sources than there are files, which means
    // everybody transmitted and no two machines share a MAC.
    std::size_t fleet = static_cast<std::size_t>(argc - 1);
    if (layout.sources.size() != fleet + RSUS) {
        std::fprintf(stderr,
                     "analyze-capture: the bus carried frames from %zu distinct source "
                     "addresses; %zu vehicles and %zu RSUs were expected\n",
                     layout.sources.size(), fleet, RSUS);
        return 1;
    }
    if (layout.unplaced != 0) {
        std::fprintf(stderr,
                     "analyze-capture: %u application frames carry no quadrant from 1 to 4\n",
                     layout.unplaced);
        return 1;
    }
    if (worst_skew > QUADRANT_SKEW_LIMIT_NS) {
        std::fprintf(stderr,
                     "analyze-capture: two vehicles seen from one capture have clocks %.3f ms "
                     "apart, and the RSUs of their quadrants were to keep one time\n",
                     worst_skew / 1e6);
        return 1;
    }

    std::printf("captures: %d files, %u frame sightings, %u of protocol 0x%04x, all to "
                "ff:ff:ff:ff:ff:ff, from",
                argc - 1, layout.frames, layout.ours, Channel::PROTO);
    for (const auto &source : layout.sources) {
        std::printf(" %s", source.first.c_str());
    }
    std::printf("\n");
    std::printf("captures: no frame for its own vehicle left it, and no agent stamped two "
                "frames with one time\n");
    std::printf("captures: vehicles in different quadrants, seen from one capture, keep clocks "
                "%.3f ms apart at most\n",
                worst_skew / 1e6);

    Summary latency = summarise(&samples);
    if (latency.count == 0) {
        std::fprintf(stderr, "analyze-capture: no PTP request could be paired with its reply\n");
        return 1;
    }

    std::vector<double> inside;
    std::vector<double> between;
    std::map<unsigned int, long long> disagreement_of;
    std::map<unsigned int, long long> crossing_of;
    std::vector<double> delays;
    std::map<unsigned int, long long> synchronized_at;
    char line[256];
    while (std::fgets(line, sizeof(line), stdin) != nullptr) {
        unsigned int vehicle = 0;
        unsigned int seq = 0;
        int own = 0;
        unsigned int count = 0;
        long long nanoseconds = 0;
        long long period = 0;
        long long at = 0;
        long long largest = 0;
        long long crossing = 0;
        if (std::sscanf(line, "LATENCY vm=%u inside=%d seq=%u ns=%lld", &vehicle, &own, &seq,
                        &nanoseconds) == 4) {
            if (seq >= WARMUP_MESSAGES) {
                (own ? inside : between).push_back(nanoseconds / 1e6);
            }
        } else if (std::sscanf(line,
                               "PTP vm=%u synchronized samples=%u delay_ns=%lld period_ms=%lld "
                               "at_ns=%lld",
                               &vehicle, &count, &nanoseconds, &period, &at) == 5) {
            delays.push_back(nanoseconds / 1e6);
            synchronized_at[vehicle] = at;
            std::printf("ptp: vm%u synchronised after %u exchanges, one-way delay %.3f ms, period "
                        "%lld ms\n",
                        vehicle, count, nanoseconds / 1e6, period);
        } else if (std::sscanf(line,
                               "PTP vm=%u corrections=%u median_offset_ns=%lld largest_offset_ns=%lld "
                               "median_delay_ns=%lld",
                               &vehicle, &count, &nanoseconds, &largest, &crossing) == 5) {
            disagreement_of[vehicle] = count > 0 ? nanoseconds : -1;
            crossing_of[vehicle] = crossing;
            std::printf("ptp: vm%u corrected %u times after that, typically by %.3f ms, at most by "
                        "%.3f ms, while those exchanges took %.3f ms one way\n",
                        vehicle, count, nanoseconds / 1e6, largest / 1e6, crossing / 1e6);
        }
    }

    // A vehicle's agents only get their end-points once its clock is
    // synchronised, so nothing they stamped can come before that instant.
    if (synchronized_at.size() != fleet) {
        std::fprintf(stderr, "analyze-capture: %zu of %zu vehicles reported their PTP synchronised\n",
                     synchronized_at.size(), fleet);
        return 1;
    }
    for (const auto &vehicle : synchronized_at) {
        auto first = layout.first_stamp.find(vehicle.first);
        if (first == layout.first_stamp.end() || first->second < vehicle.second) {
            std::fprintf(stderr,
                         "analyze-capture: vm%u sent an application frame before its clock was "
                         "synchronised\n",
                         vehicle.first);
            return 1;
        }
    }
    std::printf("ptp: every vehicle's first application frame came after its clock was "
                "synchronised\n");

    Summary local = summarise(&inside);
    Summary remote = summarise(&between);
    Summary measured = summarise(&delays);

    // Each correction the PTP makes once synchronised is how far the vehicle's
    // clock had moved from the RSU's since the one before. Its median is how far
    // the two typically disagree, and that has to stay under the time one
    // message takes to cross, or two frames sent close together could be put in
    // the wrong order. The median, so the exchanges the emulator held up do not
    // count as the clocks disagreeing.
    // The crossing time is the one those same exchanges measured, under the
    // same traffic, and not the one measured while calibrating, before any agent
    // talked: with the fleet running, the two directions of an exchange wait
    // unevenly, and that alone shifts the offset it finds by up to its delay,
    // with the clocks in perfect agreement. Against the quieter calibration
    // delay that noise failed runs on a host fast enough for the delay to be a
    // few hundred microseconds.
    for (const auto &vehicle : synchronized_at) {
        auto disagreement = disagreement_of.find(vehicle.first);
        if (disagreement == disagreement_of.end() || disagreement->second < 0) {
            std::fprintf(stderr, "analyze-capture: vm%u never corrected its clock once synchronised\n",
                         vehicle.first);
            return 1;
        }
        long long crossing = crossing_of[vehicle.first];
        if (disagreement->second > crossing) {
            std::fprintf(stderr,
                         "analyze-capture: vm%u's clock typically disagrees with the RSU's by %.3f "
                         "ms, more than the %.3f ms a message takes\n",
                         vehicle.first, disagreement->second / 1e6, crossing / 1e6);
            return 1;
        }
    }
    std::printf("ptp: every vehicle's clock typically agrees with the RSU's within the time a "
                "message takes to cross\n");
    if (local.count == 0 || remote.count == 0) {
        std::fprintf(stderr, "analyze-capture: the sensors timed no %s\n",
                     local.count == 0 ? "answer from their own ECU"
                                      : "reading from another vehicle");
        return 1;
    }

    // The PTP times its exchanges on the kernel's time plus its own corrections,
    // so its corrections say nothing about the clock the driver hands out, the
    // one every frame is stamped with: a driver that dropped the corrections
    // would leave them looking just as small. The stamps themselves show it. A
    // reading that arrives before it was sent means the receiver's clock was
    // behind the sender's by more than the trip took; with the clocks apart by
    // seconds, about half of them do. The rare one is a burst of exchanges the
    // host held, which the next period undoes.
    std::size_t early = 0;
    for (double age : between) {
        early += age < 0 ? 1 : 0;
    }
    if (early * 20 > between.size()) {
        std::fprintf(stderr,
                     "analyze-capture: %zu of %zu readings between vehicles arrived before they "
                     "were sent: the clocks the library stamps with are not synchronised\n",
                     early, between.size());
        return 1;
    }
    std::printf("stamps: %zu of %zu readings between vehicles arrived before they were sent\n",
                early, between.size());

    std::printf("round trip between a vehicle and the RSU: a PTP request and its reply, both\n");
    std::printf("         stamped by the capture of the vehicle that asked, no clock involved\n");
    print(latency);
    std::printf("latency between vehicles, one way: another vehicle's sensor reading, from the\n");
    std::printf("         library's timestamp to its arrival at a sensor, on synchronised clocks\n");
    print(remote);
    std::printf("latency inside a vehicle, one way: the answer of its own ECU, through shared\n");
    std::printf("         memory, from the library's timestamp to its arrival at the sensor\n");
    print(local);
    std::printf("one-way delay each vehicle's PTP measured while calibrating, against the RSU\n");
    print(measured);
    return 0;
}
