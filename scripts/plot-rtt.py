#!/usr/bin/env python3
"""Gera o gráfico de dispersão (scatter) de RTT a partir das capturas PCAP.

Pareia as mesmas perguntas/respostas que tests/analyze-capture.cpp: dentro da
captura de cada veículo, casa a leitura publicada pelo seu sensor (KIND_DATA) com
a resposta de cada ECU remoto (KIND_REPLY) de mesma sequência, e reporta a ida-e-volta
em milissegundos. Como os relógios de duas capturas não são comparáveis, cada
ida-e-volta é medida inteiramente dentro da captura do veículo que perguntou.
"""

import argparse
import struct
from collections import defaultdict


ETHERNET_HEADER = 14
CHANNEL_HEADER = 12
PAYLOAD = 21
CHANNEL_PROTOCOL = 0x88B5
ROLE_SENSOR = 1
KIND_DATA = 1
KIND_REPLY = 2
WARMUP_MESSAGES = 2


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
        questions = {}
        answers = {}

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
            kind, vehicle, origin, port, sequence, _, _ = struct.unpack(
                "!BBBHIiQ", frame[ETHERNET_HEADER + CHANNEL_HEADER:][:PAYLOAD]
            )
            identity = kind, vehicle, origin, port, sequence
            occurrences[identity] += 1
            if occurrences[identity] == 2 and owner is None:
                owner = vehicle

            if kind == KIND_DATA and port == ROLE_SENSOR:
                questions.setdefault((vehicle, sequence), timestamp)
            elif kind == KIND_REPLY:
                answers.setdefault((origin, sequence, vehicle), timestamp)

    if owner is None:
        raise ValueError(f"{path}: sem quadro repetido do veiculo dono")

    return [
        (vehicle, sequence, responder, (reply - questions[vehicle, sequence]) / 1000)
        for (vehicle, sequence, responder), reply in sorted(answers.items())
        if vehicle == owner and responder != owner and sequence >= WARMUP_MESSAGES
        and (vehicle, sequence) in questions and reply >= questions[vehicle, sequence]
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

    rtts = [sample[3] for sample in samples]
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
