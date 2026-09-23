#import "@preview/merman:0.1.0": mermaid

#set page(paper: "a4", margin: 2.5cm)
#set par(justify: true, leading: 1em, first-line-indent: (amount: 1.5em, all: true))
#set text(font: "New Computer Modern")
#set heading(numbering: "1.")
#show heading: set block(above: 2.5em, below: 1.5em)
#show link: set text(fill: blue.darken(50%))

#set text(
  font: "New Computer Modern",
  size: 11pt,
  lang: "pt",
  region: "BR"
)

#set par(
  justify: true,
  leading: 1em,
  first-line-indent: 1.5cm 
)
#show heading: set text(weight: "bold", font: "New Computer Modern")
#show heading.where(level: 1): it => {
  v(2em, weak: true)
  it
  v(1em, weak: true)
}

// #align(center)[
//   #text(18pt, weight: "bold")[Comunicação em Sistemas Autônomos Críticos -- Entrega 1] \
//   #v(0.5em)
//   #grid(
//   columns: (1fr, 1fr, 1fr), 
//   align: (left, center, right), 
//   [Grupo: M6],
//   [Disciplina: INE5424],
//   [Data: #datetime.today().display("[day]/[month]/[year]")]
//   )
//   #text(12pt)[Discentes: Leonardo de Sousa Marques, Pedro Henrique Gimenez e Thayse Estevo Teixeira]
// ]

#include "capa.typ"

// Sumário
#outline(title: [Sumário])
#pagebreak()

// Numeração de página
#counter(page).update(1)
#set page(numbering: "1")

#v(0.5em)

= Introdução

Este documento descreve a implementação do projeto final da disciplina Sistemas Operacionais II (INE5424), agora em sua segunda etapa. A primeira etapa preparou o cenário de comunicação entre sistemas autônomos por meio de uma versão minimalista da API capaz de sustentá-lo. 

Para isso, _raw sockets_ carregam _frames Ethernet_ sem IP para 5 veículos com VMs QEMU associadas, cada um com 5 processos POSIX como seus componentes. Isto ocorre em uma rede virtual privada com comunicação de modo _broadcast_.

Ao fim de tudo, ainda é calculada a latência a partir do Round-Trip Time (RTT) -- que considera o tempo inicial de envio do sinal e o tempo final de recebimento da confirmação --, expondo estatísticas sobre os valores capturados.

A segunda etapa estende essa mesma API para a comunicação entre os componentes de um mesmo veículo, isto é, entre processos de uma mesma VM. Essa comunicação interna passa a usar memória compartilhada num modelo produtor-consumidor, numa segunda _Engine_, e o processo do veículo passa a ser o _gateway_ que liga a memória compartilhada ao _raw socket_. Toda a diferença entre os dois meios fica nas _Engines_ e no _gateway_. Além disso, as mensagens passam a carregar sua origem, no formato M = {origin, payload}, para que possam ser respondidas.

= Requisitos

- O projeto foi realizado em C++, utilizando apenas a C Standard Library (libc) e a C++ Standard Library em plataforma POSIX nativa. Não há dependência externa em nenhum ponto do caminho do _make_: o cálculo da latência que ele reporta é C++, em _tests/analyze-capture.cpp_;
- A biblioteca é entregue como um arquivo estático, _build/lib/libvehicle.a_, montado com _ar_ a partir dos objetos de _lib/source/_. A aplicação a consome como consumiria qualquer outra: inclui os cabeçalhos de _lib/include/_ e linka com _-L_ e _-l_ (_Makefile_). O arquivo estático evita ter de ensinar o carregador dinâmico do _guest_ sobre uma biblioteca nova, coisa que a imagem mínima não teria como fazer;
- São criados 5 veículos, cada um associado a uma VM QEMU: SO2_VM_COUNT vale 5 por padrão em _tests/run-fleet.sh_, que é onde o laço sobe uma _qemu-system-x86_64_ por veículo;
- Veículo criado como macro-objeto: declarado como _class Vehicle_ em _app/vehicle.h_;
- 5 componentes por veículo, cada um é um macro-objeto associado a um processo POSIX: declarado como _class Component_ em _app/component.h_. A tabela de montagem _ASSEMBLY_ e o _fork_ que cria um processo por entrada dela estão em _app/vehicle.cpp_;
- Comunicação sempre por _broadcast_: _Communicator::send_ endereça sempre _Channel::Address::BROADCAST_, e _tests/analyze-capture.cpp_ reprova a execução se um só quadro sair para outro destino;
- API unificada para todo agente: o veículo abre o mesmo _Endpoint_ que os componentes, e a frota assere que cada um alcançou os outros quatro em _Vehicle::announce_ dentro de _app/vehicle.cpp_;
- Os eventos assíncronos da pilha são tratados pelo padrão Observer X Observed, sem _rendez-vous_: ver o tópico 5. Fluxo deste documento;
- Rede virtual privada: barramento _multicast_ do QEMU, no _-netdev socket,mcast=_ que _tests/run-fleet.sh_ passa a cada VM;
- _Raw socket Ethernet_ confinado na _Engine_: toda chamada de AF_PACKET, _sendto_ e _recvfrom_ do projeto está em lib/source/engine.cpp, e só o _gateway_ do veículo abre um;
- Identificação dos atores da comunicação: ver o tópico 8. Endereçamento deste documento.
- Cálculo de latência automatizado ao fim do make: o alvo _test_ do _Makefile_ termina rodando o analisador sobre as capturas que a frota acabou de produzir;
- Comunicação entre processos da mesma VM numa segunda _Engine_: a _Shared_Engine_ (_lib/include/shared_engine.h_) usa o barramento de memória compartilhada System V de _lib/include/local_bus.h_, num modelo produtor-consumidor. É sobre ela que roda a NIC de cada componente; NIC e _Communicator_ são os mesmos da etapa 1, e o _Protocol_ ganhou o veículo de destino no cabeçalho e a decisão de manter o quadro dentro do veículo;
- Mensagem M = {origin, payload}: além do _payload_ opaco, a mensagem carrega a origem {MAC, porta}, preenchida pela biblioteca na recepção em _Communicator::receive_, para que possa ser respondida. A origem sai dos cabeçalhos que já viajam, então a biblioteca não a transmite duas vezes. A aplicação ainda leva no _Payload_ o veículo e a porta, porque é por eles que a análise das capturas identifica cada leitura no fio;
- Endereçamento lógico: cada forma de endereço é uma forma de comunicação, e as seis estão no tópico 8. Endereçamento. O _Communicator_ continua mandando sempre para _Channel::Address::BROADCAST_; o envio dirigido fica no _Protocol_, para as camadas das próximas etapas.

= Cenário
#align(center)[
barramento multicast do QEMU (o "cabo")

  ┌───────────────┬──────────────┬───────────────┬───────────────┐

