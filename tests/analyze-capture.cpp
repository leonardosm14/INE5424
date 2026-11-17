/**
 * analyze-capture.cpp
 * INE5424
 *
 * Reads the fleet's captures (one per vehicle) and the lines the fleet test
 * collected from the consoles (report.txt, on stdin). It fails the build if
 * the wire carried anything it should not, and prints the latencies.
 *
 * Each capture is stamped with its own VM's clock, so only differences within
 * one capture are compared.
 */

#include <arpa/inet.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "lib/include/stack.h"

namespace {

typedef Protocol<>::Header Header;
typedef PTP<Protocol<>>::Frame Clock_Frame;
typedef Smart_Data<Protocol<>> Smart;

const unsigned int HEADERS = sizeof(Ethernet::Header) + sizeof(Header);
const unsigned int MESSAGE_SIZE = HEADERS + sizeof(Smart::Response);
const std::uint32_t WARMUP = 2;    // responses per source not timed
const std::size_t RSUS = 5;        // four quadrants and the central one
const std::size_t INTRUDERS = 1;   // the vehicle with another secret
const long long SKEW_LIMIT_NS = 5000000;

struct Layout {
    unsigned int frames = 0;
    unsigned int ours = 0;
    unsigned int not_broadcast = 0;
    unsigned int malformed = 0;
    unsigned int unknown = 0;     // neither Interest nor Response
    unsigned int untyped = 0;     // Interest or Response not sent to a type's port
    unsigned int by_ip = 0;
    unsigned int leaked = 0;      // addressed to the vehicle that sent it
    unsigned int unplaced = 0;    // application frame with no quadrant
    unsigned int repeated = 0;    // two frames of one agent with one timestamp
    unsigned int untagged = 0;    // application frame with no MAC
    std::set<std::string> sources;
    std::map<std::pair<std::string, long long>, std::string> stamps;
    std::map<unsigned int, long long> first_stamp;  // by vehicle
    std::map<std::pair<std::uint32_t, unsigned char>, unsigned int> smart;
    std::map<std::pair<std::uint32_t, unsigned char>, std::string> example;
};

// A PTP exchange: the vehicle that asked and the request's sequence number.
typedef std::pair<unsigned int, unsigned int> Exchange;

struct Capture {
    int owner = -1;  // the vehicle whose frames show up twice (out and echoed)
    std::map<std::pair<std::uint64_t, long long>, unsigned int> seen;
    std::map<Exchange, std::int64_t> requests;
    std::map<Exchange, std::int64_t> replies;
    std::map<unsigned int, std::vector<long long>> lateness;  // by sender
};

std::string text(const Ethernet::Address &address) {
    const unsigned char *b = address.bytes();
    char out[18];
    std::snprintf(out, sizeof(out), "%02x:%02x:%02x:%02x:%02x:%02x", b[0], b[1], b[2], b[3], b[4],
                  b[5]);
    return out;
}

const char *name(std::uint32_t type) {
    switch (type) {
        case TEDS::DISTANCE:
            return "DISTANCE";
        case TEDS::VELOCITY:
            return "VELOCITY";
        case TEDS::ANGULAR_VELOCITY:
            return "ANGULAR_VELOCITY";
        case TEDS::TEMPERATURE:
            return "TEMPERATURE";
        case TEDS::PRESSURE:
            return "PRESSURE";
        case TEDS::VOLTAGE:
            return "VOLTAGE";
    }
    return "?";
}

// I = {origin, timestamp, type, period, MAC} or R = {origin, timestamp, type, value, MAC}.
std::string decode(const Ethernet::Address &origin, const Header &header, unsigned char kind,
                   std::uint32_t field) {
    char out[200];
    if (kind == Smart::INTEREST) {
        std::snprintf(out, sizeof(out), "I = {%s/%u, %lld ns, %s, period %u us, MAC %016llx}",
                      text(origin).c_str(), static_cast<unsigned int>(header.from()),
                      static_cast<long long>(header.timestamp()), name(header.to()), field,
                      header.tag());
    } else {
        std::snprintf(out, sizeof(out), "R = {%s/%u, %lld ns, %s, value %d, MAC %016llx}",
                      text(origin).c_str(), static_cast<unsigned int>(header.from()),
                      static_cast<long long>(header.timestamp()), name(header.to()),
                      static_cast<std::int32_t>(field), header.tag());
    }
    return out;
}

void first(std::map<Exchange, std::int64_t> *into, const Exchange &key, std::int64_t at) {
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
    unsigned short prot = ntohs(ethernet.prot);
    if (prot == 0x0800 || prot == 0x0806) {
        ++layout->by_ip;
    }
    if (prot != Protocol<>::PROTO) {
        return;
    }
    ++layout->ours;
    if (ethernet.dst != Ethernet::Address::BROADCAST) {
        ++layout->not_broadcast;
    }
    layout->sources.insert(text(ethernet.src));
    if (size < HEADERS) {
        ++layout->malformed;
        return;
    }

    Header header;
    std::memcpy(&header, frame + sizeof(Ethernet::Header), sizeof(header));
    unsigned int sender = ethernet.src.bytes()[Ethernet::ADDRESS_SIZE - 1];
    std::string bytes(reinterpret_cast<const char *>(frame), size);
    auto key = std::make_pair(text(ethernet.src) + "/" + std::to_string(header.from()),
                              header.timestamp());
    auto stamp = layout->stamps.emplace(key, bytes);
    if (!stamp.second && stamp.first->second != bytes) {
        ++layout->repeated;
    }

    if (header.to() == Protocol<>::PORT_PTP) {
        if (size >= HEADERS + sizeof(Clock_Frame)) {
            Clock_Frame clock;
            std::memcpy(&clock, frame + HEADERS, sizeof(clock));
            unsigned int sequence = clock.sequence;
            if (clock.type == PTP<Protocol<>>::REQUEST) {
                first(&capture->requests, Exchange(sender, sequence), at);
            } else if (clock.type == PTP<Protocol<>>::REPLY) {
                unsigned int target = clock.target[Ethernet::ADDRESS_SIZE - 1];
                first(&capture->replies, Exchange(target, sequence), at);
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
    if (header.tag() == 0) {
        ++layout->untagged;
    }
    unsigned char kind = frame[HEADERS];
    if (kind != Smart::INTEREST && kind != Smart::RESPONSE) {
        ++layout->unknown;
    }
    const std::uint32_t types[] = {TEDS::DISTANCE, TEDS::VELOCITY, TEDS::ANGULAR_VELOCITY,
                                   TEDS::TEMPERATURE, TEDS::PRESSURE, TEDS::VOLTAGE};
    if (std::find(std::begin(types), std::end(types), header.to()) == std::end(types)) {
        ++layout->untyped;
    } else if (stamp.second && (kind == Smart::INTEREST || kind == Smart::RESPONSE)) {
        std::uint32_t field;
        std::memcpy(&field, frame + HEADERS + 1, sizeof(field));
        auto which = std::make_pair(header.to(), kind);
        ++layout->smart[which];
        if (layout->example[which].empty()) {
            layout->example[which] = decode(ethernet.src, header, kind, ntohl(field));
        }
    }
    capture->lateness[sender].push_back(at * 1000 - header.timestamp());
    auto earliest = layout->first_stamp.find(sender);
    if (earliest == layout->first_stamp.end() || header.timestamp() < earliest->second) {
        layout->first_stamp[sender] = header.timestamp();
    }
    std::uint64_t who = static_cast<std::uint64_t>(sender) << 32 | header.from();
    if (++capture->seen[std::make_pair(who, header.timestamp())] == 2 && capture->owner < 0) {
        capture->owner = static_cast<int>(sender);
    }
}

bool read_capture(const char *path, Layout *layout, Capture *capture) {
    std::FILE *file = std::fopen(path, "rb");
    if (file == nullptr) {
        std::fprintf(stderr, "analyze-capture: cannot open %s\n", path);
        return false;
    }
    unsigned char header[24];
    std::uint32_t magic = 0;
    if (std::fread(header, 1, sizeof(header), file) == sizeof(header)) {
        std::memcpy(&magic, header, sizeof(magic));
    }
    bool swapped = magic == 0xD4C3B2A1u || magic == 0x4D3CB2A1u;
    bool nanoseconds = magic == 0xA1B23C4Du || magic == 0x4D3CB2A1u;
    if (!swapped && magic != 0xA1B2C3D4u && magic != 0xA1B23C4Du) {
        std::fprintf(stderr, "analyze-capture: %s is not a pcap file\n", path);
        std::fclose(file);
        return false;
    }

    unsigned char record[16];
    std::vector<unsigned char> frame;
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
        if (field[2] == 0 || field[2] > sizeof(Ethernet::Frame)) {
            std::fprintf(stderr, "analyze-capture: %s holds a %u byte frame\n", path, field[2]);
            std::fclose(file);
            return false;
        }
        frame.resize(field[2]);
        if (std::fread(frame.data(), 1, field[2], file) != field[2]) {
            std::fprintf(stderr, "analyze-capture: %s is truncated\n", path);
            std::fclose(file);
            return false;
        }
        collect(layout, capture, frame.data(), field[2], at);
    }
    std::fclose(file);
    return true;
}

// The owner's request and the reply, both seen by the same capture.
void round_trips(const Capture &capture, std::vector<double> *samples) {
    for (const auto &reply : capture.replies) {
        auto request = capture.requests.find(reply.first);
        if (static_cast<int>(reply.first.first) == capture.owner &&
            request != capture.requests.end() && reply.second >= request->second) {
            samples->push_back((reply.second - request->second) / 1000.0);
        }
    }
}

// How far apart the senders' clocks look from one capture: the spread of the
// median delay between stamp and sighting.
long long skew(const Capture &capture) {
    std::vector<long long> medians;
    for (const auto &sender : capture.lateness) {
        if (static_cast<int>(sender.first) == capture.owner || sender.second.size() < 10) {
            continue;
        }
        std::vector<long long> sorted = sender.second;
        std::sort(sorted.begin(), sorted.end());
        medians.push_back(sorted[sorted.size() / 2]);
    }
    if (medians.empty()) {
        return 0;
    }
    auto range = std::minmax_element(medians.begin(), medians.end());
    return *range.second - *range.first;
}

void print(std::vector<double> samples) {
    if (samples.empty()) {
        return;
    }
    std::sort(samples.begin(), samples.end());
    double total = 0;
    for (double s : samples) {
        total += s;
    }
    double mean = total / samples.size();
    double squares = 0;
    for (double s : samples) {
        squares += (s - mean) * (s - mean);
    }
    double deviation = samples.size() > 1 ? std::sqrt(squares / (samples.size() - 1)) : 0;
    double p95 = samples[(samples.size() * 95 + 99) / 100 - 1];
    std::printf("  samples %zu  min %.3f ms  mean %.3f ms  p95 %.3f ms  max %.3f ms  stddev %.3f "
                "ms\n",
                samples.size(), samples.front(), mean, p95, samples.back(), deviation);
}

int fail(const char *what, unsigned int count) {
    std::fprintf(stderr, "analyze-capture: %u %s\n", count, what);
    return 1;
}

}  // namespace

int main(int argc, char *argv[]) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: analyze-capture <capture.pcap>... < report.txt\n");
        return 1;
    }

