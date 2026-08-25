# INE5424 — Comunicação em Sistemas Autônomos Críticos

**Relatório de projeto — Grupo M6.** Documento **incremental**: cresce a cada etapa e é a base da
apresentação final. Esta versão cobre a **etapa P1 — Preparação do Cenário de Comunicação entre
Sistemas Autônomos**.

Ele existe porque não dá para falar tudo na apresentação: leva o conteúdo dos slides mais o que for
omitido lá, em especial a **lista completa de desvios da API do professor** (§10), que é onde cada
decisão nossa fica registrada com o motivo.

---

## 1. O que a etapa pede, e o que está aqui

A proposta, §1, pede uma versão minimalista da API que sustente o cenário de comunicação entre
sistemas autônomos: **raw sockets** carregando **frames Ethernet** (sem IP) através da classe
`Engine`; **ao menos 5 veículos** como VMs QEMU numa **rede virtual privada**; **componentes como
processos POSIX**; mensagem `M = {.*}`, um array de bytes; endereço de enlace **sempre**
`FF:FF:FF:FF:FF:FF`. A aula de 12/08 acrescenta: **mínimo 5 componentes por veículo**, socket +
signal + semáforo, e reportar **mínimo, máximo e desvio padrão** da latência.

O que existe no repositório:

| Pedido | Onde |
|---|---|
| 5 veículos, cada um uma VM QEMU | `tests/run-fleet.sh:13` (`SO2_VM_COUNT`, padrão 5), e o laço que os sobe em `:53-64` |
| Veículo como macro-objeto | `class Vehicle`, `app/vehicle.h:18` |
| API unificada para todo agente | o veículo abre o **mesmo `Endpoint`** que os componentes (`app/vehicle.cpp`, `Vehicle::announce`), e a frota assere que cada um alcançou os outros quatro |
| 5 componentes por veículo, cada um um processo POSIX | `app/vehicle.cpp:39-40` (tabela de montagem) e `:65` (`fork`) |
| Rede virtual privada | barramento multicast do QEMU, `run-fleet.sh:95`, `SO2_MCAST` |
| Raw socket Ethernet confinado na `Engine` | toda chamada de `AF_PACKET`, `sendto` e `recvfrom` do projeto está em `lib/source/engine.cpp`; fora dele o nome só aparece num comentário de `engine.h` |
| `M = {.*}` | `class Message`, `lib/include/message.h` — array opaco de bytes |
| Destino sempre broadcast | `communicator.h:42` mira `Channel::Address::BROADCAST`; asserido em `tests/analyze-capture.cpp:318-320` |
| Latência automática ao fim do `make` | `Makefile:30-33` |

---

## 2. O cenário

```
                    barramento multicast do QEMU (o "cabo")
   ┌──────────┬──────────┬──────────┬──────────┬──────────┐
   │          │          │          │          │          │
 VM 1       VM 2       VM 3       VM 4       VM 5          ← 5 veículos
 02:..:01   02:..:02   02:..:03   02:..:04   02:..:05      ← 1 MAC por veículo
   │
   ├── processo: sensor      (porta 1)
   ├── processo: powertrain  (porta 2)
   ├── processo: ecu         (porta 3)
   ├── processo: actuator    (porta 4)
   └── processo: fusor       (porta 5)                     ← 5 componentes
```

**O ponto onde todo mundo erra, e que vale a pena escrever:** o socket **UDP multicast** existe
**só no host**, e é a simulação do cabo Ethernet. Dentro do guest não há IP, não há UDP, não há
TCP/IP configurado. A biblioteca fala direto na camada de enlace. O IP e a porta que aparecem numa
captura são o envelope do QEMU, nunca endereço do nosso protocolo.

Cada componente **publica** uma leitura por segundo, 20 vezes, e ao mesmo tempo **atende** o que
chega. A leitura é um valor aleatório com faixa condizente com o papel (temperatura, rotação, carga,
ângulo de esterço, distância) — a aula pediu explicitamente para **modelar** todas as entidades
mesmo sem implementar o comportamento real: *"usar valores randômicos, saber onde cada componente
se encaixa"*.

---

## 3. A pilha

```
     aplicação (Component)            só enxerga Communicator, Message, Address, Port
          │
     Communicator<Channel>            end-point; observa o protocolo pela sua porta
          │
     Protocol<NIC>                    endereço lógico = {MAC, Porta}; observa a NIC pelo ethertype
          │
     NIC<Engine>                      endereços Ethernet, pool de buffers, demultiplexação
          │
     Engine                           raw socket AF_PACKET + notificação assíncrona (SIGIO)
          │
     kernel do guest
```

Cada camada existe por um motivo, e a divisão é a do esboço do professor:

- **`Engine`** isola a syscall. A P2 traz uma segunda `Engine`, de memória compartilhada, e
  **nada acima dela muda** — é o que a proposta §2 exige (*"toda a diferenciação deve ser confinada
  à classe `Engine`"*). Por isso `NIC` é `template <typename Engine>` e herda `private Engine`.
  É também a **única** parte da biblioteca amarrada ao sistema operacional: `AF_PACKET` e
  `<linux/if_packet.h>` só existem em `lib/source/engine.cpp` e `lib/include/engine.h`. Acima dela
  não há nada específico de SO nem de arquitetura — `grep` por `asm`, `__x86`, `__amd64` ou
  `#ifdef ARCH` em `lib/` devolve **zero**, e todo campo de fio passa por `htons`/`ntohs`/`htonl`.
  É a resposta para *"a biblioteca tem que funcionar em qualquer arquitetura"*.
- **`NIC`** apresenta a Engine como uma interface Ethernet: aloca do pool, escreve o cabeçalho de
  enlace, envia, e **demultiplexa** o que chega pelo **ethertype**, notificando quem se registrou
  para aquele número.
- **`Protocol`** troca MAC por endereço lógico e demultiplexa por **porta**, notificando o end-point
  registrado. É aqui que as extensões futuras entram — a aula: *"etapas futuras do projeto (ex.:
  segurança) serão extensões dessa classe protocolo"*.
- **`Communicator`** é o end-point que a aplicação vê. Bloqueia num semáforo até chegar mensagem
  para ele, sem rendez-vous com quem envia.

**A fronteira da aplicação.** Nenhum arquivo em `app/` nomeia `NIC`, `Protocol`, `Engine`, `Buffer`,
`Observer`, `Observed`, `Statistics`, `Channel` ou `Ethernet`. Prova, e é um comando:

```sh
grep -nE '\b(NIC|Protocol|Engine|Buffer|Observer|Observed|Statistics|Network_Interface|Channel|Ethernet)\b' \
     app/*.cpp app/*.h | grep -v CLOCK_MONOTONIC
```

devolve **vazio**. A aplicação usa `Endpoint`, `Message`, `Address`, `Port`, `channel()` e
`local()`, todos vindos de um único header, `lib/include/stack.h`.

`app/` inclui `stack.h`, que por sua vez inclui `nic.h` e `protocol.h` — esse arrasto é inerente ao
desenho **dele**: `Communicator<Channel>` é template sobre o canal, e instanciar um template exige o
tipo completo. O que o recado de veterano pede é sobre **uso**, e o uso está confinado.