#grid(
  columns: (1fr, 1fr, 1fr, 1fr, 1fr), 
  align: (center, center, center, center, center), 
  [ VM 1

    02:..:01],
  [ VM 2

    02:..:02],
  [ VM 3

    02:..:03],
    [ VM 4

    02:..:04],
    [ VM 5

    02:..:05]
  )

 
 5 veículos -- 1 MAC por veículo
]
 
   ├── processo: sensor      (porta 1)
   
   ├── processo: powertrain  (porta 2)
   
   ├── processo: ecu         (porta 3)
   
   ├── processo: actuator    (porta 4)
   
   └── processo: fusor       (porta 5)  ← 5 componentes

O _socket UDP multicast_ existe só no _host_, e é a simulação do cabo _Ethernet_. Dentro do _guest_ não há IP, UDP, ou TCP/IP configurado -- a biblioteca fala direto na camada de enlace. O IP e a porta que aparecem na captura são o envelope do QEMU, nunca endereço do protocolo.

Cada componente publica uma leitura por segundo, 20 vezes, e ao mesmo tempo atende o que chega. A leitura é um valor aleatório com faixa condizente com o papel (temperatura, rotação, carga, ângulo de esterço, distância).

= Estrutura
#v(-0.85em)
#align(center)[
Aplicação (Component)           

_só enxerga Communicator, Message, Address, Port_

  │
  
Communicator\<Channel>            

_end-point observa o protocolo pela sua porta_

  │
  
Protocol\<NIC>                    

_endereço lógico = {MAC, Porta}; observa a NIC pelo ethertype_

  │
  
NIC\<Shared_Engine>               

_endereços Ethernet, pool de buffers, demultiplexação_

  │
  
Shared_Engine                    

_memória compartilhada dentro da VM; o gateway do veículo a liga ao raw socket_

  │
  
kernel do guest
]

_Engine_ isola a _syscall_, por isso NIC é template _\<typename Engine>_ e herda _private Engine_. É também a única parte da biblioteca amarrada ao sistema operacional: AF_PACKET e _\<linux/if_packet.h>_ só existem em _lib/source/engine.cpp_ e _lib/include/engine.h_. Acima dela não há nada específico de SO nem de arquitetura — _grep_ por _as_m_, _\__x86_, _\__amd64_ ou _\#ifdef_ ARCH em _lib/_ devolve zero, e todo campo de fio passa por _htons/ntohs/htonl_. Na etapa 2 a NIC passa a ser _NIC\<Shared_Engine>_: a mesma NIC, sobre a segunda _Engine_, e nenhuma camada acima percebe a diferença.

NIC apresenta a _Engine_ como uma interface _Ethernet_: aloca do _pool_, escreve o cabeçalho de enlace, envia e demultiplexa o que chega pelo _ethertype_, notificando quem se registrou para aquele número.

_Protocol_ troca MAC por endereço lógico e demultiplexa por porta, notificando o _end-point_ registrado.

_Communicator_ é o _end-point_ que a aplicação vê. Bloqueia num semáforo até chegar mensagem para ele, sem _rendez-vous_ com quem envia.

Nenhum arquivo em _app/_ nomeia NIC, _Protocol, Engine, Buffer, Observer, Observed, Statistics, Channel_ ou _Ethernet_. A aplicação usa _Endpoint, Message, Address, Port, channel()_ e local(), e o veículo usa também _Vehicle_Gateway_, todos vindos de um único _header, lib/include/stack.h_. O que ocorre é que _app/_ inclui _stack.h_, que por sua vez inclui _nic.h_ e _protocol.h_, já que _Communicator\<Channel>_ é template sobre o canal, e instanciá-lo exige o tipo completo.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  == Diagrama de Classes
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-aplicacao.png", width: 100%, height: 78%, fit: "contain"),
      caption: [A aplicação: o veículo, os componentes e o que eles trocam. Cada componente tem um _Endpoint_; o veículo tem o seu e sobe o _gateway_.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-fachada.png", width: 100%, height: 85%, fit: "contain"),
      caption: [A fachada: o que a aplicação enxerga. #raw("app/") só nomeia #raw("Endpoint"), #raw("Message"), #raw("Address"), #raw("Port"), #raw("channel()"), #raw("local()") e, no veículo, #raw("Vehicle_Gateway"), todos vindos de #raw("lib/include/stack.h").],
    )
  ]
]

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-pilha.png", width: 100%, height: 85%, fit: "contain"),
      caption: [A pilha, de cima para baixo: o _end-point_, o protocolo e a interface de rede.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-engine.png", width: 100%, height: 85%, fit: "contain"),
      caption: [As duas _Engines_. Cada componente roda a NIC sobre a _Shared_Engine_; o _Gateway_ do veículo entra no mesmo barramento e é o único com a _Engine_ do _raw socket_.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-observer-condicional.png", width: 100%, height: 85%, fit: "contain"),
      caption: [O par Observer × Observed condicional. É síncrono, e é por ele que a NIC entrega cada quadro ao protocolo registrado para o seu _ethertype_.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-observer-concorrente.png", width: 100%, height: 85%, fit: "contain"),
      caption: [O par concorrente, pelo qual o protocolo entrega ao _end-point_ da porta: uma fila e um semáforo entre a _thread_ da NIC e a da aplicação.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-dados.png", width: 100%, height: 85%, fit: "contain"),
      caption: [O que a NIC guarda e o que a aplicação troca. Dentro de um processo a sincronização é por _Semaphore_ e _std::mutex_; entre processos, pelos semáforos do _Local_Bus_. Nenhum _std::atomic_.],
    )
  ]
]

= Fluxo

== Saída: 

-- O componente monta um _Payload_ e chama _Endpoint::send_, em _Component::send_;

-- _Communicator_ endereça _Channel::Address::BROADCAST_ — MAC de _broadcast_ + PORT_ANY, em _Communicator::send_;

-- _NIC::alloc_ reserva um _buffer_ do _pool_ e escreve o cabeçalho _Ethernet_, chamado de dentro de _Protocol::send_;

-- O cabeçalho do protocolo (_from, to, size_) é escrito sobre o _payload_ do _frame_, e os dados logo depois, ainda em _Protocol::send_;

-- _NIC::send(Buffer\*)_ entrega o _frame_ inteiro à _Engine_ e contabiliza;

-- Em _Shared_Engine::send_, o _frame_ é copiado na caixa de cada outro processo da VM, pela memória compartilhada. Um deles é o _gateway_, que acorda e o manda ao fio por _sendto_ no AF_PACKET, a não ser que o destino de enlace seja o MAC do próprio veículo: aí o quadro não sai da VM;

-- O _buffer_ volta ao _pool_, ainda dentro de _Protocol::send_;

-- Nenhuma camada da pilha copia o _payload_: o mesmo _Buffer_ que a NIC alocou carrega a mensagem até a _Engine_. A cópia acontece ali, uma por caixa, quando a _Shared_Engine_ escreve o quadro para cada outro processo da VM.

== Entrada assíncrona, sem rendez-vous

-- O quadro chega, o _ethertype_ é o nosso, então o _kernel_ o entrega ao _socket_ do _gateway_, o único da VM;

-- O _socket_ está em O_ASYNC com dono definido por `fcntl(F_SETOWN, getpid())`, então o _kernel_ levanta SIGIO: _kernel do guest_;

-- O _handler_ faz _sem_post_ e nada além disso: salva e restaura _errno_, dá um V no semáforo de chegada do _gateway_ e volta. Ele alcança o semáforo por um ponteiro que a _Engine_ preenche antes de instalar o _handler_ e que continua válido até depois de desinstalá-lo, então não há o que validar dentro dele;

-- A _thread_ do _gateway_ acorda, lê o _socket_ até esvaziá-lo e copia cada quadro na caixa de cada componente. O quadro com o próprio MAC como origem é descartado ali: é o eco que o QEMU devolve de tudo o que a VM manda;

-- A _thread_ de recepção da NIC acorda do _wait_event()_ e drena todos os quadros pendentes, em _NIC::receive_loop_;

-- _Shared_Engine::receive_ tira o quadro da caixa do componente;

-- _Observed::notify(ethertype, buf)_ notifica o par condicional, síncrono, ao fim de _NIC::drain_;

-- _Protocol::update_ descarta o que é para outro veículo, lê a porta de destino e notifica o _end-point_;

-- _Concurrent_Observer::update_ enfileira o _buffer_ e dá V no semáforo;

-- A _thread_ da aplicação, bloqueada em_ updated()_, acorda com o _buffer_ na mão, dentro de _Communicator::receive_.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  == Diagramas de Sequência
  === Envio de Mensagem
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-envio-de-mensagem.png", width: 100%, height: 78%, fit: "contain"),
      caption: [Envio, da aplicação à NIC. Um único #raw("Buffer") do pool atravessa a pilha: nenhuma camada copia o payload.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-envio-ao-fio.png", width: 100%, height: 85%, fit: "contain"),
      caption: [Envio, da NIC ao fio. A _Shared_Engine_ copia o quadro na caixa de cada processo da VM, e o _gateway_ o leva ao fio.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  === Latência
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-medicao-de-latencia.png", width: 100%, height: 86%, fit: "contain"),
      caption: [Medição de latência. A pergunta e as respostas são lidas da mesma captura, porque os relógios de duas capturas não são comparáveis entre si.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  === Recepção Assíncrona 1
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-recepcao-assincrona-1.png", width: 100%, height: 86%, fit: "contain"),
      caption: [Recepção, primeira metade: do quadro no fio até o par condicional. O tratador de SIGIO faz um #raw("sem_post") e nada mais.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  === Recepção Assíncrona 2
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-recepcao-assincrona-2.png", width: 100%, height: 86%, fit: "contain"),
      caption: [Recepção, segunda metade: o par concorrente leva o quadro da thread da NIC até a thread da aplicação, sem rendez-vous com quem enviou.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  === Pilha
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-subida-da-pilha.png", width: 100%, height: 78%, fit: "contain"),
      caption: [Subida da pilha de um componente. A _thread_ de recepção só começa com a pilha inteira montada.],
    )
  ]
]
#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-descida-da-pilha.png", width: 100%, height: 85%, fit: "contain"),
      caption: [Descida. A _thread_ de recepção para antes de qualquer camada ser destruída, e o último processo a sair remove o barramento.],
    )
  ]
]

