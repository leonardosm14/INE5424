#import "@preview/diatypst:0.9.1": *

#show: slides.with(
  title: "Comunicação em Sistemas Autônomos Críticos",
  subtitle: "Apresentação 2 - M6",
  date: "2026",
  authors: ("Leonardo de Sousa Marques", "Pedro Henrique Gimenez", "Thayse Estevo Teixeira"),
  layout: "medium",
  ratio: 16/9,
  title-color: blue.darken(40%),
  toc: false,
)

#set text(lang: "pt", size: 11pt)
#set par(justify: true)

// Exibe um diagrama centralizado, ocupando a maior parte do slide.
#let dgm(path, h: 82%) = align(center + horizon, image(path, width: 100%, height: h, fit: "contain"))

= Da P1 à P2

== O que mudou

Houve duas rodadas de mudança desde a versão apresentada na P1.

*Reentrega da P1* — fechou as pendências apontadas na correção:
- Concorrência: `std::atomic` foi removido de toda a biblioteca (contadores, posse dos buffers, fila do Observer, flags da NIC); o que precisa de exclusão passou a semáforo/mutex.
- Empacotamento: a biblioteca passou a ser um arquivo estático, `libvehicle.a`.
- Robustez: `try`/`catch` removido, e cada decisão de projeto passou a ser provada por teste.

*P2* — estende a mesma API para dentro do veículo:
- Uma segunda `Engine`, por memória compartilhada System V, no modelo produtor-consumidor.
- A mensagem passa a ser `M = {origin, payload}`, e o envio pode ser dirigido, não só broadcast.

= Mudanças da reentrega da P1

== Concorrência: de `std::atomic` a semáforos

#dgm("assets/p1-concorrencia.png")

== Empacotamento: biblioteca estática

#dgm("assets/p1-biblioteca.png")

= Mudanças da P2

== `Engine` com dois meios de transporte

#dgm("assets/p2-engine.png")

== Mensagem `{origin, payload}` e envio dirigido

#dgm("assets/p2-mensagem.png")

== Barramento produtor-consumidor

#dgm("assets/p2-barramento.png")

== Sequência: troca dentro da mesma VM

#dgm("assets/p2-sequencia.png", h: 82%)

== Filtro de endereço físico no barramento

#dgm("assets/p2-filtro.png", h: 82%)

= Latência

== Medição de RTT

Round-Trip Time: do envio da leitura do sensor à resposta do ECU remoto, pareados dentro da
captura de quem perguntou. As capturas não compartilham relógio, então cada ida-e-volta é medida
numa única captura. O script `scripts/plot-rtt.py` reproduz o mesmo pareamento do analisador e
gera o gráfico de dispersão a partir dos PCAPs.

#align(center)[
  #table(
    columns: 6,
    align: center,
    stroke: 0.5pt,
    inset: 7pt,

    [*Amostras*], [*Mínimo*], [*Média*], [*P95*], [*Máximo*], [*Desvio padrão*],
    [440], [0.042 ms], [2.301 ms], [4.932 ms], [7.184 ms], [1.473 ms],
  )
]

Medido em x86_64 nativo com KVM (i3-1215U, Pop!\_OS 24.04, QEMU 8.2.2). Alvo da etapa: abaixo de 10 ms.

== Gráfico de dispersão

#align(center)[
  #figure(
    image("assets/rtt_kvm.pdf", width: 100%, height: 84%, fit: "contain"),
  )
]
