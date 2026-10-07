#set page(paper: "a4", margin: 2.5cm)
#set text(font: "New Computer Modern", size: 11pt, lang: "pt", region: "BR")
#set par(justify: true, leading: 1em, first-line-indent: (amount: 1.5cm, all: true))
#set heading(numbering: "1.")
#show heading: set text(weight: "bold", font: "New Computer Modern")
#show heading: set block(above: 2.5em, below: 1.5em)
#show heading.where(level: 1): it => {
  v(2em, weak: true)
  it
  v(1em, weak: true)
}
#show link: set text(fill: blue.darken(50%))

// Diagrama ocupando a largura da página, com legenda.
#let dgm(path, caption, w: 100%) = figure(image(path, width: w), caption: caption)

#include "capa.typ"

#outline(title: [Sumário])
#pagebreak()

#counter(page).update(1)
#set page(numbering: "1")

= Introdução

Este documento descreve a terceira etapa do projeto da disciplina Sistemas Operacionais II (INE5424): a sincronização temporal. Até a etapa 2, cada veículo, uma VM QEMU, tinha componentes que conversavam por memória compartilhada e um processo que levava as mensagens deles à rede. Nesta etapa toda mensagem passa a sair carimbada com o instante em que foi enviada, e os relógios dos veículos passam a concordar entre si.

Três peças novas fazem isso. Um módulo de kernel guarda o relógio de cada VM. Uma versão simplificada do Precision Time Protocol (PTP) ajusta esse relógio pelo de uma unidade de beira de estrada, a RSU. E a própria pilha de comunicação carimba cada mensagem no envio, sem que a aplicação toque em relógio nenhum.

A etapa também corrigiu o que a avaliação da etapa 2 apontou: a pilha agora é uma só para todo agente, e o destino de cada mensagem, que decide se ela fica no veículo ou vai à rede, viaja dentro da própria mensagem e é decidido pelo `Protocol`.

= Requisitos

#align(center)[
  #table(
    columns: (1fr, 1.3fr),
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Requisito*], [*Como é cumprido*],
    [Mensagens etiquetadas com um timestamp na origem], [`Protocol::send` lê o relógio e grava o carimbo no cabeçalho; o `Communicator` o entrega em `Message::timestamp()`],
    [Precisão que permita identificar sem ambiguidade cada mensagem pela origem e pelo timestamp], [o relógio nunca devolve o mesmo valor duas vezes nem volta; o PTP mantém cada relógio a menos de uma mensagem do relógio da RSU, e o `make` reprova se não mantiver],
    [Componentes de um veículo compartilham a percepção do tempo], [todo processo da VM lê o mesmo relógio, que mora no kernel],
    [Sincronização entre veículos por um PTP simplificado], [quatro carimbos, offset e atraso pela fórmula do IEEE 1588; a cada período, três trocas seguidas, e a correção é a da mais rápida],
    [Base de tempo arbitrária, podendo ser uma RSU], [uma RSU numa VM própria é o mestre],
    [Módulo de kernel que encapsula o relógio ajustado pelo PTP], [`kernel/so2_clock.c`, dispositivo `/dev/so2_clock` com duas chamadas: ler e ajustar],
    [`M = {origin, timestamp, payload}` e `PTP = {address / origin, timestamp, ptp frame}`], [origem pelo MAC de origem e pela porta do cabeçalho, carimbo no cabeçalho, payload depois dele; o quadro do PTP viaja com o mesmo cabeçalho],
  )
]

= Cenário

Cinco VMs são cinco veículos e uma sexta é a RSU, todas na mesma rede virtual. Em cada veículo, cinco processos são os componentes (sensor, powertrain, ECU, atuador e fusor) e um sexto é o próprio veículo, o agente que fala por ele na rede, aqui chamado de RCU. Só o RCU tem _raw socket_; os componentes só têm a memória compartilhada do veículo.

#dgm("assets/p3-visao-geral.png", [O cenário da etapa 3])