= Comunicação dentro do veículo

Na etapa 2 há duas _Engines_. A da etapa 1, _Engine_, é o _raw socket_ entre as VMs. A segunda, _Shared_Engine_, é memória compartilhada: um barramento, a classe _Local_Bus_ de _lib/include/local_bus.h_, que liga os processos de uma mesma VM. Cada componente roda a sua pilha sobre a _Shared_Engine_ e não tem _socket_ nenhum. NIC e _Communicator_ são os mesmos da etapa 1; o _Protocol_ ganhou o veículo de destino no cabeçalho e a decisão de manter o quadro dentro do veículo (tópico 8. Endereçamento).

== O gateway

Um veículo tem um único rádio, e só um processo fala com ele: o _gateway_ do veículo, a classe _Gateway_ de _lib/include/gateway.h_, que o processo do veículo sobe depois de criar os componentes. É o único processo da VM com _raw socket_. Ele entra no barramento como qualquer componente, e numa _thread_ própria leva quadros entre os dois meios:

-- O que um componente manda chega também à caixa do _gateway_. Se o destino de enlace é o MAC do próprio veículo, o quadro fica na VM; senão, vai ao fio;

-- O que chega do fio vai para a caixa de todos os processos da VM, e o _Protocol_ de cada um decide se o quadro é para ele.

O _socket_ não é compartilhado, então não há nada a sincronizar em volta dele: só o _gateway_ o usa. Os dois meios dão V no mesmo semáforo do _gateway_, o tratador de SIGIO pelo fio e os componentes pela caixa, então uma espera cobre os dois. E cada acordada esvazia os dois, porque nem o sinal nem uma rajada enfileiram.

O _gateway_ vive até o último componente terminar, porque é o caminho deles até os outros veículos. O custo do desenho é um salto a mais: todo quadro entre veículos passa pela _thread_ do _gateway_ na ida e na volta.

O _gateway_ usa a _Engine_ do _raw socket_ direto, sem uma NIC por cima. Ele trabalha com quadros inteiros e não entrega nada a um protocolo: uma NIC ali seria um _pool_, uma cópia e uma _thread_ a mais para repassar o quadro de um meio ao outro. Por isso a _Engine_ do _socket_ deixou de ser Engine de NIC: em vez de ter o seu próprio semáforo de chegada e as chamadas _wait_event_ e _signal_event_, ela recebe no construtor o semáforo do _gateway_ em que o tratador de SIGIO dá V.

O processo do veículo arma o SIGIO do _gateway_ antes de a sua própria pilha entrar no barramento, então essa entrada pode ser interrompida por um quadro que chega. O _semop_ nunca é reiniciado pelo _kernel_, com ou sem SA_RESTART (_signal(7)_), e por isso a entrada volta a esperar quando ele falha com EINTR. O teste _a_signal_while_joining_does_not_break_the_join_ provoca exatamente isso.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/p2-engine.png", width: 100%, height: 80%, fit: "contain"),
      caption: [As duas _Engines_ e o _gateway_: os componentes só na memória compartilhada, o _gateway_ também no _raw socket_.],
    )
  ]
]

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/p2-gateway-vida.png", width: 100%, height: 85%, fit: "contain"),
      caption: [A vida do _gateway_: sobe depois do _fork_ e só cai depois que o último componente terminou.],
    )
  ]
]

== Produtor-consumidor

O barramento é um segmento System V (_shmget_ e _shmat_) com uma caixa por processo. Cada caixa é o produtor-consumidor de Dijkstra: um _ring buffer_ de _CAPACITY_ quadros, com o semáforo _free_ contando as vagas, _used_ contando os quadros e _lock_ protegendo _head_ e _tail_. Ao enviar, um processo copia o quadro na caixa de cada irmão; ao receber, lê só a sua.

Os semáforos são POSIX, criados com _pshared_ 1 e guardados dentro do próprio segmento. É o que faz o V de um processo acordar o P de outro: com _pshared_ 0 o semáforo é privado ao processo que o criou, e o teste _the_local_bus_carries_frames_between_processes_ mostra isso, com os leitores nunca acordando. Nada no segmento é ponteiro, porque cada processo o mapeia num endereço diferente.