    Layout layout;
    std::vector<double> rtt;
    long long worst_skew = 0;
    for (int i = 1; i < argc; ++i) {
        Capture capture;
        if (!read_capture(argv[i], &layout, &capture)) {
            return 1;
        }
        if (capture.owner < 0) {
            std::fprintf(stderr, "analyze-capture: %s has no frame of its own vehicle\n", argv[i]);
            return 1;
        }
        round_trips(capture, &rtt);
        worst_skew = std::max(worst_skew, skew(capture));
    }

    std::size_t fleet = static_cast<std::size_t>(argc - 1);
    if (layout.ours == 0) {
        return fail("frames of our protocol", 0);
    }
    if (layout.not_broadcast) {
        return fail("frames not sent to ff:ff:ff:ff:ff:ff", layout.not_broadcast);
    }
    if (layout.malformed) {
        return fail("frames shorter than a message", layout.malformed);
    }
    if (layout.unknown) {
        return fail("application frames neither Interest nor Response", layout.unknown);
    }
    if (layout.by_ip) {
        return fail("frames carried IPv4 or ARP", layout.by_ip);
    }
    if (layout.untyped) {
        return fail("application frames not sent to a TEDS type's port", layout.untyped);
    }
    if (layout.leaked) {
        return fail("frames for their own vehicle went out on the wire", layout.leaked);
    }
    if (layout.repeated) {
        return fail("frames reuse a timestamp of the same agent", layout.repeated);
    }
    if (layout.unplaced) {
        return fail("application frames carry no quadrant", layout.unplaced);
    }
    if (layout.untagged) {
        return fail("application frames carry no MAC", layout.untagged);
    }
    if (layout.sources.size() != fleet + RSUS + INTRUDERS) {
        return fail("distinct senders on the bus, not one per vehicle, RSU and intruder",
                    static_cast<unsigned int>(layout.sources.size()));
    }
    if (worst_skew > SKEW_LIMIT_NS) {
        std::fprintf(stderr, "analyze-capture: clocks %.3f ms apart seen from one capture\n",
                     worst_skew / 1e6);
        return 1;
    }
    if (rtt.empty()) {
        return fail("PTP requests paired with their reply", 0);
    }