---

## 4. O caminho de uma mensagem, ponta a ponta

### 4.1 Saída — uma thread só, chamadas encadeadas

É o que a anotação de 17/08 pede: *"uma thread apenas que faz calls encadeados"*.

| Passo | Onde | O que acontece |
|---|---|---|
| 1 | `app/component.cpp:166` | o componente monta um `Payload` e chama `Endpoint::send` |
| 2 | `communicator.h:41-44` | endereça `Channel::Address::BROADCAST` — MAC de broadcast + `PORT_ANY` |
| 3 | `protocol.h:147` | `NIC::alloc` reserva **um** buffer do pool e escreve o cabeçalho Ethernet |
| 4 | `protocol.h:151-152` | o cabeçalho do protocolo (`from`, `to`, `size`) é escrito **sobre o payload do frame**, e os dados logo depois |
| 5 | `protocol.h:155` → `nic.h:97` | `NIC::send(Buffer*)` entrega o frame inteiro à Engine e contabiliza |
| 6 | `engine.cpp:117-128` | `sendto` sobre o `AF_PACKET`; o frame vai ao fio como está |
| 7 | `protocol.h:156` | o buffer volta ao pool |

**Nenhuma cópia de payload por camada.** O mesmo `Buffer` que a NIC alocou é o que carrega a
mensagem — é o que a aula pediu (*"o buffer deve ser o mesmo que vai conter nossas mensagens"*) e o
que sustenta o `Buffer *` atravessando `alloc`/`send`/`update`/`receive`/`free` no esboço.

### 4.2 Entrada — assíncrona, sem rendez-vous

| Passo | Onde | O que acontece |
|---|---|---|
| 1 | kernel do guest | o quadro chega; o ethertype é o nosso, então o kernel o entrega ao nosso socket |
| 2 | kernel do guest | o socket está em `O_ASYNC` com dono definido (`engine.cpp:80-81`), então o kernel **levanta `SIGIO`** |
| 3 | `engine.cpp:160-169` | o handler faz **uma coisa só**: `sem_post`. Salva e restaura `errno`, e lê um `std::atomic<Engine*>` |
| 4 | `nic.h:182-190` | a thread de recepção da NIC acorda do `wait_event()` e drena **todos** os quadros pendentes |
| 5 | `engine.cpp:130-150` | quadro do próprio MAC é descartado **aqui**, no ponto mais barato possível |
| 6 | `nic.h:215` | `Observed::notify(ethertype, buf)` — o par **condicional**, síncrono |
| 7 | `protocol.h:190-208` | `Protocol::update` lê a porta de destino e notifica o end-point |
| 8 | `observer.h:190-193` | `Concurrent_Observer::update` enfileira o buffer e dá **V** no semáforo |
| 9 | `communicator.h:58` | a thread da aplicação, bloqueada em `updated()`, acorda com o buffer na mão |

É exatamente a cadeia que a aula descreve: *"a minha aplicação observa uma thread, essa thread
observa um semáforo, […] o notify chama update, o update coloca o dado numa fila, e dá V no
semáforo"*

---

## 5. Por que sinal, por que semáforo, e por que ainda existe uma thread

**Por que sinal e não uma thread bloqueada em `recvfrom`.** A proposta exige que os eventos de
recepção *"devem ser imediatamente propagados às camadas superiores da pilha de protocolos"*, e a aula é explícita: *"a
propagação deve ser imediata, e a solução de threads não é imediata (embora seja rápida) → programar
o kernel para dizer 'quando chegar pacotes do meu tipo, suba um sinal'"*. `O_ASYNC` + `SIGIO` é
exatamente isso: quem acorda o processo é a interrupção, não um `poll`.

**Por que o handler só dá `sem_post`.** `signal-safety(7)` lista as funções que podem rodar dentro
de um handler. `sem_post` está lá; **`pthread_mutex_lock` não está**. Notificar o observador toma
`std::mutex` (`observer.h:71` no par condicional, `:136` no concorrente) e alocar buffer toma outro (`nic.h:169`) — logo a notificação
**não pode** rodar no handler. Daí a thread de recepção: o handler acorda, ela trabalha.

> Cuidado com a versão fácil desse argumento, que é **falsa**: `recvfrom` **está** na lista de
> `signal-safety(7)`. Não é ele o problema; é a notificação.

A Aula Prática §6 sanciona a thread por escrito: *"receive asynchronously **or in a dedicated
receive thread**"* — aqui são as duas coisas, o sinal e a thread.

**E a segunda thread do componente?** A saída é uma cadeia só, como a aula pede. A thread extra em
`app/component.cpp:56-58` é da **aplicação**, não da biblioteca: um componente precisa publicar
periodicamente **e** atender ao mesmo tempo, e `receive()` bloqueia. São duas coisas diferentes.

**Encerramento sem `sleep` e sem matar processo.** A Aula Prática §6 pergunta literalmente *"How
will a blocked receiver terminate cleanly during automated tests?"*. `Communicator::stop()`
(`communicator.h:51-54`) primeiro **desanexa** do protocolo — nada mais é entregue — e só então
libera o leitor com um V a mais. O que já estava enfileirado ainda é drenado, e nenhum buffer fica
preso num end-point que parou de ler. **Não há um único `sleep` no projeto**; o único bloqueio
temporal é o `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, …)` do período de publicação, que é
deadline absoluto e não sincroniza nada.

---

## 6. Endereçamento

**`Protocol::Address = {Physical_Address, Port}`** — `protocol.h:42-77`.

