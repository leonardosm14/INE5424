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

== O que mudou na reentrega da P1

- Concorrência: nenhum `std::atomic`. O erro era o dado morar na memória privada de cada processo; entre threads de um processo, `Semaphore` e `std::mutex` bastam.
- Empacotamento: a biblioteca virou um arquivo estático, `libvehicle.a`.
- Nenhuma verificação de estado impossível, e cada decisão com um teste que a prova.

== O que a P2 trouxe

- Uma segunda `Engine`, de memória compartilhada System V, produtor-consumidor, para os componentes.
- O veículo virou o gateway: o único processo com raw socket, que liga a memória ao fio.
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

== Duas `Engines` e o gateway

#dgm("assets/p2-engine.png", h: 60%)

- Componentes: `NIC<Shared_Engine>`, sem socket.
- Gateway do veículo: entra no barramento e é o único com a `Engine` do raw socket; manda ao fio tudo menos o que é para o próprio MAC, e traz do fio para todos.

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

== Testes do barramento, cada um quebrado de propósito

#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Teste*], [*Falha quando*],
    [três processos: um escreve, dois acordam e leem em ordem], [os semáforos são criados com pshared 0],
    [um leitor parado, um ativo: o 65º é recusado só para o parado], [a recusa devolve true, ou a caixa espera vaga],
    [quatro processos escrevendo na mesma caixa ao mesmo tempo], [o produtor não toma o lock],
    [cinco processos criando o barramento no mesmo instante], [o semáforo de entrada perde o IPC_EXCL],
    [caixa sem dono, e membro além do limite], [o produtor escreve nela, ou o limite some],
  )
]

== Testes da pilha e do gateway

#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Teste*], [*Falha quando*],
    [a pilha inteira sobre a Shared_Engine, entre dois processos], [a Shared_Engine não escreve no barramento],
    [o gateway sobre um fio de teste], [ele manda o quadro local ao fio, ou não entrega o que vem de fora],
    [um envio por forma de endereço, entre três hosts], [o Protocol não filtra o veículo, ou o quadro local vai com MAC broadcast],
  )
]

Na frota, nenhum componente tem socket: ouvir os 20 componentes remotos prova o gateway nos dois sentidos.

= Latência

== Dois caminhos, duas medições

#align(center)[
  #table(
    columns: 7,
    align: center,
    stroke: 0.5pt,
    inset: 7pt,
    [*Caminho*], [*Amostras*], [*Mín.*], [*Média*], [*P95*], [*Máx.*], [*Desvio*],
    [entre veículos], [360], [1,790 ms], [8,646 ms], [19,279 ms], [42,353 ms], [5,732 ms],
    [dentro do veículo], [90], [0,357 ms], [9,498 ms], [32,969 ms], [36,884 ms], [9,738 ms],
  )
]

- Entre veículos: da captura de quem perguntou, só ECUs remotos.
- Dentro do veículo: o sensor mede com `CLOCK_MONOTONIC`, e o carimbo volta na própria resposta.
- Medido com TCG (x86 emulado num Apple M2), com o salto pelo gateway; com KVM a P1 deu cerca de 2 ms.

== Gráfico de dispersão

#align(center)[
  #figure(
    image("assets/rtt.pdf", width: 100%, height: 84%, fit: "contain"),
  )
]