Cada caixa tem ainda o semáforo _arrival_, que acorda o dono da caixa: a _thread_ de recepção da NIC, num componente, ou a _thread_ do _gateway_, em quem o tratador de SIGIO também dá V. Num componente, _used_ e _arrival_ andam juntos, e parecem contar a mesma coisa. Não contam: _used_ é o "cheios" de Dijkstra e só é consultado sem bloquear, e quem espera é o _arrival_, porque no _gateway_ ele também recebe as chegadas do fio, e uma espera só precisa cobrir os dois meios.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/p2-barramento.png", width: 100%, height: 80%, fit: "contain"),
      caption: [O segmento: uma caixa por processo, cada uma com os semáforos do produtor-consumidor, todos com _pshared_ 1.],
    )
  ]
]

== Uma cópia por leitor, e a caixa cheia

Escrever uma vez num anel só, com um cursor por leitor, economizaria cópias. Mas aí o leitor mais lento seguraria a vaga de todo mundo, e o sensor esperaria o componente mais atrasado do carro para publicar a próxima leitura. Com uma caixa por leitor, um leitor lento só enche a própria caixa. A cópia custa pouco, porque só o tamanho real do quadro é copiado: 47 bytes para uma leitura desta aplicação.

Quem escreve nunca espera quem lê. Com a caixa de um irmão cheia, _produce_ recusa o quadro para aquele irmão, entrega para os demais e devolve _false_. _Shared_Engine::send_ devolve -1, a NIC conta um _tx_fail_ e o _Communicator::send_ devolve _false_ para a aplicação. A falha não é silenciosa, e bloquear não serviria: num envio para todos, esperar o leitor mais lento é deixar o componente mais lento ditar o ritmo do veículo. Pior, dois processos que enviam um para o outro podiam ficar esperando, cada um, a caixa do outro esvaziar, e nenhum lê enquanto espera: o teste de exaustão sob carga, com a escrita trocada para esperar vaga, trava exatamente assim. O _false_ quer dizer "não chegou a todos", e não "não saiu": os outros irmãos e o fio podem ter recebido o quadro. É o mesmo _false_ de quando o _pool_ de envio está vazio e nada saiu, e a aplicação não distingue os dois, porque o que ela faria nos dois casos é o mesmo: seguir para a próxima leitura.

A caixa enche quando o dono lê mais devagar do que os quadros chegam, por tempo bastante para acumular _CAPACITY_ deles. A thread de recepção passa cada quadro da caixa para o _pool_ da NIC, e a caixa tem quatro vezes a metade de recepção desse _pool_. Dois testes forçam o caso. Em _a_full_mailbox_only_costs_its_own_reader_, um leitor parado recebe _CAPACITY_ quadros e o seguinte é recusado, sem espera. Em _a_mailbox_under_load_refuses_without_blocking_or_corrupting_, três processos inundam um leitor que lê de verdade, só que mais devagar: há recusas, ninguém espera, e o que o leitor recebe chega inteiro, na ordem de cada remetente e sem repetição.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/p2-sequencia.png", width: 100%, height: 80%, fit: "contain"),
      caption: [Um quadro de um processo para o irmão, e o caso da caixa cheia.],
    )
  ]
]

== Quem cria o barramento

Todo processo da VM chama o mesmo construtor, com a chave de _Traits\<Local_Bus>::KEY_. O primeiro passo é criar um semáforo System V com _IPC_CREAT | IPC_EXCL_: o _kernel_ garante que só um processo consegue, e no Linux ele nasce valendo 0 (_semget(2)_). Esse processo cria o segmento, constrói as caixas e só então dá o V. Os outros encontram o semáforo já criado, bloqueiam no P e só tocam no segmento depois do V. Ninguém lê um barramento pela metade, e ninguém fica girando num laço à espera.

Depois disso, o mesmo semáforo protege a entrada e a saída. Uma caixa nunca é entregue duas vezes, então nenhum semáforo é inicializado de novo, o que seria comportamento indefinido (_sem_init(3)_). O último processo a sair remove o semáforo e o segmento, e a próxima execução começa do zero.

A alternativa mais simples seria o veículo mapear a região com _mmap_ antes do _fork_, e os filhos herdariam o mapeamento. Mas aí quem cria o barramento seria a aplicação, fora das _Engines_, e a biblioteca passaria a depender da ordem em que a aplicação cria os processos. Com o semáforo System V, qualquer processo que monte a pilha acha o barramento sozinho.

_semop_ não pode ser chamado de dentro de um tratador de sinal, e por isso ele só aparece na entrada e na saída. No caminho de cada quadro só há os semáforos POSIX das caixas, e no tratador só _sem_post_.

A escolha de _shmget_ no lugar de _shm_open_ não é gosto. O _init_ da imagem monta _/proc_, _/sys_ e _/dev_, mas não _/dev/shm_, que é onde _shm_open_ e _sem_open_ criam os seus objetos. Dentro da VM os dois falham com ENOENT, e _shmget_ funciona; conferimos rodando um programa de teste numa das VMs.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/p2-entrada.png", width: 100%, height: 80%, fit: "contain"),
      caption: [A entrada no barramento. O semáforo System V decide quem cria o segmento e segura os outros até ele estar pronto.],
    )
  ]
]

== Configuração via Traits

A chave, o número de membros e a capacidade das caixas ficam em _Traits\<Local_Bus>_: _KEY_, _MEMBERS_ e _CAPACITY_. São 8 membros: os cinco componentes, o _end-point_ do próprio veículo e o _gateway_, com folga para um.

= Paralelismo

- Escopo da sincronização. A primitiva certa depende de quem se sincroniza com quem:

#align(center)[
  #table(
    columns: 4,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Quem*], [*Onde está o dado*], [*Primitiva*], [*pshared*],
    [a thread de recepção da NIC e as threads da aplicação, no mesmo processo], [memória do processo], [_Semaphore_, _std::mutex_], [0],
    [os processos de um veículo], [segmento System V], [semáforos POSIX dentro do segmento], [1],
    [a entrada e a saída do barramento], [o _kernel_], [semáforo System V], [--],
  )
]

- Na etapa 1 não havia dado compartilhado entre processos, e sincronizar threads bastava. O defeito do _std::atomic_ que usávamos não era o tipo: era a variável morar na memória privada de cada processo, onde nenhum outro a enxergava. Na etapa 2 há dado entre processos, e ele mora num segmento que os dois mapeiam, com semáforos criados para isso;

- O _Semaphore_ existe por um motivo que vem antes da exclusão mútua: _sem_post_ é a única primitiva de sincronização que pode ser chamada de dentro de um tratador de sinal, e é ela que permite ao tratador de SIGIO entregar a chegada. Onde não há sinal, as duas primitivas dão a mesma exclusão, no mesmo escopo, e o projeto usa as duas: _Semaphore_ com valor 1 nos contadores e nas filas curtas (_Statistics_, _Buffer_, _List_, o estado da NIC), que foram os lugares onde a reentrega tirou o _std::atomic_; e _std::mutex_ com _lock_guard_ onde o trecho protegido chama outras funções (o _pool_ da NIC e as listas dos observadores), porque o _lock_guard_ libera na saída do escopo mesmo se uma exceção sair no meio;

