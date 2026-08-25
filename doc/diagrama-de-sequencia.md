# Diagrama de sequência — P1

O caminho de uma mensagem, ponta a ponta. É o que ele pede ao vivo na apresentação, e cada seta
corresponde a uma chamada que existe no código, com `arquivo:linha`.

## 1. Saída — uma thread só, chamadas encadeadas

```mermaid
sequenceDiagram
    autonumber
    participant App as Component<br/>(app/component.cpp)
    participant Com as Communicator<br/>(communicator.h)
    participant Pro as Protocol<br/>(protocol.h)
    participant Nic as NIC<br/>(nic.h)
    participant Eng as Engine<br/>(engine.cpp)
    participant Ker as kernel do guest

    App->>Com: send(Message*)  :166
    Note over Com: destino = {ff:ff:ff:ff:ff:ff, PORT_ANY}<br/>quem age e decidido em cima, nunca pela rede
    Com->>Pro: send(from, BROADCAST, data, size)  :42
    Pro->>Nic: alloc(paddr, PROTO, sizeof(Header)+size)  :147
    Nic-->>Pro: Buffer*  (do pool fixo, sem alocacao)
    Note over Pro: escreve Protocol::Header sobre o payload<br/>do frame e os dados logo depois  :151-152
    Pro->>Nic: send(Buffer*)  :155
    Nic->>Eng: send(frame, size)  :98
    Eng->>Ker: sendto(AF_PACKET/SOCK_RAW)  :126
    Ker-->>Eng: bytes enviados
    Eng-->>Nic: n
    Note over Nic: tx_packets++, tx_bytes += n  :100-101
    Nic-->>Pro: n
    Pro->>Nic: free(Buffer*)  :156
    Pro-->>Com: size
    Com-->>App: true
```

**Uma thread só**, do `send` da aplicação até o `sendto` — é o que a anotação de 17/08 pede. **Um
buffer só**, do pool da NIC, sem cópia de payload por camada.

## 2. Entrada — assíncrona, sem rendez-vous

```mermaid
sequenceDiagram
    autonumber
    participant Ker as kernel do guest
    participant Sig as handler SIGIO<br/>(engine.cpp:160)
    participant Rx as thread da NIC<br/>(nic.h:182)
    participant Pro as Protocol<br/>(protocol.h)
    participant Obs as Concurrent_Observer<br/>(observer.h)
    participant App as thread da aplicacao<br/>(component.cpp:138)

    Note over App: bloqueada em receive() desde antes de o quadro chegar
    Ker->>Ker: quadro chega. o ethertype 0x88B5 e o nosso,<br/>entao vai para o nosso socket e nao para a pilha IP
    Ker->>Sig: SIGIO (socket em O_ASYNC, dono definido)  :80-81
    Note over Sig: faz UMA coisa: sem_post.<br/>salva/restaura errno, le um atomic~Engine*~.<br/>pthread_mutex_lock NAO e async-signal-safe,<br/>por isso a notificacao nao pode rodar aqui
    Sig->>Rx: V no semaforo (signal_event)  :166
    Rx->>Rx: acorda de wait_event() e drena tudo o que estiver pendente  :192
    Rx->>Rx: alloc do pool, recvfrom. o quadro do proprio MAC e<br/>descartado no ponto mais barato  :engine.cpp:145
    Rx->>Pro: notify(ethertype, Buffer*)  :215
    Note over Pro: par CONDICIONAL, sincrono:<br/>quem observa nao guarda o buffer
    Pro->>Pro: le a porta de destino do Protocol::Header  :196
    Pro->>Obs: notify_all(PORT_ANY, Buffer*)  :205
    Note over Obs: par CONCORRENTE: enfileira e da V.<br/>e aqui que a pilha vira assincrona
    Obs->>App: V no semaforo  :192
    App->>App: updated() devolve o Buffer*  :communicator.h:58
    App->>Pro: receive(buf, &from, data, MAX_SIZE)  :66
    Pro->>Pro: unmarshal para uma copia local e free(buf)  :163-164
    Pro-->>App: bytes de payload
    App-->>App: Message pronta, serve() reage  :component.cpp:138
```

**Nenhum rendez-vous:** ninguém avisa ninguém de que vai enviar. Quem envia envia; quem recebe está
bloqueado num semáforo e é acordado pela interrupção. É o que a proposta exige (*"a recepção de
mensagens deve ser sempre assíncrona, sem protocolos de rendezvous"*) e o que a aula reforça
(*"arquitetura de rendez vous não é uma opção pra gente"*).

## 3. O par medido, e de onde sai o tempo

```mermaid
sequenceDiagram
    autonumber
    participant S1 as sensor da VM 1
    participant Bus as barramento (captura vm1.pcap)
    participant E2 as ecu da VM 2
    participant E3 as ecu da VM 3
    participant E45 as ecus das VMs 4 e 5

    S1->>Bus: KIND_DATA, port=ROLE_SENSOR, seq=N
    Note over Bus: t0 — carimbo da captura da VM 1
    Bus->>E2: broadcast
    Bus->>E3: broadcast
    Bus->>E45: broadcast
    E2-->>Bus: KIND_REPLY, origin=1, seq=N
    E3-->>Bus: KIND_REPLY, origin=1, seq=N
    E45-->>Bus: KIND_REPLY, origin=1, seq=N
    Note over Bus: t1 — carimbo da MESMA captura<br/>latencia = t1 - t0, ida-e-volta
```

**Por que dentro de uma captura só.** As cinco capturas não compartilham relógio: o `filter-dump` do
QEMU carimba o `QEMU_CLOCK_VIRTUAL` daquela VM somado a um `start_ts` obtido **uma vez** com
`mktime()`, em segundos inteiros (`net/dump.c`). Medindo a ida e a volta dentro da captura de quem
perguntou, o deslocamento de época cancela.

**Contagem:** 5 sensores × 18 sequências pós-aquecimento × 4 ECUs remotos = **360 amostras**.

## 4. Ciclo de vida — subida e descida, simétricas

```mermaid
sequenceDiagram
    autonumber
    participant Stack as stack.cpp (fachada)
    participant Nic as NIC
    participant Eng as Engine
    participant Pro as Protocol
    participant Com as Communicator

    rect rgb(238, 246, 238)
    Note over Stack,Com: subida — a ordem importa
    Stack->>Nic: constroi Network_Interface
    Nic->>Eng: socket(AF_PACKET, ..., 0x88B5), bind, SIOCGIFHWADDR
    Eng->>Eng: instala o handler ANTES de ligar O_ASYNC<br/>(a acao default de SIGIO e terminar o processo)
    Stack->>Pro: constroi Channel(&nic)
    Pro->>Nic: attach(this, PROTO)
    Stack->>Nic: SO AGORA start(), com a pilha inteira montada  :stack.cpp:22
    Note over Nic: no construtor a thread drenaria com a lista de<br/>observadores vazia. dentro do attach ela estaria<br/>rodando com o construtor de Channel inacabado
    Com->>Pro: attach(this, porta do papel)
    end

    rect rgb(250, 240, 238)
    Note over Stack,Com: descida — o inverso, e sem sleep
    Com->>Pro: stop(): detach primeiro, depois libera o leitor
    Com->>Pro: ~Communicator: detach
    Pro->>Nic: ~Protocol: detach(this, PROTO)
    Nic->>Nic: ~NIC: para a thread e faz join
    Nic->>Eng: ~Engine: tira o O_ASYNC, ignora SIGIO,<br/>zera o ponteiro que o handler le, fecha o socket
    end
```
