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
  count: none
)

// Afasta o rodapé da borda inferior do slide (o tema usa um descent fixo pequeno).
#set page(footer-descent: 0.3cm)

#set text(lang: "pt", size: 14pt)
#set par(justify: true)

// Exibe um diagrama centralizado, ocupando a maior parte do slide.
#let dgm(path, h: 80%) = align(center + horizon, image(path, width: 100%, height: h, fit: "contain"))

= Da P1 à P2

== O que mudou na reentrega da P1

#v(5em)
- Concorrência: nenhum `std::atomic`. O erro era o dado morar na memória privada de cada processo; entre threads de um processo, `Semaphore` e `std::mutex` bastam.
- Empacotamento: a biblioteca virou um arquivo estático, `libvehicle.a`.
- Nenhuma verificação de estado impossível, e cada decisão com um teste que a prova.

== O que a P2 trouxe

#v(3em)
- Uma segunda `Engine`, de memória compartilhada System V, produtor-consumidor, para os componentes.
- O veículo virou o gateway: o único processo com raw socket, que liga a memória ao enlace.
- `M = {origin, payload}`, com a origem tirada dos cabeçalhos que já viajam.
- Seis formas de endereço, cada uma uma forma de comunicação.
- Testes com processos de verdade, cada um verificado por mutação.

= Mudanças da reentrega da P1

== O escopo decide a primitiva

#v(1em)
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

== Biblioteca estática

#dgm("assets/p1-biblioteca.png")

= Mudanças da P2

== Duas `Engines` e o gateway

#dgm("assets/p2-engine.png", h: 60%)

- Os componentes usam `NIC<Shared_Engine>` e não abrem socket.
- O gateway do veículo é o único processo com a `Engine` do raw socket: encaminha ao enlace todo quadro cujo destino não seja o próprio MAC e entrega a todos os componentes o que chega do enlace.

== Classes: as duas Engines

#dgm("assets/diagrama-de-classes-engine.png", h: 80%)

== Gateway

#dgm("assets/p2-gateway-vida.png", h: 100%)

== Uma caixa por processo

#dgm("assets/p2-barramento.png", h: 70%)

Produtor-consumidor sobre memória compartilhada: cada leitor tem sua própria caixa, e todos os semáforos ficam no segmento com `pshared = 1`, o que os torna visíveis entre processos.

== Quem cria o barramento

#dgm("assets/p2-entrada.png", h: 77%)

Só `shmget` funciona no ambiente: a imagem da VM não monta `/dev/shm`, então `shm_open` falha com `ENOENT`.

== Quadro entre processos locais

#dgm("assets/p2-sequencia.png", h: 77%)

O produtor nunca bloqueia à espera do consumidor: se a caixa está cheia, a escrita é recusada e `send` retorna falha.

== Envio: da NIC ao enlace

#dgm("assets/sequencia-envio-ao-fio.png", h: 80%)

== Endereço = forma de comunicação

#align(center)[
  #table(
    columns: 3,
    align: left,
    stroke: 0.5pt,
    inset: 8pt,
    [*Endereço*], [*Alcança*], [*No enlace?*],
    [{MAC próprio, porta}], [um componente deste veículo], [não],
    [{MAC próprio, PORT_ANY}], [todos deste veículo], [não],
    [{MAC de outro, porta}], [um componente de outro veículo], [sim],
    [{MAC de outro, PORT_ANY}], [todos de outro veículo], [sim],
    [{broadcast, porta}], [aquele papel em todos os veículos], [sim],
    [{broadcast, PORT_ANY}], [todos], [sim],
  )
]

No enlace, o MAC de destino é sempre broadcast; o veículo de destino viaja no cabeçalho do `Protocol`, e `Protocol::update` descarta o quadro que não é para ele.

== Mensagem `{origin, payload}`

#dgm("assets/p2-mensagem.png")

== Classes: dados
#v(-0.6em)
#dgm("assets/diagrama-de-classes-dados.png", h: 100%)

== Classes: a aplicação

#v(-0.6em)
#dgm("assets/diagrama-de-classes-aplicacao.png", h:100%)

== Classes: Observer condicional

#dgm("assets/diagrama-de-classes-observer-condicional.png", h: 80%)

== Classes: Observer concorrente

#dgm("assets/diagrama-de-classes-observer-concorrente.png", h: 80%)

== Testes do barramento

#v(1em)
#text(size: 12pt)[
#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 6pt,
    [*Teste*], [*Falha quando*],
    [três processos: um escreve, dois acordam e leem em ordem], [os semáforos são criados com pshared 0],
    [um leitor parado, um ativo: o 65º é recusado só para o parado], [a recusa devolve true, ou a caixa espera vaga],
    [quatro processos escrevendo na mesma caixa ao mesmo tempo], [o produtor não toma o lock],
    [cinco processos criando o barramento no mesmo instante], [o semáforo de entrada perde o IPC_EXCL],
    [um processo entrando leva um sinal no meio], [o semop interrompido não é repetido],
    [caixa sem dono, e membro além do limite], [o produtor escreve nela, ou o limite some],
  )
]
]

== Testes da pilha e do gateway

#v(1.5em)
#text(size: 12pt)[
#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 6pt,
    [*Teste*], [*Falha quando*],
    [a pilha inteira sobre a Shared_Engine, entre dois processos], [a Shared_Engine não escreve no barramento],
    [um veículo inteiro: dois componentes e o gateway], [o quadro local sai, ou o de fora não chega com a sua origem],
    [uma rajada do enlace atrás de um aviso só], [o gateway lê um quadro por acordada],
    [um envio por forma de endereço, entre três hosts], [o Protocol não filtra o veículo, ou o quadro local vai com MAC broadcast],
    [na frota, cada mensagem recebida], [a origem entregue não é a porta que o remetente escreveu],
  )
]
]

= Latência

== Dois caminhos, duas medições

#align(center)[
  #table(
    columns: 7,
    align: center,
    stroke: 0.5pt,
    inset: 7pt,
    [*Caminho*], [*Amostras*], [*Mín.*], [*Média*], [*P95*], [*Máx.*], [*Desvio*],
    [veículos], [360], [0,738 ms], [2,188 ms], [3,819 ms], [5,606 ms], [0,853 ms],
    [componentes], [90], [0,073 ms], [0,662 ms], [1,163 ms], [4,316 ms], [0,498 ms],
  )
]

- Entre veículos: da captura de quem perguntou, só ECUs remotos.
- Dentro do veículo: o sensor mede com `CLOCK_MONOTONIC`, e o carimbo volta na própria resposta.
- 5 capturas, 6768 quadros vistos; 6528 do protocolo `0x88b5`, todos para `ff:ff:ff:ff:ff:ff`.
- Origens observadas no enlace: `02:00:00:00:00:01` a `02:00:00:00:00:05`.

== Gráfico de dispersão

#align(center)[
  #figure(
    image("assets/rtt.pdf", width: 100%, fit: "contain"),
  )
]