- Sinal, não uma _thread_ bloqueada em _recvfrom_: com O_ASYNC + SIGIO, quem acorda o _gateway_ é a interrupção, não um _poll_;
- O _handler_ só faz _sem_post_: Notificar o observador toma _std::mutex_ nos dois pares Observer x Observed, e alocar _buffer_ toma o do _pool_ da NIC — logo a notificação não pode rodar no _handler_. Quando o _handler_ acorda, a _thread_ de recepção trabalha;

- Drenagem do _socket_: a chegada é notificada por sinal, e sinal padrão não enfileira — um SIGIO levantado enquanto outro ainda está pendente é descartado, e o _kernel_ não guarda quantos se perderam. Uma rajada de quadros portanto chega atrás de um SIGIO só. O teste _a_burst_on_a_real_socket_raises_one_sigio_ mostra isso no _kernel_ de verdade: com o SIGIO bloqueado enquanto 100 datagramas chegam a um _socket_ em O_ASYNC, o tratador roda uma vez; as mesmas 100 escritas espaçadas dão 100 sinais. Na etapa 2 quem recebe o SIGIO é o _gateway_, que esvazia o _socket_ a cada acordada, e _the_gateway_drains_a_burst_behind_one_notification_ mostra que ler um quadro por acordada deixaria o resto da rajada preso. A NIC também drena, em _NIC::drain_, porque ela é a mesma sobre qualquer _Engine_, e com uma que avisa por borda, como o _socket_ fazia na etapa 1, é a drenagem que evita a perda (_a_burst_coalesces_into_one_wakeup_so_the_socket_has_to_be_drained_). Sobre a _Shared_Engine_ cada quadro traz o seu V, e a drenagem só faz a primeira acordada levar tudo o que já estava na caixa. A alternativa de fazer os eventos de E/S enfileirarem, pedindo ao _kernel_ um sinal de tempo real em vez de SIGIO, não dispensaria a drenagem: o _fcntl(2)_ diz que, quando o limite de sinais de tempo real enfileirados é atingido, o _kernel_ volta a entregar SIGIO;

- Encerramento sem _sleep_ e sem matar processo: _Communicator::stop()_ primeiro desanexa do protocolo — nada mais é entregue — e só então libera o leitor com um V a mais. O que já estava enfileirado ainda é drenado, e nenhum _buffer_ fica preso num _end-point_ que parou de ler. Não há um único _sleep_ no projeto; o único bloqueio temporal é o _clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, …)_ do período de publicação, que é deadline absoluto e não sincroniza nada.

- Ordem de desmontagem: a fachada para a _thread_ de recepção antes que qualquer parte da pilha comece a ser destruída, no destrutor da _Stack_ em _lib/source/stack.cpp_, e é a contrapartida exata de só iniciá-la depois que tudo existe. Sem isso, o destrutor do canal roda enquanto a _thread_ ainda drena, e uma notificação alcança um _Protocol_ cuja tabela de métodos virtuais o destrutor da classe derivada já reescreveu. O _NIC::stop()_ que faz isso é simétrico ao _start()_ e é idempotente, de modo que o destrutor da NIC continua funcionando sozinho para quem monta a pilha à mão.

= Endereçamento

O endereço do _Protocol_ é MAC + porta. A metade física é o MAC da _Ethernet_ da interface nomeada em _Traits\<Engine>::INTERFACE_, que todos os processos da VM compartilham: o _gateway_ o lê por SIOCGIFHWADDR, e cada componente, que não tem _socket_, por _/sys/class/net_. A porta é o papel do componente, _Role 1..5_ no _enum Role_ de _app/component.h_, igual em todos os veículos, então qualquer veículo forma o endereço de qualquer componente de outro sem consultar ninguém. _PORT_ANY_ (0xFFFF) quer dizer todas as portas.

Cada forma de endereço é uma forma de comunicação:

#align(center)[
  #table(
    columns: 3,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Endereço*], [*Alcança*], [*Sai no fio?*],
    [{MAC próprio, porta}], [um componente deste veículo], [não],
    [{MAC próprio, PORT_ANY}], [todos os componentes deste veículo], [não],
    [{MAC de outro, porta}], [um componente de outro veículo], [sim],
    [{MAC de outro, PORT_ANY}], [todos os componentes de outro veículo], [sim],
    [{FF:FF:FF:FF:FF:FF, porta}], [aquele papel em todos os veículos, este incluído], [sim],
    [{FF:FF:FF:FF:FF:FF, PORT_ANY}], [todos], [sim],
  )
]

No fio, o destino de enlace é sempre _broadcast_. Por isso o MAC do veículo de destino viaja no cabeçalho do _Protocol_, que ficou com 12 bytes: o MAC de destino, as duas portas e o tamanho. O MAC de origem não entra no cabeçalho, porque já está no quadro _Ethernet_. Quem recebe descarta, em _Protocol::update_, o que não é nem _broadcast_ nem para o próprio MAC, e entrega por porta o que sobra.

Quando o destino é o próprio veículo, _Protocol::send_ põe o MAC do veículo como destino de enlace, e o _gateway_ lê isso como "não vai ao fio": o quadro só vai para as caixas dos irmãos. Esse destino nunca chega à rede. Tudo o que sai do veículo tem destino de enlace _broadcast_, e o analisador das capturas reprova o _make_ se um quadro sair com outro. Em qualquer outro caso ele vai para os irmãos e para o fio, e o _Protocol_ de cada um decide se o quadro é para ele.

_Communicator::send_ continua endereçando sempre _Channel::Address::BROADCAST_, e a aplicação não escolhe destino. O envio dirigido existe no _Protocol_, que é onde as próximas etapas vão se apoiar. A origem de cada mensagem chega ao recebedor em _Message::origin()_.

= Buffer

Quem aceita o _buffer_ libera, e o último a liberar devolve o _slot_ ao _pool_ -- um _buffer_ que ninguém aceita volta direto, no _Protocol::update_. 

Todo quadro sai endereçado à porta lógica de _broadcast_, então a entrega é um _notify_all_: um mesmo _Buffer \*_ pode ir para mais de um _end-point_. Se a posse fosse um _bool_, o primeiro a ler devolveria o _slot_ ao pool com o segundo ainda apontando para ele. O estado do _slot_ é por isso uma contagem de quem o segura (_lib/include/buffer.h_):

-- O _pool_ toma uma referência ao entregar o _slot (take())_;

-- _Concurrent_Observed::deliver_ conta os observadores que casam antes de acordar qualquer um e soma n - 1 (_hold()_). A referência do _pool_ é passada ao primeiro leitor, e é por isso que o _if_ de _Protocol::update_ continua valendo: ninguém aceitou ⇒ a contagem ainda é 1 e o _free_ a zera;

