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

A segunda etapa estende essa mesma API para a comunicação entre os componentes de um mesmo veículo, isto é, entre processos de uma mesma VM. Essa comunicação interna passa a usar memória compartilhada num modelo produtor-consumidor, com toda a diferenciação entre os dois meios -- o _raw socket_ entre VMs e a memória compartilhada dentro da VM -- confinada à classe _Engine_. Além disso, as mensagens passam a carregar sua origem, no formato M = {origin, payload}, para que possam ser respondidas.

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
- _Raw socket Ethernet_ confinado na _Engine_: toda chamada de AF_PACKET, _sendto_ e _recvfrom_ do projeto está em lib/source/engine.cpp;
- Mensagem M = {.\*} é um array de _bytes_: criado como um array opaco de _bytes_ em _class Message_ de _lib/include/message.h_;
- Identificação dos atores da comunicação: ver o tópico 8. Endereçamento deste documento.
- Cálculo de latência automatizado ao fim do make: o alvo _test_ do _Makefile_ termina rodando o analisador sobre as capturas que a frota acabou de produzir;
- Comunicação intra-VM confinada à _Engine_: a segunda _Engine_ usa memória compartilhada System V num modelo produtor-consumidor, e todo o seu código está em _lib/source/engine.cpp_, sem tocar nas camadas acima;
- Mensagem M = {origin, payload}: além do _payload_ opaco, a mensagem carrega a origem lógica {MAC, porta}, carimbada pela biblioteca na recepção em _Communicator::receive_, para que possa ser respondida;
- Endereçamento lógico completo: _Protocol::Address = {Physical_Address, Port}_ já suporta um destino específico, e _Communicator_ expõe tanto o _broadcast_ quanto o envio a um endereço; o barramento local filtra por endereço físico para não vazar um _unicast_ de outra VM.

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
  
NIC\<Engine>                      

_endereços Ethernet, pool de buffers, demultiplexação_

  │
  
Engine                           

_raw socket AF_PACKET + notificação assíncrona (SIGIO)_

  │
  
kernel do guest
]

_Engine_ isola a _syscall_, por isso NIC é template _\<typename Engine>_ e herda _private Engine_. É também a única parte da biblioteca amarrada ao sistema operacional: AF_PACKET e _\<linux/if_packet.h>_ só existem em _lib/source/engine.cpp_ e _lib/include/engine.h_. Acima dela não há nada específico de SO nem de arquitetura — _grep_ por _as_m_, _\__x86_, _\__amd64_ ou _\#ifdef_ ARCH em _lib/_ devolve zero, e todo campo de fio passa por _htons/ntohs/htonl_. Na etapa 2 é também onde vivem os dois meios de transporte -- o _raw socket_ entre VMs e a memória compartilhada dentro da VM --, sem que nenhuma camada acima perceba a diferença.

NIC apresenta a _Engine_ como uma interface _Ethernet_: aloca do _pool_, escreve o cabeçalho de enlace, envia e demultiplexa o que chega pelo _ethertype_, notificando quem se registrou para aquele número.

_Protocol_ troca MAC por endereço lógico e demultiplexa por porta, notificando o _end-point_ registrado.

_Communicator_ é o _end-point_ que a aplicação vê. Bloqueia num semáforo até chegar mensagem para ele, sem _rendez-vous_ com quem envia.