Cada componente publica uma leitura por segundo para todos os veículos. A ECU responde a cada leitura do sensor do próprio veículo, endereçando a resposta a ele. O veículo anuncia a si mesmo para os outros. A RSU não tem componentes: ela só abre um _end-point_ e mantém o relógio de referência.

= Uma pilha, e o destino dentro da mensagem

Todo processo monta a mesma pilha: `Communicator` sobre `Protocol` sobre uma `NIC<Shared_Engine>`, a memória compartilhada do veículo. Componente, RCU e RSU usam o mesmo tipo de `Channel`.

O destino de uma mensagem vai na `Message`. Sem destino, ela vai para todos. O `Communicator::send` passa esse destino ao `Protocol`, e é lá que se decide o meio:

#align(center)[
  #table(
    columns: 3,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Endereço*], [*Alcança*], [*No fio?*],
    [{MAC próprio, porta}], [um componente deste veículo], [não],
    [{MAC próprio, PORT_ANY}], [todos deste veículo], [não],
    [{MAC de outro, porta}], [um componente de outro veículo], [sim],
    [{MAC de outro, PORT_ANY}], [todos de outro veículo], [sim],
    [{broadcast, porta}], [aquele papel em todos os veículos], [sim],
    [{broadcast, PORT_ANY}], [todos], [sim],
  )
]

A aplicação usa dois desses casos: o interno, quando a ECU responde ao sensor do próprio veículo, e o externo para todos, quando cada componente publica a sua leitura. Um componente de outro veículo não é endereçado pela aplicação, porque entre veículos tudo vai para todos; as formas com o MAC de outro veículo continuam no `Protocol` e têm teste.

A decisão está em dois pontos do `Protocol`. Em `send`, um destino com o MAC próprio sai no barramento com o MAC próprio como destino de enlace; qualquer outro sai com _broadcast_. Em `update`, no processo do RCU, um quadro que chega do barramento com destino de enlace diferente do MAC próprio é levado ao fio, e todo quadro que chega do fio volta ao barramento, intacto, com a sua origem e o seu carimbo. No fio o destino de enlace é sempre _broadcast_.

#dgm("assets/sequencia-envio-p3.png", [Envio: do componente ao fio])

== Quem tem o socket

Duas portas são reservadas: `PORT_RCU`, o agente que fala por um veículo, e `PORT_RSU`, a RSU. Quando um _end-point_ é aberto numa delas, o `Protocol` daquele processo cria uma segunda NIC, `NIC<Engine>` sobre o _raw socket_, e o PTP. É o mesmo `Protocol`, observando as duas NICs: as duas têm o mesmo tipo de `Observer`, e o `update` sabe qual delas o chamou pelo ponteiro. Só esse processo precisa ver os dois meios, porque é ele que passa quadros de um para o outro.

A aplicação continua dizendo qual processo fala pelo veículo, ao abrir o _end-point_ no endereço reservado, mas não monta nada: não nomeia NIC nem Engine. Na etapa 2 havia uma classe `Gateway`, montada pela aplicação fora da pilha, que construía a segunda NIC à mão; ela não existe mais.

A NIC externa só é apagada quando a pilha inteira vai embora, no destrutor do `Protocol`. Um _buffer_ do _pool_ dela pode estar na fila de um _end-point_ que já saiu, e só é seguro liberá-lo depois.

= O relógio: um módulo de kernel

`kernel/so2_clock.c` registra um _misc device_, `/dev/so2_clock`, com duas chamadas por `ioctl`:

- `SO2_CLOCK_GET` devolve o tempo do kernel, `ktime_get_ns()`, somado a um offset que o módulo guarda;
- `SO2_CLOCK_ADJUST` soma uma correção ao offset.

O relógio do Linux nunca é alterado. Mudar o tempo do kernel faria outros serviços da máquina verem o tempo voltar; somar um offset por cima só muda o que o nosso dispositivo responde.