-- Cada leitor libera exatamente uma vez, dentro de _Protocol::receive_, e o último devolve o _slot_, em _NIC::free_.

Na frota da P1 essa contagem nunca passa de um, porque cada processo abre um _end-point_ só. Ela não está ali por precaução: a entrega é um _notify_all_ por desenho, e basta um segundo _end-point_ no mesmo processo para o mesmo _Buffer_ ir para dois leitores. É o que o teste unitário faz, com dois _end-points_ de um dos lados. Na etapa 2 continua assim: um irmão entrega o quadro no processo dele, e cada processo tem o seu _pool_.

= Latência

São duas medições, porque são dois caminhos: entre veículos, pelo fio, e dentro do veículo, pela memória compartilhada. As duas saem automaticamente no fim do _make_, com contagem, mínimo, média, p95, máximo e desvio padrão, e as duas descartam as duas primeiras sequências de cada sensor (_WARMUP_MESSAGES_), que pagam falta de página e cache frio.

== Entre veículos

O sensor de cada veículo publica uma leitura por segundo (_KIND_DATA_), e o ECU de cada veículo responde (_KIND_REPLY_) com o mesmo _seq_, em _ECU::react_. A ida e volta vai da pergunta saindo à resposta chegando, as duas lidas na captura do veículo que perguntou.

O tempo sai da captura, e não do relógio do _guest_, porque ainda não há relógio comum entre as VMs. A captura é feita no _host_, com o _-object filter-dump_ do QEMU, um _pcap_ por veículo. As capturas também não compartilham relógio: o _filter-dump_ carimba o QEMU_CLOCK_VIRTUAL daquela VM somado a um _start_ts_ tirado uma vez com _mktime()_ (net/dump.c). Por isso a pergunta e a resposta saem sempre do mesmo arquivo, onde qualquer deslocamento de época cancela.

A resposta do ECU do próprio veículo fica fora desta conta. Ela chega ao sensor pela memória compartilhada, e no fio só aparece no caminho para os outros veículos. São 5 sensores × 18 sequências × 4 ECUs remotos = 360 amostras.

== Dentro do veículo

Essa ida e volta não passa pelo fio, então a captura não a vê. Quem mede é o próprio sensor: a leitura leva um carimbo do _CLOCK_MONOTONIC_ no _Payload_, o ECU devolve o mesmo carimbo na resposta, e o sensor subtrai do relógio na chegada. Os dois processos estão na mesma VM e leem o mesmo relógio, então a conta vale. Como o carimbo viaja na mensagem, nenhum dado fica compartilhado entre as _threads_ do sensor.

O sensor guarda as amostras em memória e só as imprime (linhas LOCAL) depois que a comunicação terminou, para a impressão não entrar no tempo medido. _tests/run-fleet.sh_ as recolhe dos consoles e _tests/analyze-capture.cpp_ calcula a estatística. São 5 sensores × 18 sequências = 90 amostras.

As duas medidas não são a mesma coisa. A de dentro do veículo vai de aplicação a aplicação e atravessa a pilha inteira nos dois processos, com duas trocas de _thread_ em cada um. A de fora é medida no fio, do lado de quem pergunta, e não inclui a pilha dele.

== Resultados

#align(center)[
  #table(
    columns: 7,
    align: center,
    stroke: 0.5pt,
    inset: 7pt,
    [*Caminho*], [*Amostras*], [*Mínimo*], [*Média*], [*P95*], [*Máximo*], [*Desvio*],
    [entre veículos], [360], [0,738 ms], [2,188 ms], [3,819 ms], [5,606 ms], [0,853 ms],
    [dentro do veículo], [90], [0,073 ms], [0,662 ms], [1,163 ms], [4,316 ms], [0,498 ms],
  )
]

Os números são de uma máquina x86_64 nativa com KVM, o acelerador que _tests/run-fleet.sh_ escolhe sozinho quando a máquina o tem. Na execução desta entrega, o analisador processou 5 capturas e encontrou 6768 avistamentos de quadros; 6528 deles eram do protocolo 0x88b5, todos com destino _FF:FF:FF:FF:FF:FF_ e com origem em _02:00:00:00:00:01_ até _02:00:00:00:00:05_. Isso confirma o que a pilha se propõe a fazer: no fio, toda comunicação do projeto segue em _broadcast_, e cada veículo aparece com o MAC esperado.

Mesmo com esse volume de tráfego, a ida e volta entre veículos ficou com média de 2,188 ms e p95 de 3,819 ms. Dentro do veículo, onde o caminho passa só pela memória compartilhada e pelas filas locais, a média caiu para 0,662 ms e o p95 para 1,163 ms. O máximo interno (4,316 ms) ainda pode passar do p95 de fora em casos isolados, mas a distribuição continua mais concentrada e o custo típico do caminho local é bem menor do que o custo do caminho pelo fio.

#align(center)[
  #figure(
    image("assets/rtt.pdf", width: 85%),
    caption: [RTT entre veículos, amostra por amostra, na execução da tabela acima.],
  )
]

= Execução

Requisitos na máquina: g++, make, qemu-system-x86, cpio, file.

== Comandos do Makefile

-- _make, make test_ e _make all_ criam todo o sistema se ele não existe e então rodam os testes, ou, se o sistema já foi instalado, apenas rodam uma nova instância dos testes e retornam a latência;

-- _make fleet_ cria uma nova instância de testes, mas não retorna a latência;

-- _make latency_ retorna as latências dos últimos testes feitos;

-- _make app_ e _make image_ param antes da frota: o primeiro compila só a aplicação, o segundo monta a imagem que as VMs carregam;

-- _make clean_ apaga os _logs_ dos testes anteriores.

= Testes

- _tests/run-fleet.sh_ é o teste de aceitação: roda a aplicação, e a aplicação só nomeia o _end-point_. São seis blocos de verificação e dez asserções: 

-- Os cinco veículos bootaram o _kernel_ 6.15.5 PREEMPT_RT, desligaram sozinhos e reportaram todos os componentes terminando limpos; 

-- Os 25 componentes subiram; 

-- Cada um deles ouviu todos os 24 outros componentes: os 4 irmãos da própria VM, pela memória compartilhada, e os 20 remotos, que só podem chegar através do _gateway_ do seu veículo e do veículo de origem, porque nenhum componente tem _socket_. É a prova do encaminhamento nos dois sentidos; 

-- Nenhum tem buraco na sequência do que ouviu de cada par; 

-- Em toda mensagem recebida, a porta de origem que a biblioteca entregou é a porta que o remetente escreveu no _payload_, o que confere M = {origin, payload} de ponta a ponta; 

-- Nenhum ficou abaixo do piso de volume; 

-- Os 25 reportaram, e cada sensor imprimiu as idas e voltas medidas dentro do seu veículo, sem as quais o analisador reprova; 

-- Cada um dos 5 veículos alcançou os outros 4 pelo seu próprio _end-point_, que é o requisito da API unificada verificado e não apenas afirmado. 

- _tests/unit-tests.cpp e tests/analyze-capture.cpp_ testam a biblioteca, e por isso nomeiam as camadas — testar uma camada sem instanciá-la não é testá-la. 