Nenhum arquivo em _app/_ nomeia NIC, _Protocol, Engine, Buffer, Observer, Observed, Statistics, Channel_ ou _Ethernet_. A aplicação usa _Endpoint, Message, Address, Port, channel()_ e local(), todos vindos de um único _header, lib/include/stack.h_. O que ocorre é que _app/_ inclui _stack.h_, que por sua vez inclui _nic.h_ e _protocol.h_, já que _Communicator\<Channel>_ é template sobre o canal, e instanciá-lo exige o tipo completo.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  == Diagrama de Classes
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-fachada.png", width: 100%, height: 86%, fit: "contain"),
      caption: [A fachada: o que a aplicação enxerga. #raw("app/") só nomeia #raw("Endpoint"), #raw("Message"), #raw("Address"), #raw("Port"), #raw("channel()") e #raw("local()"), todos vindos de #raw("lib/include/stack.h").],
    )
  ]
]

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  #align(center + horizon)[
    #figure(
      image("assets/diagrama-de-classes-pilha.png", width: 100%, height: 86%, fit: "contain"),
      caption: [As camadas da biblioteca e os dois pares Observer × Observed. A sincronização é toda entre threads de um mesmo processo: #raw("std::mutex") e o #raw("Semaphore") da especificação, nenhum #raw("std::atomic").],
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

-- _sendto_ é feito sobre o AF_PACKET e o _frame_ vai ao fio como está, em _Engine::send_;

-- O _buffer_ volta ao _pool_, ainda dentro de _Protocol::send_;

-- Nenhuma cópia de _payload_ é feita por camada. O mesmo _Buffer_ que a NIC alocou é o que carrega a mensagem.

== Entrada assíncrona, sem rendez-vous

-- O quadro chega, o _ethertype_ é o nosso, então o_ kernel_ o entrega ao nosso _socket: kernel do guest_;

-- O _socket_ está em O_ASYNC com dono definido por `fcntl(F_SETOWN, getpid())`, então o _kernel_ levanta SIGIO: _kernel do guest_;

-- O _handler_ faz _sem_post_ e nada além disso: salva e restaura _errno_, dá um V no semáforo de chegada e volta, sem ler variável nenhuma. O semáforo tem duração estática e é alcançado direto, por isso não há ponteiro a validar;

-- A _thread_ de recepção da NIC acorda do _wait_event()_ e drena todos os quadros pendentes, em _NIC::receive_loop_;

-- O quadro do próprio MAC é descartado no ponto mais barato possível, dentro de _Engine::receive_;

-- _Observed::notify(ethertype, buf)_ notifica o par condicional, síncrono, ao fim de _NIC::drain_;

-- _Protocol::update_ lê a porta de destino e notifica o _end-point_;

-- _Concurrent_Observer::update_ enfileira o _buffer_ e dá V no semáforo;

-- A _thread_ da aplicação, bloqueada em_ updated()_, acorda com o _buffer_ na mão, dentro de _Communicator::receive_.

#page(flipped: true, margin: (x: 1.2cm, y: 1.4cm))[
  == Diagramas de Sequência
  === Envio de Mensagem
  #align(center + horizon)[
    #figure(
      image("assets/sequencia-envio-de-mensagem.png", width: 100%, height: 86%, fit: "contain"),
      caption: [Envio. Um único #raw("Buffer") do pool atravessa a pilha inteira: nenhuma camada copia o payload.],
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
      image("assets/sequencia-subida-e-descida-da-pilha.png", width: 100%, height: 86%, fit: "contain"),
      caption: [Construção e destruição da pilha. A ordem é o que impede a thread de recepção de alcançar uma camada que ainda não existe, ou que já deixou de existir.],
    )
  ]
]

= Comunicação Intra-VM

Na etapa 2, a mesma _Engine_ passa a oferecer dois meios: o _raw socket_ que já ligava as VMs entre si, e um barramento de memória compartilhada que liga os processos de uma mesma VM. A escolha do meio não sobe na pilha — _NIC_, _Protocol_ e _Communicator_ seguem os mesmos —, ela fica inteira dentro da _Engine_.

== Modelo produtor-consumidor

O barramento é um segmento de memória compartilhada System V (_shmget_ e _shmat_), com uma caixa de correio por processo participante. Cada caixa é um _ring buffer_ limitado, protegido por três semáforos POSIX com _pshared_ um: _free_ conta os _slots_ vazios, _used_ conta os cheios e _lock_ garante exclusão no par cabeça/cauda. Ao enviar, um processo produz uma cópia do quadro na caixa de cada outro participante vivo; ao receber, consome apenas da sua própria caixa. É o produtor-consumidor clássico -- um consumidor por fila, vários produtores.