A resposta nunca volta nem repete, para a VM inteira: é o tempo corrigido ou a última resposta mais 1 ns, o que for maior. Depois de uma correção para trás, o relógio fica parado até o tempo do kernel alcançá-lo. Assim nenhuma mensagem carimbada depois de outra tem tempo menor ou igual, e o tempo decorrido desde um carimbo local nunca sai negativo. O offset e a última resposta são protegidos por um `mutex` do kernel, que também vale no kernel PREEMPT_RT das VMs.

#dgm("assets/modulo-relogio.png", [O módulo de kernel], w: 85%)

Todo processo da VM abre o mesmo dispositivo, então todos leem o mesmo relógio, e a correção feita pelo PTP no processo do RCU vale para os componentes no instante seguinte. Na biblioteca, a classe `Clock` faz as duas chamadas; a primeira leitura carrega o módulo, de `/student/so2_clock.ko`, se nenhum processo o carregou ainda. A aplicação não sabe que o módulo existe.

O tempo do kernel foi escolhido no lugar do contador de _ticks_ porque o _tick_ do kernel das VMs é de 1 ms, maior que a metade do tempo que uma mensagem leva entre veículos; com ele não daria para medir o que a sincronização precisa garantir.

= PTP simplificado

== A troca

O escravo pergunta e o mestre responde. Quatro carimbos dão o offset e o atraso:

$ "offset" = ((t_2 - t_1) + (t_3 - t_4)) / 2 quad quad "atraso" = ((t_4 - t_1) - (t_3 - t_2)) / 2 $

O offset é quanto o relógio do mestre está à frente do relógio do escravo, e é somado ao escravo. Os quadros do PTP vão numa porta reservada, `PORT_PTP`, e o `Protocol` os entrega ao PTP antes de qualquer outra decisão: nunca chegam a um `Communicator`, e nenhum `Communicator` consegue enviar nessa porta.

#dgm("assets/sequencia-ptp.png", [Uma troca do PTP entre o RCU de um veículo e a RSU])

O PTP não mede com o relógio do dispositivo. Logo depois de uma correção para trás o dispositivo segura o relógio parado, e uma troca cronometrada num relógio parado mede atraso zero. O PTP mede com o tempo do kernel mais as correções que ele mesmo já aplicou, que é o tempo corrigido sem essa trava. A RSU nunca corrige o próprio relógio, então para ela é o tempo do kernel.

O PTP é um _template_ sobre o `Protocol` que o cria, sem funções virtuais: só existe uma implementação dele, e não há o que escolher em tempo de execução.

== A máquina de estados

O escravo passa por três estados, uma vez, enquanto a biblioteca sobe:

#dgm("assets/maquina-de-estados-ptp.png", [A máquina de estados do PTP escravo], w: 60%)

+ *Calibrando.* Uma troca a cada 50 ms, corrigindo o relógio a cada uma e acumulando a média do atraso. Para quando uma amostra a mais muda a média menos de 2%.
+ *Medindo a deriva.* Continua trocando, mas sem corrigir, e observa o offset crescer. Quando ele chega à metade do atraso médio, ou quando passam 5 s, o tempo decorrido vira o período. Metade do atraso é o máximo que dois relógios podem discordar e ainda pôr na mesma ordem dois quadros enviados um logo depois do outro; corrigir nesse ponto mantém a discordância abaixo do tempo de uma mensagem.
+ *Sincronizado.* A cada período, três trocas seguidas, a 50 ms uma da outra, e o relógio é corrigido pela de menor atraso.

O computador que hospeda as VMs às vezes segura uma das direções de uma troca por alguns milissegundos. O offset dessa troca sai errado em até metade do que foi segurado, e corrigir por ela deixava o relógio do veículo milissegundos longe do da RSU até o período seguinte: uma mensagem carimbada nesse intervalo chegava com idade negativa. A troca segurada é a mais lenta das três, então nunca é a usada. Não se calcula média nem se compara com um limite: um limite tirado do atraso da calibração descartaria quase todas as trocas, porque com os veículos conversando as trocas normais já levam de duas a três vezes o atraso da rede quieta.

