# Diagrama de classes — P1

Nomes, assinaturas e relações são os do código. Se um nome aqui não existir em `lib/` ou `app/`, o
diagrama está errado — não o código.

> Escolher um diagrama de classes e um de sequência é **decisão do grupo**: a proposta pede
> *"especificações e diagramas de projeto"* sem dizer quais.

## A pilha e quem observa quem

```mermaid
classDiagram
    direction TB

    class Ethernet {
        +ADDRESS_SIZE = 6
        +MTU = 1500
        +Protocol : uint16
        +Address
        +Header : dst, src, prot
        +Frame : header, payload
    }

    class Engine {
        #Engine()
        #send(frame, size) int
        #receive(frame, size) int
        #address() Address
        #wait_event()
        #signal_event()
        -handle_sigio(sig)$
        -_socket : int
        -_event : Semaphore
        -_instance : atomic~Engine*~$
    }

    class NIC~Engine~ {
        +BUFFER_SIZE = SEND_BUFFERS + RECEIVE_BUFFERS
        #NIC()
        +send(dst, prot, data, size) int
        +receive(src, prot, data, size) int
        +alloc(dst, prot, size) Buffer
        +send(buf) int
        +free(buf)
        +unmarshal(buf, src, dst, data, size) int
        +address() Address
        +address(Address)
        +statistics() Statistics
        +attach(obs, prot)
        +detach(obs, prot)
        #start()
        -receive_loop()
        -drain()
        -_statistics : Statistics
        -_buffer : Buffer[BUFFER_SIZE]
        -_receive_thread : thread
    }

    class Protocol~NIC~ {
        +PROTO = Traits::ETHERNET_PROTOCOL_NUMBER$
        +PORT_ANY = 0xFFFF$
        +Address : paddr + port
        +Header : from, to, size
        +Packet : Header + Data
        #Protocol(nic)
        +send(from, to, data, size) int$
        +receive(buf, from, data, size) int$
        +attach(obs, address)$
        +detach(obs, address)$
        -update(observed, prot, buf)
        -_nic : NIC*$
        -_observed : Observed$
    }

    class Communicator~Channel~ {
        +Communicator(channel, address)
        +send(message) bool
        +receive(message) bool
        +stop()
        -update(observed, c, buf)
        -_channel : Channel*
        -_address : Address
    }

    class Conditional_Data_Observer~T,C~ {
        <<interface>>
        +update(observed, c, d)*
    }
    class Conditionally_Data_Observed~T,C~ {
        +attach(o, c)
        +detach(o, c)
        +notify(c, d) bool
    }
    class Concurrent_Observer~D,C~ {
        +QUEUE_SIZE = 64
        +update(c, d)
        +updated() D*
        +stop()
        -_semaphore : Semaphore
        -_data : List
    }
    class Concurrent_Observed~D,C~ {
        +attach(o, c)
        +detach(o, c)
        +notify(c, d) bool
        +notify_all(c, d) bool
    }

    class Buffer~T~ {
        +frame() T*
        +size() uint
        +busy() bool
        +take()
        +hold(extra)
        +release() uint
    }
    class Message {
        +MAX_SIZE = Traits::MAX_SIZE
        +data() void*
        +size() uint
    }
    class Statistics {
        +tx_packets, tx_bytes, tx_errors
        +rx_packets, rx_bytes, rx_dropped
    }

    NIC --|> Ethernet : public
    NIC --|> Conditionally_Data_Observed : public
    NIC --|> Engine : private
    Protocol --|> Conditional_Data_Observer : private
    Communicator --|> Concurrent_Observer : public

    Conditionally_Data_Observed o-- Conditional_Data_Observer : Ordered_List por condição
    Concurrent_Observed o-- Concurrent_Observer : Ordered_List por condição
    Protocol *-- Concurrent_Observed : _observed (static)

    Protocol ..> NIC : _nic (static)
    Communicator ..> Protocol : _channel
    NIC *-- Buffer : pool fixo
    NIC *-- Statistics
    Communicator ..> Message

    note for NIC "observada por ETHERTYPE<br/>par CONDICIONAL: notify sincrono,<br/>o observador nao guarda o buffer"
    note for Protocol "observado por PORTA<br/>par CONCORRENTE: update enfileira<br/>e da V no semaforo"
```