Os semáforos das caixas são POSIX, e não System V (_semget_ e _semop_), por um motivo que vem da recepção assíncrona: _semop_ não pode ser chamado de dentro de um tratador de sinal, e o SIGIO da _Engine_ precisa dar _sem_post_ na chegada. Os semáforos POSIX _pshared_ vivem dentro do próprio segmento compartilhado e podem ser tocados por qualquer processo, então servem às caixas e ao tratador ao mesmo tempo.

== Endereçamento físico no barramento

Como os processos de uma VM compartilham o MAC do veículo, o barramento só entrega localmente um quadro cujo destino seja o _broadcast_ ou o próprio MAC da VM. Um _unicast_ endereçado a outra VM não vaza para as caixas locais, o que mantém o endereçamento lógico coerente quando a mensagem não é _broadcast_.

== Configuração via Traits

A chave do segmento, o número de participantes e a capacidade de cada caixa ficam em _Traits\<Engine>_ — _LOCAL_KEY_, _LOCAL_PARTICIPANTS_ e _LOCAL_CAPACITY_ —, do mesmo modo que a interface e o _ethertype_ já ficavam. Variar a capacidade muda quanto o barramento tolera de rajada antes de descartar um quadro, como um enlace com perdas faria.

= Paralelismo

- Escopo da sincronização: cada componente é um processo POSIX, e dentro dele correm três _threads_ — a de recepção da NIC e as duas da aplicação, que publicam e respondem. Toda a sincronização da biblioteca é entre _threads_ de um mesmo espaço de endereçamento, e é por isso que ela é feita com o semáforo da especificação, cujo _sem_init_ recebe _pshared_ zero, o valor que significa compartilhado entre as _threads_ de um processo. Nenhuma variável é compartilhada entre processos: cada componente tem o seu _socket_, o seu conjunto de _buffers_ e os seus contadores, e o meio entre componentes é o barramento _Ethernet_, nunca a memória. Compartilhar memória entre processos exigiria mapear as mesmas páginas nos dois espaços de endereçamento, o que é assunto da etapa seguinte;

- O _Semaphore_ existe por um motivo que vem antes da exclusão mútua: _sem_post_ é a única primitiva de sincronização que pode ser chamada de dentro de um tratador de sinal, e é ela que permite ao tratador de SIGIO entregar a chegada à _thread_ de recepção. Onde não há sinal envolvido, _std::mutex_ com _lock_guard_ dá a mesma exclusão liberando na saída do escopo;

- Sinal, não uma_ thread _bloqueada em_ recvfrom_: com o uso de O_ASYNC + SIGIO, quem acorda o processo é a interrupção, não um _poll_;
- O _handler_ só faz _sem_post_: Notificar o observador toma _std::mutex_ nos dois pares Observer x Observed, e alocar _buffer_ toma o do _pool_ da NIC — logo a notificação não pode rodar no _handler_. Quando o _handler_ acorda, a _thread_ de recepção trabalha;

- Drenagem do _socket_: a chegada é notificada por sinal, e sinal padrão não enfileira — um SIGIO levantado enquanto outro ainda está pendente é descartado, e o _kernel_ não guarda quantos se perderam. Uma rajada de quadros portanto acorda a _thread_ de recepção uma vez só; medimos 512 quadros entregues sobre um único sinal, em um par de _sockets_ AF_PACKET reais. Por isso a _thread_ não lê um quadro por acordada: ela drena o _socket_ até esvaziá-lo em _NIC::drain_, o que de quebra reduz o número de entradas no tratador. A alternativa de fazer os eventos de E/S enfileirarem, pedindo ao _kernel_ um sinal de tempo real em vez de SIGIO, foi medida e descartada: ela funciona enquanto a fila do processo não satura, mas ao saturar o _kernel_ volta a entregar SIGIO, de modo que a drenagem continuaria necessária de qualquer forma, e passaria a haver uma entrada no tratador por quadro no lugar de uma por rajada;

