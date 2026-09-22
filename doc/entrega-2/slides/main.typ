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

#set text(lang: "pt", size: 14pt)
#set par(justify: true)

// Exibe um diagrama centralizado, ocupando a maior parte do slide.
#let dgm(path, h: 82%) = align(center + horizon, image(path, width: 100%, height: h, fit: "contain"))

= Da P1 à P2

== O que mudou

*Reentrega da P1*, fechando o que a correção apontou:
- Concorrência: nenhum `std::atomic`. O erro era o dado morar na memória privada de cada processo; entre threads de um processo, `Semaphore` e `std::mutex` bastam.
- Empacotamento: a biblioteca virou um arquivo estático, `libvehicle.a`.
- Nenhuma verificação de estado impossível, e cada decisão com um teste que a prova.

*P2*, a mesma API dentro do veículo:
- A `Engine` ganhou um segundo meio: memória compartilhada System V, produtor-consumidor.
- `M = {origin, payload}`, com a origem tirada dos cabeçalhos que já viajam.
- Seis formas de endereço, cada uma uma forma de comunicação.
- Testes com processos de verdade, cada um verificado por mutação.

= Mudanças da reentrega da P1

== Concorrência: o escopo decide a primitiva

#align(center)[
  #table(
    columns: 4,
    align: left,
    stroke: 0.5pt,
    inset: 8pt,
    [], [*P1*], [*Reentrega*], [*P2*],
    [*Quem*], [os componentes], [thread da NIC × threads da aplicação], [os processos de um veículo],
    [*Onde*], [memória privada de cada processo], [memória do processo], [segmento System V],
    [*Com*], [`std::atomic`], [`Semaphore` (pshared 0), `std::mutex`], [`Semaphore` (pshared 1) no segmento],
  )
]

O erro da P1 não era o tipo: cada processo tinha a sua cópia da variável, e nenhum outro a enxergava.

== Empacotamento: biblioteca estática

#dgm("assets/p1-biblioteca.png")

= Mudanças da P2

== `Engine` com dois meios

#dgm("assets/p2-engine.png")

== Barramento: uma caixa por processo

#dgm("assets/p2-barramento.png")

== Quem cria o barramento

#dgm("assets/p2-entrada.png", h: 77%)

Só `shmget` funciona aqui: a imagem não monta `/dev/shm`, e `shm_open` falha com ENOENT dentro da VM.

== Um quadro entre irmãos, e a caixa cheia

#dgm("assets/p2-sequencia.png", h: 77%)

Quem escreve nunca espera quem lê: a caixa cheia recusa, e o `send` devolve falha.

== Endereços: cada forma é uma forma de comunicação

#align(center)[
  #table(
    columns: 3,
    align: left,
    stroke: 0.5pt,
    inset: 8pt,
    [*Endereço*], [*Alcança*], [*No fio?*],
    [{MAC próprio, porta}], [um componente deste veículo], [não],
    [{MAC próprio, PORT_ANY}], [todos deste veículo], [não],
    [{MAC de outro, porta}], [um componente de outro veículo], [sim],
    [{MAC de outro, PORT_ANY}], [todos de outro veículo], [sim],
    [{broadcast, porta}], [aquele papel em todos os veículos], [sim],
    [{broadcast, PORT_ANY}], [todos], [sim],
  )
]

No fio o destino de enlace é sempre broadcast; o veículo de destino vai no cabeçalho do `Protocol`, e `Protocol::update` descarta o que não é para ele.

== Mensagem `{origin, payload}`

#dgm("assets/p2-mensagem.png")

== Testes que a P2 acrescentou

#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Teste*], [*Falha quando*],
    [três processos: um escreve, dois acordam e leem em ordem], [os semáforos são criados com pshared 0],
    [leitor parado: a caixa aceita 64 e recusa o 65º], [a recusa devolve true],
    [quatro processos escrevendo ao mesmo tempo na mesma caixa], [o produtor não toma o lock],
    [um envio por linha da tabela de endereços], [o Protocol não filtra o veículo, ou o quadro local vai com MAC broadcast],
  )
]

A frota continua exigindo que cada um dos 25 componentes ouça os outros 24.

= Latência

== Dois caminhos, duas medições

#align(center)[
  #table(
    columns: 7,
    align: center,
    stroke: 0.5pt,
    inset: 7pt,
    [*Caminho*], [*Amostras*], [*Mín.*], [*Média*], [*P95*], [*Máx.*], [*Desvio*],
    [entre veículos], [360], [1,096 ms], [4,730 ms], [9,658 ms], [27,434 ms], [3,130 ms],
    [dentro do veículo], [90], [0,391 ms], [5,759 ms], [15,139 ms], [19,224 ms], [4,495 ms],
  )
]

- Entre veículos: da captura de quem perguntou, só ECUs remotos.
- Dentro do veículo: o sensor mede com `CLOCK_MONOTONIC`, e o carimbo volta na própria resposta.
- Medido com TCG (x86 emulado num Apple M2); com KVM a P1 deu cerca de 2 ms.

== Gráfico de dispersão

#align(center)[
  #figure(
    image("assets/rtt.pdf", width: 100%, height: 84%, fit: "contain"),
  )
]