-- O teste unitário monta a pilha real, _NIC → Protocol → Communicator_, e troca só a _Engine_, por um barramento que entrega a cada _host_ o que os outros mandaram, que é o que o _socket multicast_ do QEMU faz. O _Local_Bus_ é testado sozinho, com processos de verdade, e a pilha inteira também roda sobre a _Shared_Engine_ real entre dois processos. 

-- O maior deles põe dois _hosts_ no ar, com dois _end-points_ de um dos lados, e roda 128 idas-e-voltas: cada quadro tem de chegar aos dois, cada pergunta tem de ser respondida, e nenhum _slot_ pode ficar retido — quatro _pools_ inteiros passam pelo caminho, então um _buffer _ segurado por rodada mataria a corrida muito antes do fim. 

-- Ao lado dele, testes que só o desenho alcança: o _slot_ devolvido pelo último leitor e não pelo primeiro; 

-- Quadros que ninguém pode ler voltando ao _pool_; 

-- O _pool_ esgotando e sendo acordado pelo _buffer_ que volta, que é o único caminho sem nada a que recorrer, porque a chegada é por borda;

-- Um _socket_ que falha e é contado sem parar a _thread_;

-- O quadro montado, lido de volta do barramento e comparado campo a campo com o que a captura decodifica. 

-- Além disso o teste instancia a NIC real sobre dois transportes menores.

-- Um deles não entrega nada, e serve para o caminho de saída: é assim que _NIC::send(Address,…)_, que faz parte da interface da NIC mas não é usado pelo caminho de dados, chega a ser compilado, já que membro de _template_ que ninguém chama nunca é instanciado, e é assim que os contadores de transmissão são conferidos. 

-- O outro entrega dois quadros e depois reporta _socket_ vazio — um deles com um _EtherType_ que ninguém registrou —, e com ele o caminho de recepção roda de verdade sem _socket_ nenhum: a _thread_ que o_ start()_ cria, o _drain()_ que ela faz, a demultiplexação por _EtherType_ com o quadro que ela tem de recusar, os três contadores de recepção, e o _join_ que o destrutor espera. 

-- A espera do teste é limitada, para um caminho de recepção quebrado reprovar o _make_ em vez de travá-lo. 

-- Entre os dois, os sete contadores de _Statistics_ são lidos e conferidos.

-- A rajada que colapsa num sinal só: uma _Engine_ de teste reproduz a propriedade do _kernel_ que obriga a drenagem — um evento de chegada só levanta notificação se não houver outra pendente. O teste mede as duas metades: um leitor que consome um quadro por acordada fica com o resto da rajada preso e sem notificação para buscá-lo, e a _thread_ de recepção real entrega a rajada inteira. Retirado o laço do _drain_, sete verificações falham;

-- O que é privado ao processo não atravessa um _fork_: o filho incrementa um contador em memória comum e o pai não vê nada, e o mesmo incremento sobre uma região mapeada com MAP_SHARED atravessa. É a diferença que decide qual primitiva de sincronização serve para quê, demonstrada em vez de afirmada;

-- Oito _threads_ da aplicação enviando pelo mesmo _end-point_, que é o que um componente já faz ao publicar numa _thread_ e responder noutra: todas as mensagens saem, nenhuma sai corrompida, e os contadores da NIC fecham com o total enviado;

-- O limite dos observadores: os dois pares Observer x Observed recebem um observador a mais do que cabem e recusam o excedente em vez de descartá-lo em silêncio, que é o caso de limite do desenho;

- Os testes da etapa 2, todos com processos criados por _fork_ quando envolvem o barramento. Cada filho responde pelo código de saída, e um _alarm()_ em cada processo, pai incluído, derruba quem ficaria esperando para sempre, para um barramento quebrado reprovar o _make_ em vez de travá-lo:

-- _the_local_bus_carries_frames_between_processes_: um processo escreve _CAPACITY_ quadros e dois outros acordam para cada um e os recebem inteiros e em ordem. Depois que todos saem, o semáforo e o segmento não existem mais;

-- _a_full_mailbox_only_costs_its_own_reader_: dois leitores, um parado e um ativo. A caixa do parado aceita _CAPACITY_ quadros e recusa o seguinte, na hora e com _false_, mas o leitor ativo recebe esse mesmo quadro. É o que distingue uma caixa por leitor de um anel só: com um anel só, o parado seguraria o ativo. Solto, o parado encontra exatamente o que coube, em ordem;

-- _producers_in_parallel_do_not_corrupt_a_mailbox_: quatro processos escrevem ao mesmo tempo na mesma caixa, quadros de 1400 _bytes_ para alargar a janela da corrida, e todos chegam inteiros e em ordem por produtor;

-- _a_burst_on_a_real_socket_raises_one_sigio_: o _kernel_ de verdade, num par de _sockets_ em O_ASYNC. Com o SIGIO bloqueado durante uma rajada de 100 datagramas, chega um sinal só; espaçados, chegam 100. É a premissa da drenagem, demonstrada em vez de citada;

-- _a_mailbox_under_load_refuses_without_blocking_or_corrupting_: três processos inundam um leitor vivo e mais lento que eles. Há recusas, ninguém espera, e o que chega está inteiro, na ordem de cada remetente e sem repetição;

-- _processes_that_start_together_find_one_bus_: cinco processos criam o barramento no mesmo instante, sem ninguém tê-lo criado antes. Só um ganha o semáforo com _IPC_EXCL_, e cada um ouve os outros quatro, o que prova que ficaram todos no mesmo segmento;

-- _a_mailbox_nobody_holds_is_skipped_: a caixa de quem saiu, ou que nunca foi entregue, não recebe quadros, senão ela encheria e todo envio viraria recusa;

-- _a_bus_takes_at_most_its_members_: o barramento recusa, com erro, um membro além dos que cabem, e some com o último a sair;

-- _an_address_reaches_exactly_what_it_names_: três _hosts_, o segundo ouvindo em duas portas, e um envio para cada forma de endereço que sai do veículo ou fica nele. O _unicast_ e o envio para todo um outro veículo chegam só a ele, e saem com destino de enlace _broadcast_; os dois envios para o próprio veículo saem com o MAC próprio e nenhum outro veículo os entrega; o _multicast_ por porta chega àquela porta em todos os veículos e não chega à outra. A entrega aos irmãos, na mesma VM, é dos testes do barramento, porque irmãos são processos. Cada caixa de entrada é FIFO, então a ordem em que o receptor viu as mensagens mostra o que chegou e o que não chegou, sem esperar por algo que não deveria vir;

-- _the_whole_stack_runs_over_shared_memory_between_processes_: dois processos, cada um com NIC, _Protocol_ e _Communicator_ sobre a _Shared_Engine_ real, trocam pergunta e resposta, e a resposta chega com a porta de quem respondeu. É o caminho entre dois componentes de um veículo, inteiro e sem _socket_;