- Encerramento sem _sleep_ e sem matar processo: _Communicator::stop()_ primeiro desanexa do protocolo — nada mais é entregue — e só então libera o leitor com um V a mais. O que já estava enfileirado ainda é drenado, e nenhum _buffer_ fica preso num _end-point_ que parou de ler. Não há um único _sleep_ no projeto; o único bloqueio temporal é o _clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, …)_ do período de publicação, que é deadline absoluto e não sincroniza nada.

- Ordem de desmontagem: a fachada para a _thread_ de recepção antes que qualquer parte da pilha comece a ser destruída, no destrutor da _Stack_ em _lib/source/stack.cpp_, e é a contrapartida exata de só iniciá-la depois que tudo existe. Sem isso, o destrutor do canal roda enquanto a _thread_ ainda drena, e uma notificação alcança um _Protocol_ cuja tabela de métodos virtuais o destrutor da classe derivada já reescreveu. O _NIC::stop()_ que faz isso é simétrico ao _start()_ e é idempotente, de modo que o destrutor da NIC continua funcionando sozinho para quem monta a pilha à mão.

= Endereçamento

// == Protocol::Address = {Physical_Address, Port}

A interface é uma só e está nomeada em _Traits\<Engine>::INTERFACE_, que é o mecanismo de configuração do próprio esboço dele; e o endereço que o _Protocol_ usa não é o MAC sozinho, é MAC + porta.

-- A metade física é o MAC da _Ethernet_, que vem de SIOCGIFHWADDR sobre a interface nomeada em _Traits\<Engine>::INTERFACE_;
-- A porta é o papel do componente — _Role 1..5_, no _enum Role_ de _app/component.h_, igual em todos os veículos. Qualquer veículo forma o endereço de qualquer componente de qualquer outro sem consultar ninguém.

PORT_ANY (0xFFFF) é _broadcast_ lógico. _Communicator::send_ endereça por padrão _Channel::Address::BROADCAST = {FF:FF:FF:FF:FF:FF, PORT_ANY}_. Quem deve agir sobre a mensagem é decidido acima — o _Payload_ carrega _vehicle, origin_ e _port_, no _struct Payload_ —, nunca pela rede.

Na etapa 2, além do _broadcast_, o endereçamento a um destino específico -- que sempre existiu em _Protocol::Address = {Physical_Address, Port}_ -- passa a ser alcançável por uma sobrecarga de _Communicator::send_ que recebe o endereço de destino. E a origem deixa de depender só do _Payload_ da aplicação: a mensagem carrega _origin = {MAC, porta}_, carimbada pela biblioteca na recepção em _Communicator::receive_, para que o recebedor consiga responder.

= Buffer

Quem aceita o _buffer_ libera, e o último a liberar devolve o _slot_ ao _pool_ -- um _buffer_ que ninguém aceita volta direto, no _Protocol::update_. 

Todo quadro sai endereçado à porta lógica de _broadcast_, então a entrega é um _notify_all_: um mesmo _Buffer \*_ pode ir para mais de um _end-point_. Se a posse fosse um _bool_, o primeiro a ler devolveria o _slot_ ao pool com o segundo ainda apontando para ele. O estado do _slot_ é por isso uma contagem de quem o segura (_lib/include/buffer.h_):

-- O _pool_ toma uma referência ao entregar o _slot (take())_;

-- _Concurrent_Observed::deliver_ conta os observadores que casam antes de acordar qualquer um e soma n - 1 (_hold()_). A referência do _pool_ é passada ao primeiro leitor, e é por isso que o _if_ dele continua valendo palavra por palavra: ninguém aceitou ⇒ a contagem ainda é 1 e o _free_ dele a zera;

-- Cada leitor libera exatamente uma vez, dentro de _Protocol::receive_, e o último devolve o _slot_, em _NIC::free_.

Na frota da P1 essa contagem nunca passa de um, porque cada processo abre um _end-point_ só. Ela não está ali por precaução: a entrega é um _notify_all_ por desenho, e basta um segundo _end-point_ no mesmo processo para o mesmo _Buffer_ ir para dois leitores. É o que o teste unitário faz, com dois _end-points_ de um dos lados, e é o que a etapa 2 torna rotina quando os componentes de uma VM passam a conversar entre si.