Entre VMs do mesmo computador a deriva real é praticamente nula. O que afasta os relógios é o próprio ambiente virtual: tradução de instruções, preempção da VM e disputa pelos núcleos. Por isso o período medido varia de 50 ms a pouco mais de 1 s conforme a carga, e chega aos 5 s quando a máquina está quieta.

== Ninguém fala antes de sincronizar

Um _end-point_ só é entregue à aplicação depois que o relógio do veículo foi sincronizado. O `Protocol::attach` espera num semáforo que mora no barramento compartilhado, e o PTP o libera ao entrar no estado sincronizado; cada processo que passa devolve a liberação, então uma só serve para todos. O construtor do `Communicator` fica bloqueado até lá, e nenhum componente envia nada com o relógio ainda não ajustado.

#dgm("assets/sequencia-subida-p3.png", [A subida de um veículo])

O _end-point_ só é registrado como observador depois dessa espera. Registrado antes, ele receberia quadros que a aplicação ainda não pode ler, porque ainda está no construtor; no RCU, esses quadros prenderiam os _buffers_ de recepção do fio até nenhuma resposta do PTP entrar mais, e o veículo nunca sincronizaria. Esse impasse apareceu nos testes da frota e é a razão da ordem.

Na RSU não há o que calibrar: o relógio dela é a referência, e o PTP mestre libera o portão ao ser criado.

= Carimbo, hora atual e latência

O carimbo é posto pelo `Protocol::send`, o mais tarde possível, logo antes de o quadro descer. A aplicação não carimba nada. Do outro lado, o `Communicator` entrega o carimbo na `Message`, e oferece `now()`, a hora atual no mesmo relógio. A latência de uma mensagem é `now() − message.timestamp()`, e a API é a mesma para uma mensagem de um irmão e para uma de outro veículo.

Quadros levados do barramento ao fio, ou do fio ao barramento, mantêm o carimbo original: o RCU não reescreve nada.

= Estrutura

#dgm("assets/diagrama-de-classes-pilha.png", [As classes da pilha na etapa 3])

As classes de observação, a NIC, o barramento e a `Engine` do _raw socket_ seguem as da etapa 2. Mudaram:

- `Message`: ganhou o destino.
- `Communicator`: lê o destino da mensagem e ganhou `now()`.
- `Protocol`: cria a NIC externa e o PTP a partir do endereço do _end-point_, carimba os quadros e espera a sincronização antes de registrar um _end-point_.
- `NIC` e `Shared_Engine`: dão acesso ao relógio e ao semáforo de sincronização do barramento.

Cada caixa do barramento agora guarda 1024 quadros, 12 MB ao todo.

= Execução

O módulo é compilado a partir do fonte em toda máquina que roda o `make`; nenhum `.ko` vai no repositório. Ele precisa do fonte do kernel das VMs, Linux 6.15.5, configurado com o `kernel.config` do _starter_. Na primeira vez, o próprio `make` baixa esse fonte do kernel.org para `build/linux-6.15.5`, confere o SHA-256 publicado e roda `modules_prepare`; leva de um a dois minutos e ocupa 1,7 GB. Das outras vezes o passo é pulado, e o `make clean` mantém o fonte. Preparar o fonte exige `flex`, `bison`, `bc` e os cabeçalhos da libelf; se faltar algum, o `make` para e diz o que instalar:

```
missing: flex
  Debian/Ubuntu: apt-get install curl xz-utils make gcc flex bison bc libelf-dev
```

Nada disso precisa de privilégio: o fonte fica dentro de `build/`, e o módulo é carregado pela biblioteca dentro da VM. Um fonte já preparado em outro lugar é usado com `make KDIR=<diretório>`.