- **A metade física é o MAC da Ethernet**, como a aula exige (*"o endereço físico visto pelo
  protocolo tem que ser o da ethernet"*). Vem de `SIOCGIFHWADDR` sobre a interface nomeada em
  `Traits<Engine>::INTERFACE` (`engine.cpp:54`, `traits.h:41`).
- **A porta é o papel do componente** — `Role` 1..5, `app/component.h:26-32`, **igual em todos os
  veículos**. Qualquer veículo forma o endereço de qualquer componente de qualquer outro sem
  consultar ninguém.

**Por que não PID.** A aula vetou: *"a ideia de fazer endereço lógico com PID do processo não é uma
boa pois o PID é um número local"* — uma VM não tem como saber o PID de um processo de outra VM. A
proposta §2 levanta a mesma objeção por escrito.

**Um critério só.** O feedback real dele a um grupo inclui *"endereçamento lógico complexo, com
múltiplos critérios potencialmente conflitantes"*. Aqui há uma regra e apenas uma: **porta = papel**.

**A ressalva que a própria proposta levanta:** *"uma mesma máquina, com mais de uma placa de rede,
terá mais de um desses endereços"*. Nossa resposta: a interface é **uma só e está nomeada em
`Traits<Engine>::INTERFACE`**, que é o mecanismo de configuração do próprio esboço dele; e o
endereço que o `Protocol` usa não é o MAC sozinho, é MAC + porta.

**`PORT_ANY` (0xFFFF) é broadcast lógico.** `Communicator::send` sempre endereça
`Channel::Address::BROADCAST` = `{FF:FF:FF:FF:FF:FF, PORT_ANY}`, porque a proposta manda que toda
comunicação física seja broadcast e a aula manda que *"qualquer decisão de endereço tem que estar
autocontida na mensagem"*. Quem deve agir sobre a mensagem é decidido **em cima** — o `Payload`
carrega `vehicle`, `origin` e `port` (`app/component.h:37-44`) —, nunca pela rede.

---

## 7. Posse do buffer — quem libera, e quando

É a pergunta que a Aula Prática §6 manda o grupo responder, literalmente: *"Who owns a received
buffer, and when is it released?"*.

**A regra: quem aceita o buffer libera, e o último a liberar devolve o slot ao pool.** Um buffer que
ninguém aceita volta direto (`protocol.h:205-207`). **A política é a dele, a linha não é inteira
dele:** o esboço escreve `if(!_observed.notify(buf)) _nic->free(buf);`, e a nossa acrescenta o ramo
`notify_all` para o broadcast lógico (§10.2). O `if` e o que ele decide continuam sendo os dele.

**O que faz isso ser invariante e não premissa.** Todo quadro sai endereçado à porta lógica de
broadcast, então a entrega é um `notify_all`: um mesmo `Buffer *` pode ir para mais de um end-point.
Se a posse fosse um `bool`, o primeiro a ler devolveria o slot ao pool com o segundo ainda
apontando para ele. O estado do slot é por isso uma **contagem de quem o segura**
(`lib/include/buffer.h`):

- o pool toma **uma** referência ao entregar o slot (`take()`);
- `Concurrent_Observed::deliver` conta os observadores que casam **antes de acordar qualquer um** e
  soma `n - 1` (`hold()`). A referência do pool é **passada ao primeiro** leitor, e é por isso que o
  `if` dele continua valendo palavra por palavra: ninguém aceitou ⇒ a contagem ainda é 1 e o `free`
  dele a zera;
- cada leitor libera exatamente uma vez, dentro de `Protocol::receive`, e **o último devolve o slot**
  (`nic.h:108-121`).

Contar **antes** de notificar não é detalhe: um leitor acordado cedo pode ler, liberar e devolver o
slot enquanto o laço ainda não avisou os outros.

**Provado, não afirmado.** O teste unitário `the_last_reader_of_a_buffer_is_the_one_that_frees_it`
faz a conta na mão — dois leitores, um slot, a primeira liberação não devolve e a segunda devolve —
e o teste geral (§9) roda 128 idas-e-voltas entre dois hosts com **dois end-points do mesmo lado**,
que é o fan-out real. Desligando a contagem (`hold` vira no-op), **13 verificações falham**,
incluindo a troca inteira entre os dois hosts. É o feedback dele a um grupo de 2025 — *"o writer só
libera o buffer quando todos os leitores leram"* — cumprido no código.

O `Buffer` é classe **nossa**: o esboço dele só escreve `Buffer<Ethernet::Frame> _buffer[BUFFER_SIZE]`
e nunca a define. A contagem mora ali, sem tocar em linha dele.

---

## 8. Medição de latência

### 8.1 O que é medido

Um **par requisição/resposta com número de sequência compartilhado**, que é o desenho que a Aula
Prática §8 pede:

- o **sensor** de cada veículo publica uma leitura (`kind = KIND_DATA`, `seq`);
- os **ECUs dos outros quatro veículos** respondem com `kind = KIND_REPLY` carregando o **mesmo
  `seq`** e o veículo de origem (`app/component.cpp:169-181`);
- a análise pareia os dois e reporta a **ida-e-volta**.

O rótulo está na saída do `make`, porque a §8 é explícita — *"decide and state whether the reported
value is request/response time or an inferred one-way estimate; do not label one as the other"*.

**Contagem determinística e explicável:** 5 sensores × 18 sequências pós-aquecimento × 4 ECUs
remotos = **360 amostras**. As duas primeiras sequências de cada sensor são **aquecimento
descartado** (`tests/analyze-capture.cpp:41`).

**Console em silêncio no intervalo medido.** Nenhuma camada da biblioteca imprime — `grep` por
`printf`/`cout`/`fprintf` em `lib/` devolve zero. Na aplicação, `READY` sai em t≈0, `DONE` em t≈20 s
e `RESULT` depois do `join`; o intervalo medido vai da sequência 2 à 19. É o que a aula pede
(*"coletar em memória e no final da execução jogar pra tela"*) e o que a §8 exige.

### 8.2 De onde sai o tempo, e por que não do guest

O tempo sai da **captura**, não do relógio do guest. Não é preferência de ferramenta: **antes da P3
não existe relógio comum entre as VMs**, e comparar dois timestamps de guests diferentes não mede
nada. A §8 diz isso com todas as letras.

A captura é feita **no host, fora de todas as VMs**, como a §8 exige, com o
**`-object filter-dump` do próprio QEMU** (`run-fleet.sh:97`), um pcap por veículo.

> **Esta é uma decisão do grupo e precisa estar escrita.** A §8 sugere `dumpcap`/TShark
> nominalmente. Escolhemos `filter-dump` porque ele cumpre a mesma exigência (roda no host, fora dos
> guests), está documentado no material de QEMU que o próprio Moodle publica (seção *Network
> Monitoring*), e **dispensa `dumpcap`, `tshark`, `setcap cap_net_raw` e root** na máquina do
> avaliador. Um `make` sem preparo nenhum vale mais do que a ferramenta nominal.

**O preço, e como ele é pago.** As cinco capturas **não compartilham relógio**: o `filter-dump`
carimba o `QEMU_CLOCK_VIRTUAL` daquela VM somado a um `start_ts` obtido **uma vez** com `mktime()`,
em **segundos inteiros** (`net/dump.c`, QEMU 6.2.0). Cada captura tem época própria. Por isso a
ida-e-volta de um veículo é medida **inteiramente dentro da captura dele** — a pergunta saindo e as
respostas chegando —, onde o relógio é um só e qualquer deslocamento de época cancela.

### 8.3 O número, com o ambiente ao lado

**O número sai da execução, não deste documento.** A tabela abaixo é o registro de sete execuções
feitas durante o desenvolvimento, e existe para dar a **dispersão**, não um valor de referência:
o `make` recalcula tudo do zero a cada vez, e é a saída dele que vale.

**Sete execuções do `make` completo, feitas durante o desenvolvimento:**

| Execução | amostras | mín | **média** | máx | desvio | `gaps` |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 360 | 1,504 | 7,981 | 31,192 | 4,637 | 0 |
| 2 | 360 | 2,008 | 6,843 | 19,820 | 3,612 | 0 |
| 3 | 360 | 1,608 | 8,641 | 144,008 | 8,926 | 0 |
| 4 | 360 | 1,672 | 6,795 | 24,490 | 3,637 | 0 |
| 5 | 360 | 2,019 | 7,889 | 22,388 | 3,948 | 0 |
| 6 | 360 | 1,781 | 13,448 | 88,453 | 12,724 | 0 |
| 7 | 357 | 2,777 | 10,932 | 33,796 | 6,210 | 0 |

Valores em milissegundos, ida-e-volta, aquecimento descartado. **A coluna p95 saiu desta tabela de
propósito:** estas execuções são anteriores à correção do percentil para posto mais próximo, e um
número que o código de hoje não reproduz não deve estar aqui. A tabela existe para dar dispersão, e a
média com o desvio já a dão. A coluna `gaps` é a asserção de
recepção completa: **zero nos 25 componentes, nas sete execuções**. As execuções 6 e 7 rodaram com a
máquina ocupada por outro trabalho pesado, e é por isso que estão ali: mesmo código, mesmo comando,
1,8 e 1,4 vezes a média das outras cinco. A execução 7 perdeu três pares na cauda — os últimos `KIND_REPLY` não chegaram
antes de o veículo desligar —, daí 357 em vez de 360.

**Ambiente — obrigatório ao lado do número:**

| | |
|---|---|
| Host | MacBook Apple Silicon (arm64), macOS 26.4 |
| Máquina de desenvolvimento | Lima `ine5424`, Ubuntu 22.04 **aarch64**, 4 vCPU / 3,9 GiB, **sem `/dev/kvm`** |
| Guests | x86_64 sob **emulação TCG completa** — x86 emulado sobre ARM |
| QEMU | 6.2.0 |
| Compilação do guest | `x86_64-linux-gnu-g++ 11.4` (cross), `-O2 -static` |

**O acelerador sai ao lado do número, e o motivo é este.** O QEMU **emula por padrão** — o manual
dele é textual: *"By default, tcg is used"*. Um lançador que não pede nada roda x86 sobre x86 pelo
interpretador mesmo numa máquina x86 nativa, e o número medido passa a ser o do emulador. O
`run-fleet.sh` pede `kvm` quando a máquina tem o dispositivo **e** o QEMU foi compilado com ele, cai
para `tcg` quando não, e **imprime qual dos dois usou** na linha da frota. Um número de latência sem
essa palavra ao lado não quer dizer nada. O modelo de CPU acompanha: o padrão do QEMU é `qemu64`, que
anuncia virtualização aninhada (`svm`) — sob emulação isso não custa nada, sob KVM o host não tem o
que entregar e cada VM avisa no stderr. Como o guest não roda VM nenhuma dentro dele, com KVM vale o
processador que está de fato embaixo (`host`).

**A conclusão honesta, e ela é curta: este número não se transfere.** A dispersão vem do ambiente,
não da biblioteca — as sete execuções acima vão de **6,8 a 13,4 ms**, e as duas piores são
exatamente as que rodaram com a máquina ocupada.

**A demonstração mais direta disso:** uma execução do **mesmo commit**, num clone limpo, com a
máquina sob carga pesada, mediu **média de 72,435 ms e máximo de 2098,483 ms** —
**oito vezes** a média das outras sete, com o mesmo código e o mesmo comando. O `make` passou igual, com
`gaps=0` nos 25 componentes: **a corretude não depende da carga, o número depende inteiramente
dela**. Sob emulação TCG a carga da máquina domina o
resultado, e **nenhuma afirmação sobre o alvo pode ser derivada daqui**. O número que vale para a avaliação é o de
uma execução em **Linux x86_64 nativo**, com o ambiente anotado ao lado — é o que falta fazer antes
de submeter, e está registrado como pendência em §11.3.


**O alvo de *"médias de menos de 10 milissegundos"* vem da anotação de aula, não da proposta.** A
proposta exige apenas *"latência média observada durante os testes, a qual deve ser computada
automaticamente ao final da sequência executada pelo `make`"*, e não menciona 10 ms, desvio padrão
nem mínimo/máximo. A atribuição importa.

---

## 9. Como isto roda, e como falha

```sh
make            # compila, roda os testes unitários, sobe a frota, mede e falha se algo falhar
```

Requisitos na máquina do avaliador: `g++`, `make`, `qemu-system-x86`, `cpio`, `file`. **Nada além
disso** — sem rede, sem root, sem permissão de captura, sem pacote de distribuição. O `make`
**não compila nada que não seja código nosso**: o kernel e o initramfs vão versionados e prontos em
`vm/x86_64-starter/`, cópia literal do que o estagiário publicou no Moodle, que se verifica sozinha:

```sh
cd vm/x86_64-starter && sha256sum -c SHA256SUMS      # 13 arquivos, todos OK
```

O `pack-vm-image.sh` **nunca reempacota** a imagem dele: escreve um segundo arquivo cpio contendo só
`/student/app` e concatena os dois, que é como o kernel espera que um initramfs seja estendido —
entradas posteriores substituem as anteriores. Os scripts do próprio starter
(`install-app.sh`, `repack-initramfs.sh`, `run-vm.sh`) ficam versionados **como ele os entregou** e
o nosso build **não os chama** — estão ali para o `SHA256SUMS` fechar e para quem quiser reproduzir
o caminho manual da Aula Prática.

**O `make` falha de verdade, e cada caminho foi injetado e medido** — a §10 exige que ele falhe
quando a compilação falha, uma VM estoura o tempo, algum receptor perde um quadro, a captura está
vazia ou a estatística não pode ser calculada:

| Falha injetada | Como | Resultado |
|---|---|---|
| teste unitário falhando | binário trocado por um que devolve 1 | `make exit=2` |
| VM estourando o tempo | `SO2_TIMEOUT=6` | `fleet: vm4 did not power off cleanly: status 137, limit 6s` → `make exit=2` |
| captura faltando | `rm -rf logs && make latency` | `analyze-capture: cannot open logs/vm*.pcap` → `exit=2` |
| arquivo que não é pcap | `analyze-capture README.md` | `has an unknown capture format` → `exit=1` |
| chamada sem argumento | `analyze-capture` | `usage:` → `exit=1` |
| quadro não-broadcast no fio | pcap sintético | `1 frames were not sent to ff:ff:ff:ff:ff:ff` → `exit=1` |
| quadro IPv4/ARP no fio | pcap sintético | `1 frames carried IPv4 or ARP` → `exit=1` |
| quadro curto demais | pcap sintético | `1 frames were shorter than a full message` → `exit=1` |
| nenhum par a medir | pcap sintético só com perguntas | `no question could be paired with its answer` → `exit=1` |
| componente que ouviu 19 dos 20 remotos | log adulterado | `vm3 fusor: heard 19 of the 20 remote components` → `exit=1` |
| veículo que não reportou | log removido | `only 20 of 25 components reported` → `exit=1` |
| componente que mal ouviu um par | log adulterado | `took only 3 readings from some component, of 20` → `exit=1` |
| componente com leitura perdida no meio da sequência | log adulterado | `vm2 actuator: 3 readings missing between ones that did arrive` → `exit=1` |
| veículo cujo componente terminou com erro | log adulterado | 4 de 5 veículos reportam término limpo → `exit=1` |
| kernel que não é o 6.15.5 PREEMPT_RT | log adulterado | 4 de 5 veículos casam → `exit=1` |
| veículo que alcançou 3 dos 4 outros | log adulterado | `vm5: the vehicle itself heard 3 of the 4 other vehicles` → `exit=1` |
| veículo que não reportou como agente | log adulterado | `only 4 of 5 vehicles reported as an agent of their own` → `exit=1` |

Nenhum "imprime aviso e segue".

**Dois tipos de teste, com direitos diferentes sobre a biblioteca:**

- `tests/run-fleet.sh` é o **teste de aceitação**: roda a aplicação, e a aplicação só nomeia o
  end-point. São **seis blocos de verificação e dez asserções**: os cinco veículos bootaram o kernel
  6.15.5 PREEMPT_RT, desligaram sozinhos e reportaram todos os componentes terminando limpos; os 25
  componentes subiram; **cada um deles ouviu os 20 componentes remotos**; **nenhum tem buraco na
  sequência** do que ouviu de cada par; nenhum ficou abaixo do piso de volume; os 25 reportaram; e
  **cada um dos 5 veículos alcançou os outros 4 pelo seu próprio end-point**, que é o requisito da
  API unificada verificado e não apenas afirmado. Isso é bem mais forte do que o item 12 do
  checklist §9 pede, e é a resposta ao aviso da §8 de que *"one outgoing multicast datagram visible
  on the host is not proof that every guest application processed it"*.
- `tests/unit-tests.cpp` e `tests/analyze-capture.cpp` testam **a biblioteca**, e por isso **nomeiam
  as camadas** — testar uma camada sem instanciá-la não é testá-la. **Nenhuma camada da biblioteca
  tem duplo:** o teste unitário monta a **pilha real** — `Engine` → `NIC` → `Protocol` →
  `Communicator` — e substitui **só o fio**, por um barramento que entrega a cada host o que os
  outros mandaram, que é o que o socket multicast do QEMU faz. O maior deles põe **dois hosts** no
  ar, com **dois end-points de um dos lados**, e roda 128 idas-e-voltas: cada quadro tem de chegar
  aos dois, cada pergunta tem de ser respondida, e nenhum slot pode ficar retido — quatro pools
  inteiros passam pelo caminho, então um buffer segurado por rodada mataria a corrida muito antes do
  fim. Ao lado dele, testes que só o desenho alcança: o slot devolvido pelo **último** leitor e não
  pelo primeiro; quadros que ninguém pode ler voltando ao pool; o pool **esgotando** e sendo acordado
  pelo buffer que volta, que é o único caminho sem nada a que recorrer, porque a chegada é por borda;
  um socket que **falha** e é contado sem parar a thread; e o quadro montado, lido de volta do
  barramento e comparado campo a campo com o que a captura decodifica. Além disso o teste instancia a
  **`NIC` real** sobre dois transportes menores. Um deles não entrega nada, e serve para o caminho
  de saída: é assim que `NIC::send(Address,…)` — declarado por ele e não usado pelo caminho de dados
  — chega a ser compilado, já que membro de template que ninguém chama nunca é instanciado, e é
  assim que os contadores de transmissão são conferidos. O outro entrega **dois** quadros e depois
  reporta socket vazio — um deles com um EtherType que ninguém registrou —, e com ele o caminho de
  recepção roda de verdade sem socket nenhum: a thread que o `start()` cria, o `drain()` que ela
  faz, a demultiplexação por EtherType **com o quadro que ela tem de recusar**, os três contadores
  de recepção, e o `join` que o destrutor espera. A espera do teste é **limitada**, para um caminho
  de recepção quebrado reprovar o `make` em vez de travá-lo. Entre os dois, **os seis contadores de
  `Statistics` são lidos e conferidos**. O analisador lê o
  formato de fio pelas **mesmas declarações que o escrevem** (`#include "app/component.h"`), para
  não existir uma segunda cópia do layout que possa divergir.

---

## 10. Desvios do esboço da API — a lista completa

**A régua.** A proposta abre a seção da API dizendo que os agentes *"se comunicarão através do mesmo
conjunto de primitivas básicas, **respeitando a mesma API**, cuja especificação inicial segue
abaixo"*. Separando o que é obrigatório: **a forma da API é obrigatória** — nomes, assinaturas,
herança, quem observa quem; **o corpo das implementações não é**, e é por isso que ele chama de
*"especificação inicial"* e que o esboço não compila.

Mantivemos o máximo possível do código dele. O que segue são os três grupos, e **cada linha tem
motivo**.

### 10.1 Forçado — o original não compila ou não funciona

Cada linha aqui foi testada: a forma dele foi compilada, e a mensagem de erro é a justificativa.

| Desvio | Motivo |
|---|---|
| `class Protocol : private NIC::Observer`, sem o `typename` que ele escreve | `typename` em base-specifier é **erro duro** em g++ e clang: *"keyword 'typename' not allowed in this context"* |
| A base da `NIC` é `Conditionally_Data_Observed`, não `Conditional_Data_Observed` | esse nome **não existe** — ele declara `Conditional_Data_Observer` e `Conditionally_Data_Observed`. É erro de digitação do documento |
| `Protocol::Observer` é `Concurrent_Observer`, não `Conditional_Data_Observer` | o `Communicator` **dele** herda `Concurrent_Observer` e chama `Observer::updated()`, que só o par concorrente tem. **Este é o desvio mais importante da pilha:** é ele que decide onde a pilha vira assíncrona, e ele é forçado pelo próprio código dele |
| `Communicator::receive` passa `Message::MAX_SIZE`, não `message->size()` | a linha dele **quebra**: numa mensagem recém-construída `size()` é 0, e o teste falha com `FAIL the payload arrives intact` |
| `Protocol::receive` recebe `Address *from`, não `Address from` | o `Communicator` dele passa `&from`, e o comentário dele faz `&from.paddr` |
| `Port` é `unsigned short`, não `XXX` | `XXX` é marcador de posição |
| `enum Null { NULL_ADDRESS = 0 }` | um enum sem escopo e sem tipo fixo não pode ser declarado vazio |
| `Ordered_List::insert(T*, C)` recebe a condição | o `attach` dele descarta o `c` e o `notify` dele compara `obs->rank()`, que não é declarado em lugar nenhum. O `typedef Ordered_List<Concurrent_Observer<D,C>, C>` dele indica que a condição pertence à lista, que é o que fazemos |
| `Communicator::receive` tem `return` no caminho de falha | a versão dele cai fora da função sem retornar |
| `typename` em `NIC::Protocol_Number prot` no `update` | nome dependente exige `typename` |
| `Address::operator==` ganha `const`, e é a única diferença para a linha dele | sem ele o operador **não é viável** para um operando constante, a resolução cai na conversão para `bool` — que é `const` — e dois endereços diferentes comparam **iguais**, compilando limpo sob `-Wall -Wextra -pedantic`. Medido: `const Address a(…,7), b(…,9); a == b` devolve **true**; com o `const`, false. A assinatura por valor e o corpo são os dele |
| `Address::operator bool()` compara em vez de `return (_paddr \|\| _port)` | a linha dele **não compila**: `Physical_Address` é `Ethernet::Address`, que não converte para `bool`. Medido: *"no match for 'operator\|\|' (operand types are 'const Ethernet::Address' and 'const short unsigned int')"* |
| `NIC` declara `typedef ::Buffer<Ethernet::Frame> Buffer;` | é o `typedef typename NIC::Buffer Buffer` do `Protocol` **dele** que exige esse nome dentro da `NIC`, e o esboço da `NIC` não o declara |
| `Concurrent_Observer` ganha um `update` de **três** argumentos, virtual, e é por ele que a notificação entra | o esboço escreve os dois: o de **dois** argumentos em `Concurrent_Observer` e o de **três** em `Communicator`. Sem algo que os ligue, o de `Communicator` — que ele destacou em azul — não teria como ser chamado por nada, porque o `notify` dele chama `update(c, d)` e o de dois não é virtual. O virtual de três é o que os junta, na mesma forma que o par condicional já usa, e o padrão de `Communicator` é exatamente o corpo que ele escreveu (`Observer::update(c, buf)`). O `override` na assinatura é o que faz o compilador provar que o caminho é esse: tirando o `virtual`, o build **para de compilar** |

### 10.2 Acréscimo — ele não declara, e nada dele foi substituído

| Acréscimo | Motivo |
|---|---|
| `Protocol::Address::BROADCAST` | o `Communicator` **dele** usa `Channel::Address::BROADCAST` e ele **nunca a declara**. Acrescentá-la não é sequer desvio: é o que falta para a linha dele compilar |
| `PORT_ANY` e `Concurrent_Observed::notify_all` | sem uma porta que signifique "todas", uma mensagem em broadcast sai no fio sem destinatário do lado de cima |
| `Concurrent_Observer::stop()` e `Communicator::stop()` | encerrar um leitor bloqueado sem `sleep` e sem matar processo, que é a pergunta da Aula Prática §6 |
| `lib/include/stack.h`, a fachada | alguém tem de montar a pilha, e não pode ser a aplicação. Aproveita que `NIC` e `Protocol` têm **construtor protegido**, que é para isso que ele os fez |
| `Vehicle` e `Component` | o esboço não os declara; os requisitos globais exigem os dois como macro-objetos |
| Thread de recepção própria da `NIC` | a notificação toma `std::mutex` e `pthread_mutex_lock` **não** é async-signal-safe, então ela não pode rodar no handler. Sancionada por escrito pela Aula Prática §6 |
| `Address::paddr()` / `port()` | o esboço não dá acessores e o comentário dele acessa `to.paddr` direto. Testamos trocar por `friend class Protocol<NIC>`: a biblioteca compila, mas o teste unitário deixa de compilar porque lê `Address::BROADCAST.port()`. Como não substituem nada dele, ficam |
| `Protocol::Header` com `from`/`to`/`size` | ele só escreve `class Header;`. O tamanho é carregado porque **hardware Ethernet real** enche o quadro até 60 bytes, e o padding é indistinguível de payload (revisão de Ethernet dele, p. 43: *"Padding: minimum payload of 46 bytes"*). Neste barramento emulado não há padding, mas a biblioteca não pode depender disso |
| `Buffer::busy()`, `take()`, `hold()` e `release()` | ele escreve `Buffer _buffer[BUFFER_SIZE]` e não diz como se aloca nem quem libera; guardar o estado no próprio slot evita um array paralelo, e ele é uma **contagem de quem segura o slot** porque o broadcast lógico entrega o mesmo buffer a mais de um end-point (§7) |
| `class Ethernet` inteira | ele escreve só `class Ethernet; // all necessary definitions and formats` |
| `class Message` inteira | mesma situação: o esboço escreve só `class Message;`. Em P1 ela é `M = {.*}`, um array opaco de bytes, e a biblioteca nunca olha dentro |
| `class Statistics` inteira | mesma situação de novo: ele escreve `const Statistics & statistics();` e `Statistics _statistics;` e nunca define a classe. São seis contadores atômicos, porque o envio e a thread de recepção escrevem neles |
| `class Engine` inteira | ele a usa como parâmetro de template e base privada da `NIC`, e nunca a declara. É a camada que a proposta §1 manda existir (*"através da classe `Engine` referenciada na especificação da API"*) e a única parte da biblioteca amarrada ao sistema operacional |
| O corpo de `Conditional_Data_Observer` e `Conditionally_Data_Observed` | ele **só as declara** (`template <typename T, typename Condition = void> class ...;`), sem uma linha de corpo. O `update` puro, o destrutor protegido e o mutex são nossos |
| `Concurrent_Observed::deliver` | auxiliar privado que fatora o laço comum a `notify` e `notify_all`, para os dois caminhos não divergirem. O `notify` dele continua com a assinatura e o significado do esboço |
| `std::mutex` nos observados e capacidade fixa nas listas | concorrência real, e zero alocação no caminho de dados |
| `Traits<Engine>`, `Traits<Message>` | o esboço só usa `Traits<NIC>` e `Traits<Protocol>`; interface e tamanho máximo de mensagem seguem o mesmo mecanismo dele em vez de virarem constantes soltas |

### 10.3 Decisões do grupo

| Decisão | Motivo |
|---|---|
| **`Protocol::_nic` é `static`, e o esboço o escreve como membro de instância** (`NIC * _nic;`) — **é a única linha dele que trocamos de propósito e mantivemos com outro sentido**; as demais alterações em texto dele estão nas duas linhas seguintes desta tabela | é o preço de manter **quatro assinaturas `static` que ele destacou em azul** (`send`, `receive`, `attach`, `detach`) mais a linha do destrutor dele (`Channel::detach(this, _address)`). O esboço aponta para esse lado: `static Observed _observed;` **já é estático** duas linhas abaixo, o comentário dele em cima é `// Channel protocols are usually singletons`, e os comentários internos do `send` dele chamam `NIC::alloc(...)` qualificados pela classe. **Consequência, e ela é conhecida:** dois `Protocol` **do mesmo tipo** no mesmo processo colidiriam. Na P1 há um só, garantido pela fachada. Na P2 as duas `Engine` geram `NIC<Socket_Engine>` e `NIC<Shm_Engine>`, logo `Protocol<...>` de **tipos distintos**, cada um com o seu estático — não há conflito |
| **O `update` do `Protocol` ganhou duas coisas dentro do corpo dele:** uma guarda de tamanho mínimo e o ramo `notify_all` | são as outras duas alterações em texto dele, e as duas são acréscimos dentro da função, não troca de assinatura. A guarda devolve ao pool um quadro curto demais para conter os dois cabeçalhos, em vez de lê-lo; o ramo `notify_all` é o que faz o broadcast lógico alcançar quem não se registrou naquela porta. O `if` e o que ele decide continuam sendo os dele |
| **A aridade de `Ordered_List` e de `List` mudou para carregar a capacidade** | o esboço escreve `Ordered_List<Concurrent_Observer<D,C>, C>` e `List<D>`; aqui são `Ordered_List<Observer, C, MAX_OBSERVERS>` e `List<D, QUEUE_SIZE>`. É o preço de não alocar memória no caminho de dados: a capacidade tem de estar no tipo. Em compensação, **as quatro declarações de template Observer/Observed dele continuam com dois parâmetros**, que era o que se perdia na outra direção |
| **Todo membro que ele declarou fica** — `NIC::send(Address,…)`, `NIC::receive(Address*,…)`, `NIC::address(Address)` e `NIC::statistics()` | é uma regra só, e ela responde *"por que você manteve um método sem uso e apagou outro?"* antes de a pergunta vir. **Nenhum dos quatro é chamado pelo caminho de dados nem pela aplicação, e é a consequência que os separa:** `send(Address,…)` e `statistics()` apenas compõem primitivas públicas e são seguros — tanto que o **teste unitário os chama**, que é como o corpo deles chega a ser compilado e como os contadores são conferidos; `receive(Address*,…)` e `address(Address)` **carregam pré-condição escrita no código** e por isso ficam **sem definição** (`nic.h:77-78`). `NIC` é template de classe, então membro não usado nunca é instanciado: dá para ter a assinatura dele com corpo nenhum, e quem chamar descobre no link. O quinto membro dessa família, o `update` de três argumentos do `Communicator`, **deixou de ser inalcançável**: ver §10.1 |
| `NIC::receive(Address*,…)` e `NIC::address(Address)` **declarados sem definição** | escrever corpo seria ir **além** do que ele escreveu, e cada corpo custaria caro: `receive` criaria um **segundo consumidor do socket**, disputando quadros com a thread de recepção; `address(Address)` escreveria, sem sincronização, num valor que a thread de recepção lê a **cada quadro** (`engine.cpp:145`) e o envio lê a cada `alloc` (`nic.h:91`) — e faria aparecer um **sexto MAC de origem** nas capturas, derrubando o nosso próprio teste de aceitação. Sem corpo, o risco não existe; quem chamar descobre no link |
| **`unmarshal` é o `receive` do caminho de dados** | o esboço é internamente inconsistente aqui: o comentário do `Protocol::receive` dele chama `NIC::receive(buf, &from.paddr, &to.paddr, data, size)` com **cinco** argumentos, que é a assinatura do `unmarshal`, não a do `receive` de quatro que ele declara. O caminho de dados usa a família orientada a buffer — `alloc` → `send(Buffer*)` → `unmarshal` → `free` —, que é o que o comentário do `Protocol::send` do **próprio esboço** prescreve e o que mantém **um** buffer da NIC até a aplicação |
| **A thread de recepção da NIC sobe num passo próprio, `NIC::start()` (`nic.h:161-165`), chamado pela fachada (`stack.cpp:22`), e não no construtor nem no `attach`** | é acréscimo à classe dele, e os dois extremos que ele fecha são reais. **No construtor não pode:** o socket já está *bound* quando o construtor da `NIC` retorna, então uma thread drenando antes de haver observador encontraria a lista vazia e jogaria fora quadros **que o kernel já tinha enfileirado**. **Dentro do `attach` também não:** quem chama `attach` é o construtor do `Protocol` — na forma que o esboço escreve —, e uma thread subindo ali estaria rodando enquanto o construtor de `Channel` ainda não terminou, podendo despachar virtualmente sobre um objeto meio-construído. Subindo pela fachada, depois da pilha inteira montada, os dois somem. `attach` volta a ser a forma herdada, que é o que o `// possibly inherited` do esboço prevê |
| **O primeiro `drain()` da thread é incondicional** (`nic.h:182-190`) | pelo mesmo motivo, do outro lado: a notificação é *edge-triggered* e o `bind()` acontece **antes** de o `O_ASYNC` ser ligado (`engine.cpp:48` contra `:79-80`). O que o kernel enfileirou nessa fresta não levanta `SIGIO` nenhum, e só sairia de lá por causa de um quadro **posterior**. Drenar uma vez antes do primeiro `wait_event()` custa uma chamada que devolve `-1` de imediato e fecha o caso |
| Uso de `std::` (`thread`, `mutex`, `atomic`, `once_flag`, `unique_ptr`, `mt19937`, `map`, `vector`) | a proposta **autoriza por escrito**: *"utilizando apenas a C Standard Library (libc) e a C++ Standard Library"*. O *"nada de biblioteca"* da aula é sobre **dependência externa e EPOS** — a pergunta no fórum era literalmente sobre usar o EPOS. As cinco estruturas que o esboço dele nomeia — `List`, `Ordered_List`, `Semaphore`, `Buffer`, `Traits` — estão **todas escritas à mão**, que é onde o motivo é fidelidade ao desenho dele |
| EtherType `0x88B5` | é o *"IEEE Std 802 – Local Experimental Ethertype"* do registro IANA, que é exatamente o que um protocolo de casa deve usar. O socket é aberto **já com esse número** (`engine.cpp:33`), então o kernel descarta o resto — inclusive o IPv6 que o próprio kernel do guest gera ao subir `eth0` — antes de acordar o processo |
| Captura por `-object filter-dump` em vez de `dumpcap` | §8.2 acima |
| `MAX_OBSERVERS = 8` e `QUEUE_SIZE = 64` são constantes **internas** das quatro classes Observer/Observed, e não parâmetros de template delas | é o que mantém as **quatro declarações dele com dois parâmetros**, que é como ele as escreve. As constantes seguem daí para as listas como argumento de template, e é essa aridade que muda — a linha acima. `stack.h:43-44` tem um `static_assert(Endpoint::QUEUE_SIZE - 1 >= Network_Interface::BUFFER_SIZE)`, com o `- 1` porque a fila é um anel e uma posição se gasta separando cheia de vazia: 63 comporta o pool de 32 |
| **`Conditionally_Data_Observed::notify` para no primeiro observador que casa** | a demultiplexação por EtherType é 1:1 por desenho — um protocolo é dono do seu número — e este par não tem contagem de holders para emprestar o buffer a um segundo leitor, como o concorrente tem: dois observadores na mesma condição liberariam o mesmo slot duas vezes. Parar no primeiro transforma liberação dupla silenciosa em política declarada, e não muda comportamento nenhum da pilha entregue, onde há um protocolo só |
| **`Ordered_List` não ordena**, apesar do nome | o nome é do esboço dele. `remove()` troca o elemento com o último, então a ordem de inserção não sobrevive. Não faz falta: a única consulta é por igualdade de condição (`rank() == c`), tanto no `notify` dele quanto no nosso. *Ordenada* aqui significa **indexada pela condição**, e é essa a resposta se ele perguntar |
| O socket é aberto **já com o EtherType**, então a demultiplexação por EtherType da `NIC` só pode ver um número | é troca deliberada: o kernel descarta o resto antes de acordar o processo, que é o mais barato possível. O par `Conditionally_Data_Observed<..., Ethernet::Protocol>` que ele desenha existe para suportar **mais de um** protocolo, e essa possibilidade fica dormente na P1. Se uma etapa futura trouxer um segundo EtherType, desfaz-se abrindo o socket com `ETH_P_ALL` e filtrando na `Engine`, ou com um socket por protocolo — o resto da pilha não muda |
| Guarda de tamanho mínimo no `Protocol::update` e `override` na assinatura | acréscimos dentro de uma função dele: um quadro curto demais para conter os dois cabeçalhos volta ao pool em vez de ser lido, e o `override` faz o compilador conferir que a assinatura ainda casa com a do observador |
| Diagramas: um de classes e um de sequência | a proposta pede *"especificações e diagramas de projeto"* sem dizer quais. **Escolher esses dois é decisão nossa**, vinda de recomendação de veteranos |

---

## 11. Limites conhecidos

Registrados porque ele pergunta, e porque esconder é pior.

1. **Dois `Protocol` do mesmo tipo no mesmo processo colidiriam** — §10.3. Não ocorre na P1 nem na
   P2, e a fachada garante um só. O teste geral contorna isso do jeito que o próprio desvio prevê:
   os dois hosts usam `Engine` de tipos diferentes, logo `Protocol` de tipos diferentes, cada um com
   os seus estáticos.
3. **A latência não é conclusível deste ambiente de desenvolvimento** — §8.3. **Pendência antes de
   submeter:** rodar `make` limpo uma vez num **Linux x86_64 nativo** (sem `CXX=`, porque lá o `g++`
   padrão já produz x86-64) e usar **esse** número, com o ambiente ao lado, no relatório e no slide.
   A linha da frota tem de dizer `accelerator kvm`: com `tcg` a medição continua sendo a do
   emulador, mesmo num host x86, e não vale para o alvo. Medido pela colega de grupo na máquina
   dela, um Linux x86_64 nativo: **11,4 ms de média com `tcg`, 1,27 ms com `kvm`**, mesmo commit. Se com KVM também passar do alvo, aí sim há
   o que otimizar — e só então.
4. **Nenhuma barreira explícita de prontidão antes de o emissor transmitir.** As cinco VMs sobem
   juntas e ninguém espera ninguém. Não há `sleep` — que é o que ele penaliza. A defasagem de boot
   e a perda de quadro produzem o mesmo sintoma num total, e por isso o teste separa as duas coisas:
   `scarcest` é o piso tolerante (a defasagem custa leituras iniciais) e **`gaps` é a metade exata**
   — e a mesma leitura vale para o intervalo entre a pilha existir e a aplicação abrir o seu
   end-point, em que um quadro para uma porta ainda não registrada volta ao pool: isso também só
   move a primeira sequência ouvida, nunca abre buraco
   — cada componente confere que, entre a primeira e a última leitura que ouviu de cada par, não
   falta nenhuma sequência no meio. Defasagem de boot move a primeira; **ela nunca abre um buraco**.
   O `make` falha se qualquer um dos 25 componentes reportar `gaps` diferente de zero.
5. **O `Vehicle` abre end-point, e a ordem em que ele faz isso é obrigatória.** Ele é um agente
   como qualquer outro e usa o **mesmo `Endpoint`**, o que é o requisito da API unificada
   demonstrado em vez de alegado. Mas a pilha só pode nascer **depois do `fork`**: montada antes,
   cada filho herdaria o socket deste processo, o dono que o kernel guarda para o `SIGIO` daquele
   socket — que continuaria sendo o PID do pai — e o `once_flag` que diz que a thread de recepção já
   subiu, de modo que **nenhum filho subiria a sua**. Está escrito no código, em `app/vehicle.cpp`,
   ao lado da chamada.
6. **Componente não recebe o irmão da mesma VM, e isso é escolha, não fatalidade.** O descarte do
   próprio eco é por **MAC de origem** (`engine.cpp:145`), e o MAC é da VM inteira, então barra junto
   os processos irmãos. Dava para deixar o irmão passar: o `Protocol::Header` já carrega a porta de
   origem, e o critério viraria *{MAC meu **e** porta minha}*, decidido acima da `Engine`. Não é o
   que fazemos, por três motivos: a proposta põe a comunicação intra-veículo na **etapa 2**, e por
   uma `Engine` de memória compartilhada, não por este caminho; o descarte no ponto mais barato é
   conselho explícito da turma, para não pagar latência subindo a pilha; e o custo da alternativa é
   um buffer e uma travessia inteira da pilha por quadro que o próprio processo enviou.
7. **Pool esgotado não é tratado além do que existe.** Se o pool acaba, o quadro **fica no socket** —
   nada é perdido — e `NIC::free` acorda a thread quando um buffer volta (`nic.h:108-121`), porque a
   notificação é *edge-triggered*. Esse caminho não foi exercitado por nenhuma execução: com 32
   buffers, quadros de 33 bytes e 25 remetentes a uma mensagem por segundo, não há como enchê-lo.
8. **Um erro real do socket é contado, não reportado.** `Engine::receive` distingue socket vazio
   (`0`) de falha do socket (`-1`), e a `NIC` conta a segunda em `Statistics::rx_errors`. Reportar
   para cima exigiria um caminho de erro que a API dele não tem, então o que sobra é contar e seguir
   drenando — e o teste `a_socket_that_fails_is_counted_and_the_thread_carries_on` mostra as duas
   coisas. `EINTR` não é alcançável: a leitura é `MSG_DONTWAIT`, e sem bloqueio o kernel devolve
   `EAGAIN`.
9. **A ligação estática precisa nomear um símbolo do libpthread.** Antes da glibc 2.34 o
   libpthread é um arquivo separado, e um link estático só traz os objetos para os quais enxerga
   referência: o resto do suporte a threads fica como símbolo fraco valendo zero, e o programa morre
   saltando para o endereço zero na primeira vez que usa um. Apareceu com `g++ 9` sobre glibc 2.31,
   nos seis processos de uma VM, sempre no encerramento. O `-Wl,-u,pthread_join` do `Makefile` é o
   que resolve, e da 2.34 em diante não custa nada — medido: com e sem, o binário sai byte a byte
   igual.
10. **O p95 é por posto mais próximo, sem interpolação** (`analyze-capture.cpp`). É a menor amostra
    igual ou acima de 95% delas — `ceil(0,95n)`, contando de um. Interpolar é outro método,
    igualmente legítimo, e daria um valor entre dois vizinhos; com 360 amostras a diferença é
    irrelevante.
11. **O intervalo de sequências vem do fio, e o cálculo do buraco confia nele.** `span = last -
    first + 1` usa números que o remetente escolheu: um par malicioso poderia mandar sequência
    `0xFFFFFFFF` e fazer o `span` transbordar, escondendo um buraco. Não é alcançável aqui — as duas
    pontas são nossas e a sequência vai de 0 a 19 —, e a guarda `if (span > count)` impede que
    `gaps` fique negativo em qualquer caso. Autenticidade de mensagem é o que a **etapa 6** traz.
12. **O número de componentes aparece em dois lugares:** a tabela de montagem em `app/vehicle.cpp` e
    a constante do `tests/run-fleet.sh`. Um sexto papel não passa despercebido — a contagem de
    `READY` deixa de bater e o `make` falha —, mas a mensagem só faz sentido lendo os dois.

---

## 12. O que vem na P2

A P2 acrescenta uma segunda `Engine`, de memória compartilhada em modelo produtor × consumidor, para
a comunicação entre componentes de uma mesma VM, e a mensagem passa a ser `M = {origin, payload}`.
O desenho já está preparado: `NIC` é `template <typename Engine>`, herda `private Engine`, e **nada
acima da `Engine` precisa mudar** — que é o que a proposta §2 exige. É também onde a contagem de
referências do `Buffer` (§7) passa a fazer falta de verdade.

---

## 13. Diagramas

- [`diagrama-de-classes.md`](diagrama-de-classes.md) — as classes, a herança e quem observa quem,
  **com as condições**.
- [`diagrama-de-sequencia.md`](diagrama-de-sequencia.md) — o caminho de uma mensagem, descendo e
  subindo.

Os dois estão em Mermaid, renderizado pelo GitHub e legível como texto em qualquer editor. Uma
fonte só, para o diagrama não envelhecer em silêncio enquanto o código muda.