= Latência

A medição de latência é feita por _log_ na saída do _make_ a partir do Round-Trip Time (RTT), que considera o tempo inicial de envio do sinal e o tempo final de recebimento da confirmação.

== Cenário

 - O sensor de cada veículo publica uma leitura (_kind = KIND_DATA, seq_);

 - Os ECUs respondem com _kind_ = KIND_REPLY carregando o mesmo _seq_ e o veículo de origem, em _ECU::react_ -- os quatro remotos pela rede e, na etapa 2, também o da própria VM pela memória compartilhada;

 - A análise pareia os dois e reporta a ida-e-volta.

== Estrutura

 - Na etapa 2, cada leitura pós-aquecimento de um sensor é respondida por até cinco ECUs: os quatro remotos, pela rede, e o da própria VM, pela memória compartilhada. São 5 sensores × 18 sequências × 5 ECUs = 450 pares no máximo; esta execução registrou 440. As trocas locais são as de menor latência -- o mínimo de 0,042 ms é uma delas.
 
 - Cada sensor publica 20 sequências, e as duas primeiras são de aquecimento, descartadas — é o _WARMUP_MESSAGES_ de _tests/analyze-capture.cpp_. O intervalo medido vai da sequência 2 à 19, que são as 18 acima;

 - Nenhuma camada da biblioteca imprime — _grep_ por _printf/cout/fprintf_ em _lib/_ devolve zero. Na aplicação, READY sai em t≈0, DONE em t≈20 s e RESULT depois do _join_.

== Medição

O tempo sai da captura, não do relógio do _guest_. Não existe relógio comum entre as VMs, e comparar dois _timestamps_ de _guests_ diferentes não mede nada. 

A captura é feita no_ host_, fora de todas as VMs, com o _-object filter-dump_ do próprio QEMU e um _pcap_ por veículo.

As cinco capturas não compartilham relógio: o _filter-dump_ carimba o QEMU_CLOCK_VIRTUAL daquela VM somado a um _start_ts_ obtido uma vez com_ mktime()_, em segundos inteiros (net/dump.c, QEMU 8.2.2). Cada captura tem época própria. Por isso a ida-e-volta de um veículo é medida inteiramente dentro da captura dele — a pergunta saindo e as respostas chegando —, onde o relógio é um só e qualquer deslocamento de época cancela.

Por fim, são processadas as latências e reportadas a mínima, a média, a máxima e o desvio padrão. A seguir estão alguns resultados obtidos nos testes.

#align(center)[
  #table(
    columns: 6,
    align: center,
    stroke: 0.5pt,
    inset: 7pt,

    [*Amostras*], [*Mínimo*], [*Média*], [*P95*], [*Máximo*], [*Desvio padrão*],
    [440], [0.042 ms], [2.301 ms], [4.932 ms], [7.184 ms], [1.473 ms],
  )
]

Os números saíram de uma máquina x86_64 nativa com KVM: um Dell 0VY5V4 (A00) com Intel Core i3-1215U (12ª geração) e 7,45 GiB de memória, rodando Pop!\_OS 24.04 LTS sobre o _kernel_ 6.18.7-76061807-generic, com _qemu-system-x86_64_ 8.2.2 -- a mesma versão cujo _net/dump.c_ define o carimbo descrito acima. Registrar a máquina importa porque a latência é do par máquina + acelerador, não da biblioteca sozinha.

O acelerador não precisa ser escolhido à mão: antes de subir a frota, _tests/run-fleet.sh_ sobe uma VM com _accel=kvm_ e a encerra na hora, usando KVM só se essa tentativa funcionar. Testar de verdade, em vez de olhar apenas _/dev/kvm_, é proposital: o dispositivo pode estar legível sem que a virtualização esteja disponível por baixo -- numa VM sem _nesting_, num contêiner ou no WSL2 --, e aí a frota pediria _-cpu host_, que exige KVM, e as cinco máquinas morreriam juntas. O acelerador em uso é impresso junto da frota, porque um número de latência sem ele não diz nada.