O `modules_prepare` prepara o que um módulo precisa sem compilar o kernel. Por isso a compilação do módulo imprime oito avisos `modpost: ... undefined!`: a lista de símbolos exportados do kernel só existe depois do kernel compilado. O kernel do _starter_ não tem versionamento nem assinatura de módulos, então ele resolve esses símbolos ao carregar o módulo, e o teste do relógio o carrega dentro de uma VM.

O `make` roda, em ordem: os testes unitários; o teste do módulo dentro de uma VM; a frota de cinco veículos e a RSU; e o analisador das capturas. Para na primeira falha. Os alvos `make module`, `make image`, `make fleet` e `make latency` rodam partes.

= Testes

== Na frota

`tests/run-fleet.sh` sobe os cinco veículos e a RSU, espera os veículos desligarem sozinhos e confere os _logs_, como na etapa 2: os 25 componentes subiram, cada um ouviu os outros 24 sem buraco na sequência, a origem entregue é a de quem enviou, e cada veículo ouviu os outros quatro pelo seu _end-point_. Depois o analisador lê as capturas de cada VM e as linhas que os _guests_ imprimem, e reprova se:

- um quadro endereçado ao próprio veículo aparecer no fio;
- dois quadros de uma mesma origem tiverem o mesmo carimbo;
- o primeiro quadro de aplicação de um veículo tiver carimbo anterior ao instante em que o relógio dele foi sincronizado;
- a discordância típica do relógio de algum veículo com o da RSU passar do tempo que uma mensagem leva;
- mais de uma em cada vinte leituras entre veículos chegar antes do instante em que foi carimbada.

A penúltima é a medida da precisão. Cada correção que o PTP faz depois de sincronizado é quanto o relógio do veículo tinha se afastado do da RSU desde a correção anterior. A mediana dessas correções tem de ficar abaixo da mediana do atraso que essas mesmas trocas mediram. O atraso de comparação é o das trocas de ressincronização, feitas com os veículos conversando, e não o da calibração, medido antes de qualquer agente falar: com tráfego, as duas direções de uma troca esperam tempos diferentes, e só isso desloca o offset medido em até o atraso da troca, mesmo com os relógios em perfeito acordo. Comparado ao atraso da rede quieta, esse ruído reprovava execuções num computador rápido, com atraso de meio milissegundo. É a mediana porque uma correção isolada errada não representa os relógios discordando.

As correções, porém, são medidas no tempo do próprio PTP, e não no relógio do dispositivo, que é o que carimba os quadros: um dispositivo que ignorasse as correções deixaria as correções do PTP igualmente pequenas. Por isso a última verificação olha os carimbos. Uma leitura carimbada por um relógio e cronometrada por outro só chega "antes de sair" quando o relógio de quem recebe está atrás do de quem enviou por mais do que a viagem levou. Com os relógios separados por segundos, quase metade chega assim; sincronizados, só a leitura enviada logo depois de uma rajada que o hospedeiro segurou.

== O módulo, dentro de uma VM

`tests/run-clock.sh` sobe uma VM cujo programa é `tests/clock-test.cpp`, porque o módulo só existe dentro do kernel de um _guest_. Ele confere que, depois de uma correção de −1 s, duas leituras seguidas, a segunda por outro descritor, saem maiores que a anterior; que uma correção para frente aparece inteira na leitura seguinte; e que uma correção feita por um processo, com o seu próprio descritor, é vista por outro.

== Unitários

São 45. Os da etapa 2 continuam, e os testes de endereço agora passam pelo `Communicator` e pelo destino na `Message`, sem chamar o `Protocol` direto. Os novos desta etapa:

