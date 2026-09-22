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

== O escopo decide a primitiva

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

- Componentes: `NIC<Shared_Engine>`, sem socket.
- Gateway do veículo: entra no barramento e é o único com a `Engine` do raw socket; manda ao fio tudo menos o que é para o próprio MAC, e traz do fio para todos.

== Uma caixa por processo

#dgm("assets/p2-barramento.png", h: 70%)

O produtor-consumidor de Dijkstra, uma caixa por leitor, com todos os semáforos `pshared = 1` dentro do segmento.

== Quem cria o barramento

#dgm("assets/p2-entrada.png", h: 77%)

Só `shmget` funciona aqui: a imagem não monta `/dev/shm`, e `shm_open` falha com ENOENT dentro da VM.

== Quadro entre irmãos

#dgm("assets/p2-sequencia.png", h: 77%)

Quem escreve nunca espera quem lê: a caixa cheia recusa, e o `send` devolve falha.

== Endereço = forma de comunicação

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

== Testes do barramento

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
    [uma rajada do fio atrás de um aviso só], [o gateway lê um quadro por acordada],
    [um envio por forma de endereço, entre três hosts], [o Protocol não filtra o veículo, ou o quadro local vai com MAC broadcast],
    [na frota, cada mensagem recebida], [a origem entregue não é a porta que o remetente escreveu],
  )
]
]


= Diagramas

== Classes: a aplicação

#dgm("assets/diagrama-de-classes-aplicacao.png", h: 84%)

== Classes: a fachada

#dgm("assets/diagrama-de-classes-fachada.png", h: 84%)

== Classes: a pilha

#dgm("assets/diagrama-de-classes-pilha.png", h: 84%)

== Classes: as duas Engines

#dgm("assets/diagrama-de-classes-engine.png", h: 84%)

== Classes: Observer condicional

#dgm("assets/diagrama-de-classes-observer-condicional.png", h: 84%)

== Classes: Observer concorrente

#dgm("assets/diagrama-de-classes-observer-concorrente.png", h: 84%)

== Classes: dados

#dgm("assets/diagrama-de-classes-dados.png", h: 84%)

== Envio: da aplicação à NIC

#dgm("assets/sequencia-envio-de-mensagem.png", h: 84%)

== Envio: da NIC ao fio

#dgm("assets/sequencia-envio-ao-fio.png", h: 84%)

== Recepção: do fio à NIC

#dgm("assets/sequencia-recepcao-assincrona-1.png", h: 84%)

== Recepção: da NIC à aplicação

#dgm("assets/sequencia-recepcao-assincrona-2.png", h: 84%)

== Subida da pilha

#dgm("assets/sequencia-subida-da-pilha.png", h: 84%)

== Descida da pilha

#dgm("assets/sequencia-descida-da-pilha.png", h: 84%)

== A vida do gateway

#dgm("assets/p2-gateway-vida.png", h: 84%)

== Medição de latência

#dgm("assets/sequencia-medicao-de-latencia.png", h: 84%)

= Latência

== Dois caminhos, duas medições

#align(center)[
  #table(
    columns: 7,
    align: center,
    stroke: 0.5pt,
    inset: 7pt,
    [*Caminho*], [*Amostras*], [*Mín.*], [*Média*], [*P95*], [*Máx.*], [*Desvio*],
    [entre veículos], [360], [0,738 ms], [2,188 ms], [3,819 ms], [5,606 ms], [0,853 ms],
    [dentro do veículo], [90], [0,073 ms], [0,662 ms], [1,163 ms], [4,316 ms], [0,498 ms],
  )
]

- Entre veículos: da captura de quem perguntou, só ECUs remotos.
- Dentro do veículo: o sensor mede com `CLOCK_MONOTONIC`, e o carimbo volta na própria resposta.
- 5 capturas, 6768 quadros vistos; 6528 do protocolo `0x88b5`, todos para `ff:ff:ff:ff:ff:ff`.
- Origens observadas no fio: `02:00:00:00:00:01` a `02:00:00:00:00:05`.

== Gráfico de dispersão

#align(center)[
  #figure(
    image("assets/rtt.pdf", width: 100%, height: 84%, fit: "contain"),
  )
]
