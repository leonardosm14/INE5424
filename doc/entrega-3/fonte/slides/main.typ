#import "@preview/diatypst:0.9.1": *

#show: slides.with(
  title: "Comunicação em Sistemas Autônomos Críticos",
  subtitle: "Apresentação 3 - M6",
  date: "2026",
  authors: ("Leonardo de Sousa Marques", "Pedro Henrique Gimenez", "Thayse Estevo Teixeira"),
  layout: "medium",
  ratio: 16/9,
  title-color: blue.darken(40%),
  toc: false,
)

#set text(lang: "pt", size: 14pt)
#set par(justify: true)
#show grid: set par(justify: false)

#let dgm(path, h: 82%) = align(center + horizon, image(path, width: 100%, height: h, fit: "contain"))

== Da P2 para a P3

- Uma pilha só para todo agente: componente, veículo e RSU usam o mesmo `Communicator`, `Protocol` e NIC.
- O destino vai dentro da `Message`; o `Protocol` decide pelo endereço se ela fica no veículo ou vai ao fio.
- Sem classe `Gateway`: o end-point em `PORT_RCU` ou `PORT_RSU` faz o `Protocol` subir o socket e o PTP.
- Novo: relógio num módulo de kernel, PTP com a RSU como mestre, toda mensagem carimbada pela pilha.

== Visão geral

#dgm("assets/p3-visao-geral.png", h: 80%)

== Onde se decide o caminho

#grid(
  columns: (1.5fr, 1fr),
  gutter: 18pt,
  align(center + horizon, image("assets/sequencia-envio-p3.png", width: 100%, height: 86%, fit: "contain")),
  align(horizon)[
    - O destino vem da `Message`; sem destino, vai para todos.
    - O `if` está no `Protocol`: MAC próprio fica no barramento; o RCU leva o resto ao fio.
    - A aplicação usa dois casos: interno (ECU → sensor do próprio carro) e externo para todos (as leituras).
    - O carimbo entra no `Protocol::send`, nunca na aplicação.
  ],
)

== O relógio: módulo de kernel

#grid(
  columns: (1.15fr, 1fr),
  gutter: 18pt,
  align(horizon, image("assets/modulo-relogio.png", width: 100%)),
  align(horizon)[
    - `/dev/so2_clock`, duas chamadas: `GET` e `ADJUST`.
    - Hora = `ktime_get_ns()` + offset; o relógio do Linux não muda.
    - Nunca volta nem repete na VM: depois de uma correção para trás, o relógio espera o kernel alcançá-lo.
    - Todo processo da VM lê o mesmo relógio.
  ],
)

== PTP: uma troca

#grid(
  columns: (1fr, 1fr),
  gutter: 18pt,
  align(center + horizon, image("assets/sequencia-ptp.png", width: 100%, height: 84%, fit: "contain")),
  align(horizon)[
    - O escravo pergunta, a RSU responde.
    - Porta reservada: nunca sobe ao `Communicator`, e nenhum `Communicator` envia nela.
    - O PTP mede com o tempo do kernel mais as correções que já fez: um relógio parado depois de uma correção mediria atraso zero.
  ],
)

== PTP: estados

#grid(
  columns: (0.9fr, 1.1fr),
  gutter: 18pt,
  align(center + horizon, image("assets/maquina-de-estados-ptp.png", width: 100%, height: 84%, fit: "contain")),
  align(horizon)[
    - *Calibrando:* troca até a média do atraso mudar menos de 2%.
    - *Medindo a deriva:* sem corrigir, até o relógio se afastar meio atraso, no máximo 5 s. Esse tempo é o período.
    - *Sincronizado:* a cada período, 3 trocas seguidas; corrige pela mais rápida, porque a troca que o hospedeiro segurou é sempre a mais lenta.
    - Ninguém fala antes: o construtor do `Communicator` espera um semáforo no barramento, que o PTP libera.
  ],
)

== Testes

#text(size: 10pt)[
#align(center)[
  #table(
    columns: (1.25fr, 1fr),
    align: left,
    stroke: 0.5pt,
    inset: 4pt,
    [*Teste*], [*Falha quando*],
    [módulo numa VM: correção de −1 s e duas leituras], [o driver deixa o relógio voltar],
    [frota: discordância típica de cada relógio com a RSU], [passa do atraso das mesmas trocas],
    [frota: primeiro quadro × instante da sincronização], [algum componente fala antes],
    [frota: leituras entre veículos que chegam antes de sair], [o módulo ignora a correção (180 de 357)],
    [frota: quadro interno no fio, carimbo repetido], [o destino próprio vira externo],
    [end-point entre dois processos], [o `attach` não espera o relógio],
    [PTP com tempo sintético], [calibração, período ou teto de 5 s mudam],
    [PTP com uma resposta segurada 5 ms], [uma troca por período: o relógio sai 1 ms],
    [endereços pelo `Communicator`], [o destino da `Message` é ignorado],
  )
]
]

#text(size: 11pt)[Cada linha foi verificada por mutação: invertida a decisão, o teste reprova.]

== Resultados

#text(size: 12pt)[
#align(center)[
  #table(
    columns: 6,
    align: (left, center, center, center, center, center),
    stroke: 0.5pt,
    inset: 5pt,
    [*x86 com KVM (ms)*], [*n*], [*Mín.*], [*Média*], [*P95*], [*Máx.*],
    [veículo ↔ RSU, ida e volta], [880], [0,266], [1,110], [1,498], [11,030],
    [entre veículos, ida], [329], [0,564], [1,476], [2,239], [3,405],
    [dentro do veículo, ida], [90], [0,013], [0,202], [0,532], [1,144],
    [atraso medido pelo PTP], [5], [0,635], [0,775], [0,992], [0,992],
  )
]
]

- Nenhuma latência negativa: os relógios concordam a menos do tempo de uma mensagem.
- Discordância típica de cada relógio com a RSU: 0,16 a 0,37 ms, contra 0,77 a 0,88 ms das mesmas trocas (execução TCG).
- Emulado (TCG, seis VMs em quatro núcleos), a média entre veículos fica entre 6 e 15 ms.

== Limites

- Os carimbos de chegada do PTP são lidos no espaço de usuário; o atraso até a thread acordar entra no offset.
- A rajada de 3 trocas cobre uma troca segurada, não uma parada do hospedeiro maior que a rajada (cerca de 100 ms).
- Entre VMs do mesmo host quase não há deriva; o período mede o ruído da VM e varia de 50 ms a 5 s.
- Sem resposta da RSU, os veículos esperam para sempre pela sincronização.
- O primeiro `make` baixa o fonte do kernel 6.15.5 e precisa de `flex`, `bison`, `bc` e libelf; se faltar, avisa e para.