#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 6pt,
    [*Teste*], [*O que prova*],
    [`an_end_point_waits_for_the_clock`], [entre dois processos, o `Communicator` só volta do construtor depois que o barramento é liberado],
    [`ptp_calibrates_until_the_delay_settles`], [com atrasos que variam no começo e depois se acalmam, a calibração só para depois que se acalmam, e o offset aplicado é o do mestre],
    [`ptp_takes_its_period_from_the_drift`], [com o mestre 100 ppm adiantado e atraso de 200 µs, o período é o segundo que a deriva leva até 100 µs],
    [`ptp_resynchronises_at_least_every_five_seconds`], [sem deriva nenhuma, o período para em 5 s],
    [`ptp_never_corrects_by_an_exchange_the_host_held`], [com a resposta de uma troca segurada 5 ms depois da sincronização, o relógio nunca se afasta 1 ms do do mestre],
    [`the_master_answers_and_never_waits`], [a RSU libera os seus agentes na hora e responde com os três carimbos certos],
    [`a_ptp_frame_never_reaches_an_end_point`], [um quadro na porta do PTP não chega nem a um _end-point_ aberto nessa porta, e nenhum _end-point_ envia nela],
    [`a_received_message_carries_its_timestamp`], [a mensagem chega com um carimbo entre o envio e a chegada],
  )
]

Os testes do PTP usam um tempo sintético: o atraso, o offset e a deriva de cada troca são conhecidos exatamente, e nenhuma troca espera a rede. O teste de exaustão do barramento agora usa todos os membros: sete processos, cada um enviando quatro vezes o que cabe na caixa de um leitor que só começa a ler depois de todos já terem sido recusados.

== Mutações

Cada decisão foi invertida de propósito, e o teste que a defende reprovou:

#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Mutação*], [*O que falha*],
    [módulo sem a trava contra voltar], [o teste do módulo dentro da VM],
    [módulo ignorando o `ADJUST`], [o analisador: 180 de 357 leituras entre veículos chegam antes de sair (sem essa verificação, o `make` passava)],
    [`attach` sem esperar a sincronização], [`an_end_point_waits_for_the_clock`],
    [`Communicator` ignorando o destino da mensagem], [sete verificações dos testes de endereço],
    [destino próprio tratado como externo], [o quadro local sai do veículo, em quatro verificações],
    [quadro do PTP subindo ao `Communicator`], [`a_ptp_frame_never_reaches_an_end_point`],
    [calibração parando na segunda amostra], [a média aprendida é a do ruído do começo],
    [período sem olhar a deriva], [o período não bate com o tempo da deriva],
    [período sem o teto de 5 s], [o escravo nunca sincroniza contra um mestre sem deriva],
    [uma troca por período em vez de três], [`ptp_never_corrects_by_an_exchange_the_host_held`],
    [PTP que nunca corrige], [dois testes unitários do PTP; a frota e o analisador, com 374 a 1614 ms de discordância],
    [caixa cheia esperando vaga], [o `alarm()` derruba o teste de exaustão],
  )
]

= Latência

Duas execuções do `make`, com o código desta entrega. A primeira num computador x86 com KVM, que é onde os números fazem sentido. A segunda numa VM Linux aarch64, com os _guests_ x86 emulados instrução por instrução (TCG): seis VMs disputando quatro núcleos.

#align(center)[
  #table(
    columns: 7,
    align: center,
    stroke: 0.5pt,
    inset: 6pt,
    [*x86, KVM*], [*Amostras*], [*Mín.*], [*Média*], [*P95*], [*Máx.*], [*Desvio*],
    [ida e volta veículo ↔ RSU], [880], [0,266 ms], [1,110 ms], [1,498 ms], [11,030 ms], [0,528 ms],
    [ida entre veículos], [329], [0,564 ms], [1,476 ms], [2,239 ms], [3,405 ms], [0,450 ms],
    [ida dentro do veículo], [90], [0,013 ms], [0,202 ms], [0,532 ms], [1,144 ms], [0,204 ms],
    [atraso medido pelo PTP], [5], [0,635 ms], [0,775 ms], [0,992 ms], [0,992 ms], [0,144 ms],
  )
]