Com KVM, a latência fica confinada por volta dos 2 ms, bem abaixo do alvo de 10 ms. A distribuição das 440 amostras está abaixo.

#align(center)[
  #figure(
    image("assets/rtt_kvm.pdf", width: 85%),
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

-- Cada um deles ouviu todos os 24 outros componentes: os 20 remotos, que chegam pelo _socket_, e os 4 irmãos da própria VM, que chegam pela memória compartilhada; 

-- Nenhum tem buraco na sequência do que ouviu de cada par; 

-- Nenhum ficou abaixo do piso de volume; 

-- Os 25 reportaram; 

-- Cada um dos 5 veículos alcançou os outros 4 pelo seu próprio _end-point_, que é o requisito da API unificada verificado e não apenas afirmado. 

- _tests/unit-tests.cpp e tests/analyze-capture.cpp_ testam a biblioteca, e por isso nomeiam as camadas — testar uma camada sem instanciá-la não é testá-la. 

-- Nenhuma camada da biblioteca tem duplo: o teste unitário monta a pilha real — _Engine → NIC → Protocol → Communicator_ — e substitui só o fio, por um barramento que entrega a cada _host_ o que os outros mandaram, que é o que o _socket multicast_ do QEMU faz. 

-- O maior deles põe dois _hosts_ no ar, com dois _end-points_ de um dos lados, e roda 128 idas-e-voltas: cada quadro tem de chegar aos dois, cada pergunta tem de ser respondida, e nenhum _slot_ pode ficar retido — quatro _pools_ inteiros passam pelo caminho, então um _buffer _ segurado por rodada mataria a corrida muito antes do fim. 

-- Ao lado dele, testes que só o desenho alcança: o _slot_ devolvido pelo último leitor e não pelo primeiro; 

-- Quadros que ninguém pode ler voltando ao _pool_; 

-- O _pool_ esgotando e sendo acordado pelo _buffer_ que volta, que é o único caminho sem nada a que recorrer, porque a chegada é por borda;

-- Um _socket_ que falha e é contado sem parar a _thread_;

-- O quadro montado, lido de volta do barramento e comparado campo a campo com o que a captura decodifica. 

-- Além disso o teste instancia a NIC real sobre dois transportes menores.

-- Um deles não entrega nada, e serve para o caminho de saída: é assim que _NIC::send(Address,…)_ — declarado por ele e não usado pelo caminho de dados — chega a ser compilado, já que membro de _template_ que ninguém chama nunca é instanciado, e é assim que os contadores de transmissão são conferidos. 

-- O outro entrega dois quadros e depois reporta _socket_ vazio — um deles com um _EtherType_ que ninguém registrou —, e com ele o caminho de recepção roda de verdade sem _socket_ nenhum: a _thread_ que o_ start()_ cria, o _drain()_ que ela faz, a demultiplexação por _EtherType_ com o quadro que ela tem de recusar, os três contadores de recepção, e o _join_ que o destrutor espera. 

-- A espera do teste é limitada, para um caminho de recepção quebrado reprovar o _make_ em vez de travá-lo. 

-- Entre os dois, os sete contadores de _Statistics_ são lidos e conferidos.

-- A rajada que colapsa num sinal só: uma _Engine_ de teste reproduz a propriedade do _kernel_ que obriga a drenagem — um evento de chegada só levanta notificação se não houver outra pendente. O teste mede as duas metades: um leitor que consome um quadro por acordada fica com o resto da rajada preso e sem notificação para buscá-lo, e a _thread_ de recepção real entrega a rajada inteira. Retirado o laço do _drain_, sete verificações falham;

-- O que é privado ao processo não atravessa um _fork_: o filho incrementa um contador em memória comum e o pai não vê nada, e o mesmo incremento sobre uma região mapeada com MAP_SHARED atravessa. É a diferença que decide qual primitiva de sincronização serve para quê, demonstrada em vez de afirmada;