**Dois membros da `NIC` aparecem no diagrama e não têm corpo:** `receive(src, prot, data, size)` e
`address(Address)` são **declarados sem definição**, porque é isso que o esboço traz e escrever
corpo seria ir além dele. O motivo de cada um está em `doc/relatorio-p1.md` §10.3.

**A leitura em uma frase:** `NIC` é observada pelo **ethertype** e usa o par **condicional**, que
notifica de forma síncrona; `Protocol` é observado pela **porta** e usa o par **concorrente**, que
enfileira o dado e libera a thread da aplicação com um V no semáforo. É aí que a pilha vira
assíncrona, e é o motivo de `Protocol::Observer` ser `Concurrent_Observer` e não
`Conditional_Data_Observer` como no esboço: o `Communicator` **dele** herda `Concurrent_Observer` e
chama `updated()`.

## A fachada, e a aplicação

```mermaid
classDiagram
    direction LR

    class Network_Interface {
        <<stack.h>>
    }
    class Channel {
        <<stack.h>>
        +Channel(nic)
    }
    class Endpoint {
        <<stack.h: typedef>>
    }
    class Stack {
        <<lib/include/stack.h>>
        +channel() Channel*
        +local(port) Address
    }

    class Vehicle {
        +Vehicle(id, messages)
        +run() int
        -run_component(index) int
        -announce() uint
    }
    class Component {
        +Component(role, port, vehicle)
        +run(messages)
        #produce() int32*
        #react(payload)
        #send(payload) bool
        -publish(messages)
        -serve()
        -report()
        -_endpoint : Endpoint
    }
    class Sensor
    class Powertrain
    class ECU {
        #react(payload)
    }
    class Actuator
    class Fusor

    Network_Interface --|> NIC : especializa para instanciar
    Channel --|> Protocol : especializa para instanciar
    Endpoint ..> Channel : Communicator~Channel~
    Stack ..> Channel : monta a pilha, uma por processo

    Vehicle ..> Component : fork, 1 processo por componente
    Vehicle *-- Endpoint : o veiculo tambem e um agente
    Sensor --|> Component
    Powertrain --|> Component
    ECU --|> Component
    Actuator --|> Component
    Fusor --|> Component
    Component *-- Endpoint

    note for Stack "a aplicacao inclui SO este header.<br/>nao nomeia camada nenhuma abaixo do end-point"
    note for Vehicle "abre o end-point SO depois do fork:<br/>antes dele os filhos herdariam o socket,<br/>o dono do SIGIO e o once_flag do pai"
    note for Network_Interface "NIC e Protocol tem construtor PROTEGIDO:<br/>especializar e a unica forma de instanciar,<br/>e e por isso que a fachada existe"
```

## O quadro no fio

```
 0        6        12   14      16      18      20                    33 bytes
 +--------+--------+----+-------+-------+-------+---------------------+
 | dst    | src    |type| from  | to    | size  | Payload             |
 | ff:...ff| MAC VM |88B5|  porta| porta | bytes | kind vehicle origin |
 |        |        |    |       |       |       | port seq value      |
 +--------+--------+----+-------+-------+-------+---------------------+
 |    Ethernet::Header    |   Protocol::Header  |  M = {.*}, opaco    |
 | lib/include/ethernet.h | lib/include/protocol.h | app/component.h |
```

Todos os campos multibyte vão em **ordem de rede**: o ethertype (`nic.h:92`), os três campos do
`Protocol::Header` (`protocol.h:87`) e os do `Payload` (`component.cpp:120-122`; `kind`, `vehicle` e
`origin` têm um byte e não convertem).