#align(center)[
  #table(
    columns: 7,
    align: center,
    stroke: 0.5pt,
    inset: 6pt,
    [*aarch64, TCG*], [*Amostras*], [*Mín.*], [*Média*], [*P95*], [*Máx.*], [*Desvio*],
    [ida e volta veículo ↔ RSU], [909], [0,179 ms], [1,771 ms], [4,934 ms], [40,777 ms], [2,356 ms],
    [ida entre veículos], [360], [−0,986 ms], [13,331 ms], [32,330 ms], [53,391 ms], [10,067 ms],
    [ida dentro do veículo], [90], [0,162 ms], [3,659 ms], [14,811 ms], [30,310 ms], [5,303 ms],
    [atraso medido pelo PTP], [5], [1,340 ms], [1,612 ms], [2,206 ms], [2,206 ms], [0,367 ms],
  )
]

- *Ida e volta veículo ↔ RSU:* o pedido do PTP de um veículo e a resposta da RSU, os dois na captura daquele veículo. Não depende de relógio nenhum.
- *Ida entre veículos:* a idade, ao chegar, das leituras dos sensores dos outros veículos (`now() − timestamp`). Depende da sincronização: um valor negativo aparece quando, naquele instante, o relógio de quem recebeu estava atrás do de quem enviou por mais do que a viagem levou. São no máximo 360 amostras, as leituras 2 a 19 de quatro outros veículos para cada um dos cinco sensores; faltam as últimas leituras de um veículo que sincronizou mais tarde, enviadas quando o sensor que as receberia já tinha parado de ouvir.
- *Ida dentro do veículo:* a idade da resposta da própria ECU, pela memória compartilhada, no mesmo relógio.
- *Atraso medido pelo PTP:* a média de cada veículo ao terminar a calibração.

No TCG, a média entre veículos varia de 6 a 15 ms de uma execução para outra, com o mesmo código: o que pesa é a emulação e a disputa pelos núcleos.

A precisão, na execução TCG: a discordância típica de cada veículo com a RSU ficou entre 0,16 e 0,37 ms, contra 0,77 a 0,88 ms que as mesmas trocas levaram. A maior correção isolada foi de 2,3 ms.

#figure(image("assets/rtt.pdf", width: 100%), caption: [Ida e volta de cada troca do PTP na execução TCG, medida na captura do veículo que perguntou])

= Limites conhecidos

- Os carimbos de chegada do PTP, $t_2$ e $t_4$, são lidos no espaço de usuário, depois de o kernel entregar o quadro e de a _thread_ de recepção acordar. Esse atraso não é simétrico e entra no offset. Numa placa com carimbo em hardware isso não aconteceria; numa VM não há como evitar.
- A rajada de três trocas protege de uma troca segurada, não de uma parada do computador hospedeiro mais longa que a rajada inteira, cerca de 100 ms. Numa execução em que o hospedeiro parou as VMs por 380 ms, as três trocas foram seguradas, a correção saiu errada e uma leitura chegou com idade de −8,9 ms. O erro dura até a ressincronização seguinte.
- Se dois processos do mesmo veículo abrirem `PORT_RCU`, os dois levam quadros entre o barramento e o fio, e os quadros passam a circular. O desenho supõe um RCU por veículo.
- Se a RSU não responder, os veículos esperam para sempre pela sincronização, e nenhum componente fala.
- Na primeira execução, o `make` precisa de rede para baixar o fonte do kernel, e de `flex`, `bison`, `bc` e libelf para prepará-lo.

= Referências

- IEEE 1588-2019. _IEEE Standard for a Precision Clock Synchronization Protocol for Networked Measurement and Control Systems._
- Documentação do kernel Linux 6.15: _Building External Modules_ (`docs.kernel.org/kbuild/modules.html`) e _Miscellaneous Devices_ (`docs.kernel.org/driver-api/misc_devices.html`).
- Mills, D. L. _Internet Time Synchronization: The Network Time Protocol._ IEEE Transactions on Communications, 1991.
