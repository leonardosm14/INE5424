# Etapa 3: sincronização temporal, decisões de projeto

Cada decisão com a alternativa descartada e o teste que a prova.

## Uma pilha só, e o destino dentro da mensagem

Todo processo monta a mesma pilha: `Communicator` sobre `Protocol` sobre uma
`NIC<Shared_Engine>`. O destino viaja na `Message` (sem destino, vai para todos), e o
`Communicator::send` o entrega ao `Protocol`, que decide o meio pelo endereço lógico:

| Endereço | Alcança |
|---|---|
| `{próprio MAC, porta}` / `{próprio MAC, PORT_ANY}` | um / todos os componentes deste veículo, nunca o fio |
| `{outro MAC, porta}` / `{outro MAC, PORT_ANY}` | um / todos os componentes de outro veículo |
| `{BROADCAST, porta}` / `{BROADCAST, PORT_ANY}` | aquele papel em todo veículo / todo mundo |

O `if` está em `Protocol::send` (destino de enlace = próprio MAC fica no barramento) e em
`Protocol::update` (no processo do RCU, o que vem do barramento e não é deste veículo sai
pelo fio; o que vem do fio volta ao barramento). Todo o código de socket está na `Engine`
e todo o de memória compartilhada na `Shared_Engine`/`Local_Bus`.

A aplicação usa dois casos: **interno** (a ECU responde ao sensor do próprio veículo,
endereçando a ele) e **externo para todos** (cada componente publica sua leitura para
todo mundo). Um componente de outro veículo não é endereçável, porque entre veículos tudo
vai para todos; as formas `{outro MAC, ...}` existem no `Protocol` e têm teste unitário,
mas a aplicação não as usa.

- **Descartada:** manter o `send` sempre em broadcast e decidir na aplicação. Deixava o
  caso "fica dentro do veículo" inalcançável pela API.
- **Testes:** `an_address_reaches_exactly_what_it_names` e
  `a_vehicle_talks_inside_and_out_through_its_gateway`, os dois pela API pública; na frota,
  o analisador falha se um quadro endereçado ao próprio veículo aparecer no fio.

## Quem tem o socket: a porta do RCU

Dois endereços de porta são reservados: `PORT_RCU`, o agente que fala pelo veículo, e
`PORT_RSU`, a unidade de beira de estrada. Um `Communicator` aberto num deles faz o
`Protocol` daquele processo subir a segunda NIC, `NIC<Engine>` sobre o raw socket, e o
PTP. O mesmo `Protocol` observa as duas NICs: as duas têm o mesmo tipo de `Observer`, e o
`update` sabe qual chamou pelo ponteiro. Só esse processo precisa ver os dois meios, porque
é ele que passa quadros de um para o outro.

Quem é o RCU continua sendo dito pela aplicação, que é quem sabe qual processo fala pelo
veículo: ela abre o end-point no endereço reservado. O que ela não faz mais é montar
nada: não nomeia NIC nem Engine, e a pilha sobe o socket e o PTP a partir do endereço.

- **Descartada:** uma classe `Gateway` montada pela aplicação, fora da pilha, com a
  segunda NIC e o PTP construídos à mão e o mestre escolhido pelo número do veículo.

## O relógio: módulo de kernel com duas chamadas

`kernel/so2_clock.c` é um *misc device*, `/dev/so2_clock`, com dois `ioctl`: `GET` devolve
`ktime_get_ns()` mais um offset, sem nunca voltar; `ADJUST` soma uma correção ao offset. O relógio do Linux
nunca é alterado. Todo processo da VM abre o mesmo dispositivo, então todos leem o mesmo
tempo. A biblioteca carrega o módulo na primeira leitura, se ninguém carregou ainda.

- **Descartadas:** mexer no relógio do Linux (o tempo voltaria para trás para os outros
  serviços); usar `jiffies` (resolução de 1 ms, maior que meia latência de uma mensagem);
  timer de alta precisão (desnecessário numa VM).
- **Teste:** `tests/run-clock.sh` sobe uma VM e confere, pelo driver de verdade, as duas
  correções e que um processo vê a correção feita por outro.

## O relógio nunca volta nem repete

O driver devolve o tempo corrigido ou a última resposta mais 1 ns, o que for maior, para a
VM inteira. Uma correção para trás segura o relógio até o tempo do kernel alcançar, então
nenhuma mensagem carimbada depois de outra tem tempo menor ou igual, e o tempo transcorrido
desde um carimbo local nunca sai negativo. O `Protocol::send` só lê o driver.

