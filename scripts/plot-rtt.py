#!/usr/bin/env python3
"""Gera o gráfico de dispersão (scatter) de RTT a partir das capturas PCAP.

Pareia as mesmas trocas que tests/analyze-capture.cpp: dentro da captura de cada
veículo, casa o pedido de PTP do veículo com a resposta da RSU de mesma sequência,
e reporta a ida-e-volta em milissegundos. Como os relógios de duas capturas não são comparáveis, cada
ida-e-volta é medida inteiramente dentro da captura do veículo que perguntou.
"""

import argparse
import struct
from collections import defaultdict


ETHERNET_HEADER = 14
CHANNEL_HEADER = 20
PAYLOAD = 12
PORT_PTP = 0xFFFE
CHANNEL_PROTOCOL = 0x88B5
PTP_REQUEST = 1
PTP_REPLY = 2


def read_samples(path):
    with open(path, "rb") as capture:
        global_header = capture.read(24)
        formats = {
            b"\xd4\xc3\xb2\xa1": ("<", 1),
            b"\xa1\xb2\xc3\xd4": (">", 1),
            b"\x4d\x3c\xb2\xa1": ("<", 1000),
            b"\xa1\xb2\x3c\x4d": (">", 1000),
        }
        try:
            byte_order, divisor = formats[global_header[:4]]
        except KeyError:
            raise ValueError(f"{path}: formato PCAP desconhecido")

        owner = None
        occurrences = defaultdict(int)
        requests = {}
        replies = {}

        while record := capture.read(16):
            if len(record) != 16:
                raise ValueError(f"{path}: registro PCAP truncado")
            seconds, fraction, length, _ = struct.unpack(f"{byte_order}IIII", record)
            frame = capture.read(length)
            if len(frame) != length:
                raise ValueError(f"{path}: quadro PCAP truncado")
            if (len(frame) < ETHERNET_HEADER + CHANNEL_HEADER + PAYLOAD or
                    struct.unpack("!H", frame[12:14])[0] != CHANNEL_PROTOCOL):
                continue

            timestamp = seconds * 1_000_000 + fraction // divisor
            data = frame[ETHERNET_HEADER + CHANNEL_HEADER:]
            # PTP: tipo, MAC do escravo a quem a resposta se destina, sequência.
            if struct.unpack("!H", frame[22:24])[0] == PORT_PTP:
                kind, target, sequence = struct.unpack("<B6sI", data[:11])
                if kind == PTP_REQUEST:
                    requests.setdefault((frame[11], sequence), timestamp)
                elif kind == PTP_REPLY:
                    replies.setdefault((target[5], sequence), timestamp)
                continue
            identity = struct.unpack("!BBHIi", data[:PAYLOAD])[:4]
            occurrences[identity] += 1
            if occurrences[identity] == 2 and owner is None:
                owner = identity[1]

    if owner is None:
        raise ValueError(f"{path}: sem quadro repetido do veiculo dono")

    return [
        (vehicle, sequence, (reply - requests[vehicle, sequence]) / 1000)
        for (vehicle, sequence), reply in sorted(replies.items())
        if vehicle == owner and (vehicle, sequence) in requests
        and reply >= requests[vehicle, sequence]
    ]


def main():
    import matplotlib.pyplot as plt

    parser = argparse.ArgumentParser(description="Gera PDF de RTT a partir de capturas PCAP")
    parser.add_argument("pcap", nargs="+", help="arquivos PCAP")
    parser.add_argument("-o", "--output", default="rtt.pdf", help="PDF de saida")
    args = parser.parse_args()

    samples = [sample for path in args.pcap for sample in read_samples(path)]
    if not samples:
        raise SystemExit("nenhuma amostra RTT encontrada")

    rtts = [sample[2] for sample in samples]
    plt.rcParams.update({"font.size": 16})
    plt.figure(figsize=(11, 5))
    plt.plot(range(1, len(rtts) + 1), rtts, ".", markersize=5)
    plt.axhline(sum(rtts) / len(rtts), color="tab:red", linestyle="--", label="media")
    plt.xlabel("Amostra")
    plt.ylabel("RTT (ms)")
    plt.title("RTT por amostra")
    plt.grid(alpha=0.3)
    plt.legend()
    plt.tight_layout()
    plt.savefig(args.output, format="pdf")
    print(f"{len(samples)} amostras gravadas em {args.output}")


if __name__ == "__main__":
    main()