    std::printf("captures: %d files, %u frames, %u of protocol 0x%04x, all broadcast, from",
                argc - 1, layout.frames, layout.ours, Protocol<>::PROTO);
    for (const std::string &source : layout.sources) {
        std::printf(" %s", source.c_str());
    }
    std::printf("\ncaptures: no frame for its own vehicle left it, every one went to its type, no agent reused a timestamp\n");
    std::printf("captures: clocks seen from one capture at most %.3f ms apart\n", worst_skew / 1e6);

    unsigned int interests = 0;
    unsigned int responses = 0;
    std::printf("smart data on the wire, each frame once, with the first of each kind:\n");
    for (const auto &count : layout.smart) {
        std::uint32_t type = count.first.first;
        if (count.first.second == Smart::INTEREST) {
            interests += count.second;
            std::printf("  %-16s %6u interests  %s\n", name(type), count.second,
                        layout.example[count.first].c_str());
        } else {
            responses += count.second;
            std::printf("  %-16s %6u responses  %s\n", name(type), count.second,
                        layout.example[count.first].c_str());
        }
    }
    if (interests == 0 || responses == 0) {
        return fail("interests or responses between vehicles", 0);
    }

    std::vector<double> inside;
    std::vector<double> between;
    std::vector<double> delays;
    std::map<unsigned int, long long> synchronized_at;
    std::map<unsigned int, long long> disagreement;
    std::map<unsigned int, long long> crossing;
    char line[256];
    while (std::fgets(line, sizeof(line), stdin) != nullptr) {
        unsigned int vm = 0;
        unsigned int count = 0;
        int own = 0;
        long long a = 0;
        long long b = 0;
        long long c = 0;
        if (std::sscanf(line, "LATENCY vm=%u inside=%d seq=%u ns=%lld", &vm, &own, &count, &a) ==
            4) {
            if (count >= WARMUP) {
                (own ? inside : between).push_back(a / 1e6);
            }
        } else if (std::sscanf(line,
                               "PTP vm=%u synchronized samples=%u delay_ns=%lld period_ms=%lld "
                               "at_ns=%lld",
                               &vm, &count, &a, &b, &c) == 5) {
            delays.push_back(a / 1e6);
            synchronized_at[vm] = c;
            std::printf("ptp: vm%u synchronised after %u exchanges, delay %.3f ms, period %lld ms\n",
                        vm, count, a / 1e6, b);
        } else if (std::sscanf(line,
                               "PTP vm=%u corrections=%u median_offset_ns=%lld "
                               "largest_offset_ns=%lld median_delay_ns=%lld",
                               &vm, &count, &a, &b, &c) == 5) {
            disagreement[vm] = count > 0 ? a : -1;
            crossing[vm] = c;
        }
    }