O PTP não mede com esse relógio: logo depois de uma correção para trás ele fica parado, e
uma troca cronometrada num relógio parado mede atraso zero. O PTP mede com o tempo do
kernel mais as correções que ele mesmo aplicou, que é o tempo corrigido sem a trava.

- **Descartada:** devolver o tempo corrigido sem trava e garantir a ordem por processo na
  biblioteca. Uma mensagem carimbada antes de uma correção para trás chegava, dentro do
  mesmo veículo, "antes" de ter saído.
- **Testes:** `tests/run-clock.sh`, dentro de uma VM: depois de uma correção de −1 s, duas
  leituras seguidas, a segunda por outro descritor, saem maiores que a anterior; na frota, o
  analisador falha se dois quadros de uma mesma origem tiverem o mesmo carimbo.

## PTP simplificado, mestre na RSU

Quatro carimbos, `offset = ((t2 − t1) + (t3 − t4)) / 2` e
`atraso = ((t4 − t1) − (t3 − t2)) / 2`. O escravo pergunta, a RSU responde. Os quadros vão
numa porta reservada e nunca sobem ao `Communicator`.

O escravo é uma máquina de estados, executada uma vez na inicialização da biblioteca:

1. **Calibrando:** troca e corrige até a média do atraso parar de mudar (uma amostra a
   mais move a média menos de 2%).
2. **Medindo a deriva:** troca sem corrigir até o relógio se afastar do mestre metade do
   atraso médio, ou 5 s. Esse tempo é o período.
3. **Sincronizado:** uma troca por período, corrigindo. Só agora os agentes do veículo
   podem falar.

- **Descartadas:** um veículo como mestre (exige troca de mestre quando ele sai da região);
  filtros estatísticos e campos do NTP; ignorar as trocas com atraso acima do dobro do
  calibrado. Medido em três frotas, esse descarte reduz a maior correção (de até 56 ms para
  até 3,5 ms) mas não muda nem a discordância típica (0,2 a 0,3 ms) nem o período: entre VMs
  do mesmo host a deriva é praticamente nula, e o que afasta os relógios é o ruído da própria
  VM (tradução, preempção, contenção). O período medido é o tempo até esse ruído passar de
  meia latência, de 50 ms a pouco mais de 1 s conforme a carga.
- **Testes:** `ptp_calibrates_until_the_delay_settles`, `ptp_takes_its_period_from_the_drift`,
  `ptp_resynchronises_at_least_every_five_seconds`, `the_master_answers_and_never_waits`,
  `a_ptp_frame_never_reaches_an_end_point`.
- **Precisão, na frota:** cada correção depois de sincronizado é quanto o relógio do veículo
  tinha se afastado do da RSU. O analisador falha se a mediana dessas correções passar do
  tempo que uma mensagem leva (o atraso que o PTP mediu): é o que garante que dois quadros
  enviados um logo depois do outro não sejam postos fora de ordem. Mediana, porque em VM uma
  troca segurada pelo emulador vira uma correção errada isolada. Com o ajuste do driver
  desligado, o `make` reprova.

## Ninguém fala antes de sincronizar

O `Protocol::attach` só registra o end-point depois que o PTP do veículo abre um semáforo
que mora no barramento compartilhado. O construtor do `Communicator` fica bloqueado até lá,
então nenhum componente envia nada com o relógio ainda não ajustado.

- **Teste:** `an_end_point_waits_for_the_clock`, entre dois processos reais; na frota, o
  analisador falha se o primeiro quadro de aplicação de um veículo tiver carimbo anterior
  ao instante em que o relógio dele foi sincronizado.

## A latência sai do carimbo

O `Communicator` tem um getter, `now()`, com a hora do mesmo relógio. A latência de uma
mensagem é `now() − Message::timestamp()`, igual para mensagem interna e externa. A
aplicação não carimba nada. O `make` imprime: a ida e volta de cada veículo até a RSU,
medida nas capturas pelas trocas do PTP, sem depender de relógio sincronizado; a ida
entre veículos (a idade das leituras dos sensores dos outros carros) e dentro do veículo
(a idade da resposta da própria ECU), medidas pelos carimbos; e o atraso que cada PTP
mediu ao calibrar.

## Memória compartilhada maior

Cada caixa do barramento guarda 1024 quadros (12 MB no total). O teste de exaustão usa
todos os membros do barramento, cada um enviando quatro vezes o que cabe.
