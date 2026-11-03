# Entrega 5: Interesse e Resposta

## O que a biblioteca faz

Um agente que quer um dado manda um Interesse com o tipo TEDS e o período em
microssegundos. Todo agente que produz aquele tipo responde, com uma Resposta
por período, na thread do próprio `Smart_Data`, sem que a aplicação mande cada
uma. A aplicação do produtor só diz, uma vez, quem lê o valor (`produce(tipo,
leitor)`).

```
I = {origem, timestamp, tipo, período}    R = {origem, timestamp, tipo, valor}
```

Origem, timestamp e posição vão no cabeçalho do `Protocol`; o tipo é a porta de
destino; o corpo é um byte de natureza (I ou R) e o período ou o valor.

## Decisões

**Interesse e Resposta moram no `Smart_Data`, o endpoint de cada agente.** Ele
embrulha um `Communicator` e é igual para todo agente: componente, RCU e RSU.
Nele ficam a tabela de interessados de cada tipo produzido, a thread que responde
e repete os Interesses, e o descarte do excesso.
Descartado: pôr essa lógica dentro do `Protocol::update`. O `Protocol` teria de
guardar, para cada observador, o período pedido, e deixaria de ser o mesmo para
toda mensagem da pilha.

**O produtor ouve Interesses numa thread própria.** O `Smart_Data` tem dois
`Communicator`: um para as Respostas que ele pediu, lido pela aplicação em
`receive()`, e outro para os tipos que ele produz, lido por uma thread dele que
registra cada Interesse assim que chega. Um produtor responde porque ouviu o
Interesse, leia a aplicação dele ou não.
Descartado: tratar o Interesse dentro do `receive()` da aplicação, como era
antes. Um produtor cuja aplicação não lia nunca respondia.

**A natureza (I ou R) vai no corpo.** O cabeçalho é o mesmo para qualquer
mensagem da pilha (PTP, mensagens das etapas anteriores); só o `Smart_Data`
precisa saber se é Interesse ou Resposta.

**O tipo é a porta.** A porta do endereço lógico tem 32 bits e o Interesse e a
Resposta vão para `{destino, tipo}`. O `Communicator` de um agente escuta a
própria porta e a de cada tipo que ele quer ou produz (`listen`), então o
`Protocol` entrega um tipo só a quem o pediu ou o produz, pelo mesmo
`notify(porta)` de antes. Os códigos TEDS ocupam 28 bits e nunca chegam aos
escapes (`PORT_PTP`, `PORT_ANY`), que ficam no topo da faixa.
Descartado: tipo só no corpo, com tudo indo para `PORT_ANY`. Todo endpoint
recebia todo quadro e abria o corpo para saber se era dele.

**Dentro ou fora do carro, pelo endereço.** Quem pede escolhe o destino do
Interesse: o MAC do próprio veículo o mantém no barramento; `BROADCAST` o leva
ao fio. O produtor responde para o MAC do veículo quando todos os seus
interessados vivos são de dentro, e para `BROADCAST` quando algum é de fora. Em
ambos os casos quem decide o meio é o mesmo `if` do `Protocol::send`, pelo
endereço. Na aplicação, a tensão da bateria é pedida só de dentro.

**O produtor responde no MDC dos períodos.** Com interessados de 10 e 5 ms o
produtor responde a cada 5; com 7 e 13, a cada 1. Assim todo período pedido é
múltiplo do período de resposta. A thread dorme em `Semaphore::timed_p`, e cada
Interesse novo a acorda para recalcular o prazo. Ela dorme em milissegundos, por
isso nunca responde mais rápido que 1 ms, mesmo que o MDC em microssegundos dê
menos.
Descartado: o menor período. Com 400 e 600 ms ele daria 400, e o interessado de
600 receberia em 800.