-- _the_gateway_keeps_local_frames_in_and_carries_the_rest_: o _gateway_ sobre um fio de teste. Um componente manda um quadro para o próprio veículo e depois um _broadcast_: só o _broadcast_ chega ao fio, e como a caixa é FIFO, quando ele chega o quadro local já foi tratado. Depois um quadro vem do fio e tem de chegar ao componente;

-- _the_gateway_drains_a_burst_behind_one_notification_: dezesseis quadros chegam do fio atrás de um único aviso, como uma rajada atrás de um único SIGIO, e os dezesseis chegam ao componente;

-- _a_vehicle_talks_inside_and_out_through_its_gateway_: um veículo inteiro, com dois componentes sobre a _Shared_Engine_ real e o _gateway_. O quadro para o próprio veículo chega ao irmão e não sai; o quadro para outro veículo sai e não é entregue aqui; o _broadcast_ faz as duas coisas; e o quadro que vem de fora chega com o veículo que o mandou como origem;

-- _a_signal_while_joining_does_not_break_the_join_: um processo bloqueado entrando no barramento leva um sinal e entra mesmo assim;

-- _a_header_claiming_more_than_arrived_is_cut_to_what_did_: um cabeçalho que anuncia mais _payload_ do que o quadro trouxe é recortado ao que chegou;

-- _a_received_message_reports_its_origin_: a mensagem recebida traz o MAC e a porta de quem a enviou.

- Todos foram verificados por mutação: invertida a decisão que o teste defende, ele falha. Um teste que passa com o código quebrado não prova nada. As mutações feitas na etapa 2:

#align(center)[
  #table(
    columns: 2,
    align: left,
    stroke: 0.5pt,
    inset: 7pt,
    [*Mutação*], [*O que falha*],
    [semáforos das caixas com _pshared_ 0], [os leitores nunca acordam],
    [produtor sem o _lock_ da caixa], [quadros perdidos na corrida],
    [caixa cheia devolvendo _true_], [a recusa deixa de ser vista],
    [caixa cheia esperando vaga], [o _alarm()_ derruba o teste em vez de ele travar],
    [semáforo de entrada sem _IPC_EXCL_], [os processos que começam juntos não acham um barramento só],
    [produtor escrevendo em caixa sem dono], [envios recusados sem ninguém parado],
    [sem limite de membros], [o membro a mais não é recusado],
    [_gateway_ mandando tudo ao fio], [o quadro local sai do veículo],
    [_gateway_ sem entregar o que vem do fio], [o componente nunca recebe o quadro de fora],
    [_Shared_Engine::send_ sem escrever no barramento], [a resposta nunca chega à pilha do outro processo],
    [_gateway_ lendo um quadro por acordada], [a rajada fica presa no fio],
    [entrada no barramento sem repetir o _semop_ interrompido], [o processo desiste de entrar],
    [_Protocol::receive_ sem recortar ao que chegou], [a mensagem sai com o tamanho do cabeçalho],
    [sob carga, escrita esperando vaga], [dois remetentes esperam, cada um, a caixa do outro, e travam],
    [sob carga, recusa escondida], [o marcador final de um remetente se perde],
    [sob carga, produtor sem _lock_], [quadros chegam corrompidos],
    [_Protocol::update_ sem filtrar o veículo], [o _unicast_ e o quadro local chegam a quem não devem],
    [quadro local com destino de enlace _broadcast_], [o quadro local iria ao fio],
  )
]

- Retirado o laço do _drain_, sete verificações do teste da rajada falham, como na etapa 1;

-- O analisador lê o formato de fio pelas mesmas declarações que o escrevem (_\#include "app/component.h"_), para não existir uma segunda cópia do layout que possa divergir.


= Limites conhecidos

- Dois _Protocol_ do mesmo tipo no mesmo processo colidiriam. O teste geral contorna isso fazendo com  que os dois _hosts_ usem _Engine_ de tipos diferentes, logo _Protocol_ de tipos diferentes, cada um com os seus estáticos.

- Não há barreira explícita de prontidão antes de o emissor transmitir. As cinco VMs sobem juntas e ninguém espera ninguém, por isso o teste separa as duas coisas:_ scarcest_ é o piso tolerante (a defasagem custa leituras iniciais) e_ gaps _é a metade exata — e a mesma leitura vale para o intervalo entre a pilha existir e a aplicação abrir o seu _end-point_, em que um quadro para uma porta ainda não registrada volta ao pool.

- _Vehicle_ abre _end-point_ e sobe o _gateway_, com ordem obrigatória. A pilha e o _gateway_ só podem nascer depois do _fork_: montados antes, cada filho herdaria o _socket_ do _gateway_, o dono que o _kernel_ guarda para o SIGIO dele, a sua entrada no barramento e o _once_flag_ que diz que a _thread_ de recepção já subiu, e o _fork_ não copia _thread_ nenhuma. Os quadros que um componente manda antes de o _gateway_ entrar no barramento não saem da VM; a frota tolera isso como tolera a diferença de _boot_ entre as VMs. 

- _Pool_ esgotado é tratado pela divisão que o _Traits_ nomeia: _SEND_BUFFERS_ e _RECEIVE_BUFFERS_ são duas metades de verdade, e cada caminho tira só da sua. Isso é o que garante que uma rajada de chegadas não deixe quem envia sem _buffer_ — os dois lados esgotam de formas diferentes: sem _buffer_ na recepção o quadro fica no _socket_ e nada é perdido, e _NIC::free_ acorda a _thread_ quando um volta, porque a notificação é _edge-triggered_; sem _buffer_ no envio, _Protocol::send_ devolve -1 e a leitura não vai ao fio. 

- O _gateway_ é o único caminho do veículo para fora. Se o processo do veículo morrer, os componentes continuam falando entre si, mas o veículo fica isolado dos outros.


- O _gateway_ trabalha no enlace e só lê o destino de enlace. Um quadro do fio endereçado a outro veículo entra nas caixas de todos os componentes, que o descartam no _Protocol_.

- Cada caixa do barramento é entregue uma vez só, então um barramento aceita _MEMBERS_ entradas enquanto existir. Um processo que tenta entrar no instante em que o último sai recebe erro, porque o semáforo foi removido; o seguinte cria um barramento novo.

- O ponteiro que o tratador de SIGIO usa e a disposição do próprio SIGIO são do processo, então cabe uma _Engine_ por processo. Só o processo do veículo tem uma, a do _gateway_.

- A ligação estática precisa nomear um símbolo do _libpthread_. Antes da _glibc  2.34_ o _libpthread_ é um arquivo separado, e um link estático só traz os objetos para os quais enxerga referência: o resto do suporte a _threads_ fica como símbolo fraco valendo zero, e o programa morre saltando para o endereço zero na primeira vez que usa um. Apareceu com g++ 9 sobre _glibc 2.31_, nos seis processos de uma VM, sempre no encerramento. O -Wl,-u,_pthread_join_ do _Makefile_ é o que resolve.

= Referências

-  O projeto foi realizado baseado na documentação disponibilizada, principalmente a "Proposta de Projetos" e "Precompiled x86 and Practical Class 1 Guide". 

- Para revisão e documentação de código foi usado o Claude Code v2.1.245 modelo Opus 5.