    if (synchronized_at.size() != fleet) {
        return fail("vehicles reported their PTP synchronised",
                    static_cast<unsigned int>(synchronized_at.size()));
    }
    for (const auto &vehicle : synchronized_at) {
        unsigned int vm = vehicle.first;
        auto earliest = layout.first_stamp.find(vm);
        if (earliest == layout.first_stamp.end() || earliest->second < vehicle.second) {
            std::fprintf(stderr, "analyze-capture: vm%u sent before it was synchronised\n", vm);
            return 1;
        }
        // The median correction has to stay under what a message takes to cross.
        auto corrected = disagreement.find(vm);
        if (corrected == disagreement.end() || corrected->second < 0 ||
            corrected->second > crossing[vm]) {
            std::fprintf(stderr, "analyze-capture: vm%u's clock strays from the RSU's\n", vm);
            return 1;
        }
    }
    std::printf("ptp: every vehicle sent only after synchronising, and stays within a crossing "
                "of its RSU\n");

    if (inside.empty() || between.empty()) {
        return fail("latency samples from the sensors", 0);
    }
    std::size_t early = std::count_if(between.begin(), between.end(), [](double v) { return v < 0; });
    if (early * 20 > between.size()) {
        return fail("responses between vehicles arrived before they were sent",
                    static_cast<unsigned int>(early));
    }
    std::printf("stamps: %zu of %zu responses between vehicles arrived before they were sent\n",
                early, between.size());

    std::printf("round trip vehicle-RSU (PTP, one capture, no clock involved):\n");
    print(rtt);
    std::printf("latency between vehicles, one way (sensor responses, synchronised clocks):\n");
    print(between);
    std::printf("latency inside a vehicle, one way (its ECU's responses, shared memory):\n");
    print(inside);
    std::printf("one-way delay each PTP measured while calibrating:\n");
    print(delays);
    return 0;
}