**Quem recebe descarta o excesso.** Uma Resposta só passa se veio pelo menos
nove décimos do período depois de quando a última da mesma origem e do mesmo
tipo era devida, comparando os timestamps da origem. A folga de um décimo existe
porque esses timestamps oscilam: sem ela, um produtor respondendo exatamente no
período perderia uma resposta a cada duas. A conta segue de quando cada uma era
devida, não de quando chegou, porque senão, com um MDC fino, a folga se somaria
e entraria um décimo a mais. O descarte é por origem porque dois veículos
respondendo o mesmo tipo são dois dados diferentes.
Descartado: um contador (entregar uma a cada k). Quem recebe não sabe o período
em que o produtor está respondendo, então não sabe o k.

**Vida do interessado.** O interessado repete cada Interesse a cada 1 s, e o
produtor esquece quem não ouviu por 3 s. A repetição é também o que faz um
produtor que liga depois começar a responder.
Descartado: a RSU guardar e refletir os interesses quando um veículo novo entra
no quadrante. Exigiria a RSU reemitir com a origem de outro agente; fica para a
etapa de grupos.

**Inicialização em ordem.** Cada processo chama `init()` uma vez. Nas máquinas
que falam pela rede (gateway, RSU, central), ele sobe o socket e o PTP; depois
espera o relógio sincronizar; depois lê o GPS, o que carrega o driver. Só então
devolve, e só então existe endpoint. `finish()` derruba a pilha.
Descartado: subir o socket e o PTP como efeito colateral de abrir um endpoint
numa porta especial, que escondia a ordem.

**Relógio e GPS pelo `Traits`.** O `Protocol` chama `Clock::now()` e
`GPS::position()` direto; os testes trocam os dois pelo relógio e pela posição
do host no `Traits` do `Protocol` deles.
Descartado: cada camada (NIC, `Shared_Engine`) repassando o pedido para a de
baixo.

## Testes que provam

| Decisão | Teste | Falha se |
|---|---|---|
| Interesse ouvido sem a aplicação | `a_producer_that_never_reads_still_answers` | o Interesse voltar a ser lido no `receive()` da aplicação |
| tipo é a porta | `a_type_reaches_only_who_wants_or_makes_it`; o analisador recusa I/R fora de uma porta TEDS | I/R voltarem a `PORT_ANY` |
| dentro do carro | `an_interest_inside_the_vehicle_never_leaves_it`; na frota, a bateria só é ouvida do próprio ECU e nenhum quadro do veículo para ele mesmo sai ao fio | o Interesse ou a Resposta forem sempre `BROADCAST` |
| MDC | `the_producer_answers_at_the_gcd_and_each_consumer_at_its_own_period` | o período for o menor |
| piso de 1 ms | `the_producer_answers_no_faster_than_a_millisecond` | o MDC de 1 µs virar laço sem espera |
| troca de período | `the_period_follows_the_interests` | um Interesse mais curto esperar o prazo antigo, ou o lease não devolver o período |
| descarte | o teste do MDC, e na frota `most` por fonte não passa do pedido | o descarte sair |
| folga do descarte | `a_consumer_drops_only_what_comes_clearly_too_soon` | a comparação for estrita |
| conta pelo devido | `a_fine_gcd_does_not_let_the_slack_add_up` | a conta seguir a chegada |
| renovação e quem chega depois | `an_interest_repeated_outlives_its_lease_and_reaches_a_late_producer` | o Interesse não for repetido |
| ordem do `init` | `init_waits_for_the_clock` | o `init` não esperar o relógio |
| PTP é escape | `the_gateway_routes_between_bus_and_wire` | um quadro de PTP chegar a um endpoint |
| broadcast uma vez | `an_address_reaches_what_it_names` | um endpoint em duas portas receber o broadcast duas vezes |
| várias threads | `several_threads_share_one_end_point` | `stop()` liberar só uma das threads |
| dois processos na mesma caixa | `two_processes_writing_one_mailbox_lose_nothing` | a caixa do barramento ficar sem a trava entre processos |
| pool de recepção | `a_receive_pool_that_runs_out_is_woken_by_a_buffer_coming_back` | o `free()` não acordar o dreno |