-- Oito _threads_ da aplicação enviando pelo mesmo _end-point_, que é o que um componente já faz ao publicar numa _thread_ e responder noutra: todas as mensagens saem, nenhuma sai corrompida, e os contadores da NIC fecham com o total enviado;

-- O limite dos observadores: os dois pares Observer x Observed recebem um observador a mais do que cabem e recusam o excedente em vez de descartá-lo em silêncio, que é o caso de limite do desenho;

-- Cada um dos quatro foi verificado por mutação: invertida a decisão de desenho que o teste defende, ele falha. Um teste que passa com o código quebrado não prova nada;

-- O analisador lê o formato de fio pelas mesmas declarações que o escrevem (_\#include "app/component.h"_), para não existir uma segunda cópia do layout que possa divergir.


= Limites conhecidos

- Dois _Protocol_ do mesmo tipo no mesmo processo colidiriam. O teste geral contorna isso fazendo com  que os dois _hosts_ usem _Engine_ de tipos diferentes, logo _Protocol_ de tipos diferentes, cada um com os seus estáticos.

- Não há barreira explícita de prontidão antes de o emissor transmitir. As cinco VMs sobem juntas e ninguém espera ninguém, por isso o teste separa as duas coisas:_ scarcest_ é o piso tolerante (a defasagem custa leituras iniciais) e_ gaps _é a metade exata — e a mesma leitura vale para o intervalo entre a pilha existir e a aplicação abrir o seu _end-point_, em que um quadro para uma porta ainda não registrada volta ao pool.

- _Vehicle_ abre _end-point_, com ordem obrigatória. Ele é um agente como qualquer outro e usa o mesmo _Endpoint_, mas a pilha só pode nascer depois do _fork_: montada antes, cada filho herdaria o _socket_ deste processo, o dono que o _kernel _ guarda para o SIGIO daquele _socket_ — que continuaria sendo o PID do pai — e o _once_flag_ que diz que a _thread_ de recepção já subiu, de modo que nenhum filho subiria a sua. 

- _Pool_ esgotado é tratado pela divisão que o _Traits_ nomeia: _SEND_BUFFERS_ e _RECEIVE_BUFFERS_ são duas metades de verdade, e cada caminho tira só da sua. Isso é o que garante que uma rajada de chegadas não deixe quem envia sem _buffer_ — os dois lados esgotam de formas diferentes: sem _buffer_ na recepção o quadro fica no _socket_ e nada é perdido, e _NIC::free_ acorda a _thread_ quando um volta, porque a notificação é _edge-triggered_; sem _buffer_ no envio, _Protocol::send_ devolve -1 e a leitura não vai ao fio. 

- Cada VM abre seis _raw sockets_ AF_PACKET: um por componente mais o do veículo, já que a pilha nasce depois do _fork_ e cada processo monta a sua. Um _gateway_ por VM -- um só processo com a _Engine_ de _raw socket_, e os irmãos falando por outro meio -- gastaria um. A etapa 2 acrescenta esse outro meio: a memória compartilhada dentro da _Engine_ (*"toda a diferenciação deve ser confinada à classe Engine"*). Com ela os irmãos de uma VM já conversam sem ir ao fio, e um _gateway_ por VM passa a ser possível sem duplicar a pilha. Confinar a syscall na _Engine_ desde a P1 é o que deixou essa mudança restrita a uma camada.
- A ligação estática precisa nomear um símbolo do _libpthread_. Antes da _glibc  2.34_ o _libpthread_ é um arquivo separado, e um link estático só traz os objetos para os quais enxerga referência: o resto do suporte a _threads_ fica como símbolo fraco valendo zero, e o programa morre saltando para o endereço zero na primeira vez que usa um. Apareceu com g++ 9 sobre _glibc 2.31_, nos seis processos de uma VM, sempre no encerramento. O -Wl,-u,_pthread_join_ do _Makefile_ é o que resolve.

= Referências

-  O projeto foi realizado baseado na documentação disponibilizada, principalmente a "Proposta de Projetos" e "Precompiled x86 and Practical Class 1 Guide". 

- Para revisão e documentação de código foi usado o Claude Code v2.1.245 modelo Opus 5.