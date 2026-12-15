# Project Lazarus

**Your discs deserve a second life.**

Project Lazarus é um aplicativo nativo de PS3 para recuperar e preservar discos originais de
PlayStation 3 que o console está deixando de ler ou iniciar — na maioria das vezes com o erro
genérico **80010514** — transformando-os em um backup verificado e jogável, sem alterar o
firmware do console nem contornar a autenticação.

**Download:** [Project Lazarus v1.0](https://github.com/Crisito87/project-lazarus/releases/tag/v1.0)
— `ProjectLazarus-v1.0.pkg`, com o seu `SHA256SUMS`. Só para PS3. Leia [Para começar](#para-começar)
antes de instalar, e [Status](#status-da-v10) para exatamente o que já foi, e o que ainda não foi,
validado em hardware.

## Por que o Lazarus existe

Discos de PS3 mais antigos — comprados novos há mais de uma década — estão começando a falhar em
consoles por outro lado saudáveis, geralmente sem nenhuma explicação na tela além do **erro
80010514**. A Sony nunca publicou uma definição oficial desse código; o console simplesmente se
recusa a continuar depois de um certo ponto da inicialização.

Investigar um desses discos (e depois outros dois) neste projeto mostrou que os dados no disco
muitas vezes ainda estavam fisicamente intactos: uma leitura do disco no nível de setor, feita
fora do caminho de autenticação do próprio console, conseguia ter sucesso mesmo quando a própria
tentativa de boot do console não conseguia. Essa diferença — um disco que ainda *lê*, mas não
*inicia mais* neste hardware — é o problema que o Lazarus existe para resolver: dar ao dono de um
disco que não inicia mais uma forma de recuperar uma cópia verificada e jogável dele, no seu
próprio PS3, a partir do seu próprio disco, usando apenas chaves que ele já possui.

O Lazarus não explica *por que* um disco para de iniciar, e não afirma isso. Uma falha de boot e o
erro 80010514 são evidência de um problema de leitura ou autenticação *neste* console, com *este*
disco, *neste* dia — não prova de degradação do disco, dano ao console, ou qualquer outra causa
específica. O trabalho do Lazarus começa depois dessa pergunta, não antes dela: recuperar o que
ainda pode ser lido, verificar isso honestamente, e dizer com clareza o que está e o que não está
estabelecido.

## O que o Lazarus faz

**Create a playable backup** é a única ação que a maioria dos donos precisa. Insira o disco,
escolha um destino, aperte X. O Lazarus:

1. **Identifica o disco** — lê os cabeçalhos dos arquivos que a montagem normal de disco do
   console expõe (sem precisar de chave) para saber se essa montagem apresenta o conteúdo do jogo
   como texto claro utilizável (um disco **lógico**, neste documento) ou ainda criptografado, e
   para confirmar que é mesmo um disco de jogo de PS3. "Lógico" descreve o que o GameOS expõe
   pela montagem; não significa que o disco físico em si não seja criptografado.
2. **Escolhe automaticamente o caminho mais simples que funcione:**
   - Um disco **lógico** é copiado arquivo por arquivo a partir da montagem e colocado
     diretamente — nenhuma chave é procurada ou exigida.
   - Um disco cujo conteúdo a montagem ainda apresenta criptografado é primeiro verificado contra
     uma das chaves do próprio dono (veja [Chaves de disco](#chaves-de-disco-são-fornecidas-pelo-dono)
     abaixo). Se uma chave compatível for encontrada, o Lazarus lê os setores do disco e os
     descriptografa durante a aquisição com sua própria implementação de AES-128 e essa chave,
     produzindo uma ISO jogável diretamente.
   - Se nenhuma chave compatível for encontrada, o Lazarus recorre a uma cópia **lógica** do que a
     montagem expõe. O que a montagem ainda apresenta criptografado continua criptografado nessa
     cópia; o Lazarus não pede nenhuma descriptografia além da montagem comum do console. Se essa
     cópia não for jogável, **o Lazarus avisa antes de fazer qualquer coisa** e pede para o dono
     confirmar antes de continuar — ele nunca devolve silenciosamente algo que parece pronto mas
     não vai iniciar.
3. **Verifica no processo.** Toda aquisição termina com uma releitura obrigatória: o Lazarus relê
   o que acabou de gravar no destino e compara, bloco a bloco, com o que registrou durante a
   aquisição. Um resultado só é reportado como completo depois que essa releitura passa.

### Formatos de saída

- **ISO** — uma imagem lógica única, dividida em partes seguras para FAT32 (menores que 4 GiB
  cada) quando o destino exige. É o que "Create a playable backup" produz para um disco
  criptografado com uma chave compatível.
- **Pasta JB** — a própria árvore de arquivos do disco, colocada diretamente em `GAMES` no
  formato que um PS3 lê nativamente. É o que "Create a playable backup" produz para um disco
  lógico — sem conversão, sem formato intermediário, uma leitura e uma colocação.

### Preservação RAW (sem exigir chave)

Nem todo disco pode ser descriptografado no momento em que é recuperado — a biblioteca de chaves
do dono pode ainda não ter aquela chave, ou pode ser necessário localizá-la depois. **Preserve
RAW** existe exatamente para esse caso: mantém cada setor legível do disco, verificado, sem
precisar de nenhuma chave, para que a única chance de ler um disco que está falhando ou
envelhecendo não se perca enquanto uma chave ainda está sendo procurada.

- Setores ilegíveis são registrados em um mapa persistente, em vez de serem adivinhados ou
  preenchidos; uma preservação RAW nunca é apresentada como uma imagem completa até que todo
  setor dela tenha realmente sido lido. Uma preservação incompleta continua marcada como
  incompleta, e o Create ISO from RAW a recusa.
- Uma etapa posterior, **Create ISO from RAW**, converte uma preservação RAW completa em uma ISO
  jogável assim que uma chave compatível estiver disponível — sem nunca precisar tocar no disco
  de novo.
- A preservação pode ser interrompida e retomada; nada que já foi verificado é lido de novo.

### Recuperação adaptativa, retomada e integridade

O mesmo motor de aquisição sustenta todos os caminhos acima:
- Um setor que falha ao ler é tentado de novo com espera crescente, depois isolado e tentado
  individualmente, antes de a execução desistir dele.
- Toda execução é registrada em um diário (journal). Uma queda de energia, um cancelamento ou
  uma troca de disco não corrompem o que já havia sido verificado — isso é detectado e recusado,
  ou retomado exatamente de onde parou, nunca reiniciado silenciosamente do zero nem disfarçado.
- Um setor que ainda não pode ser lido depois das tentativas interrompe aquela parte da execução
  em vez de substituir por bytes adivinhados — exceto dentro do Preserve RAW, cujo propósito
  inteiro é manter o que *pode* ser lido enquanto registra, explicitamente, o que não pôde.
- Um disco saudável e totalmente legível percorre o caminho mínimo possível: uma leitura da
  origem, uma gravação no destino, uma releitura obrigatória do destino. A retentativa adaptativa,
  o diário e o mecanismo RAW existem para quando um disco *não* está saudável — eles não custam
  nada a mais em um disco que está.

### Chaves de disco são fornecidas pelo dono

O Lazarus nunca extrai, deriva ou contorna a chave de um disco. Para um disco com conteúdo
criptografado, o próprio dono fornece a chave — como um arquivo de texto simples ou um arquivo
binário `.dkey`/`.key`, em uma pasta `LAZARUS/KEYS` no HD do console ou em qualquer pendrive USB
conectado, exatamente como ele já precisaria fazer para qualquer outra ferramenta que trabalhe com
chaves que ele legitimamente possui. O Lazarus só lê uma chave que o dono já colocou ali; ele
nunca grava, exporta ou exibe uma.

### O que "recuperado" significa e o que não significa

Isso é mantido deliberadamente distinto, e um relatório nunca afirma um no lugar do outro:

| Marco | O que significa | Estabelecido por |
|---|---|---|
| **Aquisição bem-sucedida** | Os bytes foram lidos do disco e gravados no destino | O Lazarus, em toda execução |
| **Integridade verificada** | O que foi gravado bate, byte a byte, com o que foi lido | A releitura obrigatória do Lazarus, em toda execução |
| **Inicialização testada** | O backup resultante inicia em um PS3 | O dono, testando — o Lazarus não inicia nada |
| **Jogabilidade testada** | O jogo foi jogado, não só iniciado | O dono, separadamente |
| **Verificado de forma independente (ex.: contra a Redump)** | A imagem bate com uma referência confiável e independente | O dono, com uma ferramenta externa — o Lazarus não traz nem embute hashes de referência |

Um disco que chega a "integridade verificada" não foi necessariamente mostrado iniciando, e um
disco que inicia não foi necessariamente jogado até o fim. Diga qual dos dois você quer dizer.

## Status da v1.0

**Implementado e exercitado na suíte de regressão do simulador em PC (69/69 passando neste
commit):** identificação de disco; roteamento automático lógico/criptografado; saída em ISO e em
pasta JB nomeada `<título do jogo> [<TITLE_ID>]`; busca de chave fornecida pelo dono (HD e USB,
sem duplicação); o aviso de confirmação antes de uma cópia não jogável; Preserve RAW (retentativa
adaptativa, mapa persistente de setores ruins, retomável, releitura obrigatória); Create ISO from
RAW; uma opção de ejetar o disco após a recuperação (ligada por padrão); tratamento de
queda/cancelamento/retomada em todos os caminhos acima; seleção de destino.

**Resultados em hardware (2026-12-13 a 2026-12-15), no próprio console e discos do dono.** Cada
execução usou o build de desenvolvimento do dia, não necessariamente o commit-base `0c34e02` (veja
[BUILD.md](BUILD.md)). Aquisição e releitura vêm dos próprios relatórios do Lazarus; **boot e
jogabilidade são confirmações do próprio dono**, feitas no console depois que o relatório foi
gravado (o `playability=UNTESTED` de um relatório descreve o estado no fim da execução, não
depois). As comparações com uma referência independente foram feitas depois, fora do Lazarus,
contra a Redump: todos os CRC32, MD5, SHA-1, contagens de bytes e de setores bateram (veja nas
notas abaixo da tabela como uma ISO é comparada).

| Título | O que o Lazarus fez | Verificação do próprio Lazarus | Referência independente | Boot / jogabilidade (dono) |
|---|---|---|---|---|
| *Hakuna Matata* (BCAS20062), imagem um | Aquisição de ISO com chave, 5 partes | Releitura bate | **Redump 37220: bate** | Não iniciou (`8002B603`) |
| *Hakuna Matata* (BCAS20062), imagem dois | Nova aquisição de ISO com chave, 5 partes | Releitura bate | **Redump 37220: bate** | Iniciou depois que seus dados de jogo foram providenciados separadamente (veja abaixo) |
| *Prince of Persia* (BLUS30214) | Aquisição de ISO com chave, 2 partes, 20:49 | Releitura bate | **Redump 10890: bate** | Iniciou; a instalação do próprio jogo começou (vídeo do dono). Conclusão da instalação e jogabilidade não confirmadas |
| *MotorStorm* (BCES00006), segunda execução | Aquisição de ISO com chave, 15.545.663.488 bytes, 1:00:07.593, zero erros de leitura ou retentativas; publicada e disco ejetado automaticamente | Releitura bate | **Redump 7520: bate** | Iniciou (foto do dono). Jogabilidade não confirmada |
| *Ridge Racer 7* (BCES00009) | Preserve RAW (todos os 4.030.432 setores, sem chave), depois Create ISO from RAW sem nova leitura do disco | Releitura bate nas duas etapas | **Redump 30699: bate**, para a preservação RAW e para a ISO convertida, separadamente | Iniciado e jogado; funciona normalmente |
| *Midway Arcade Origins* (BLUS31083) | Recuperação lógica em pasta JB, 47 arquivos, 193.299.161 bytes, publicada | Releitura bate | Não comparada | Iniciado e jogado |

Notas sobre a tabela:
- **Como as comparações foram feitas.** A Redump registra um disco de PS3 na sua forma em disco.
  A preservação RAW já está nessa forma e teve o hash calculado diretamente. Uma ISO com chave é
  gravada descriptografada, então os hashes do próprio arquivo diferem dos da Redump por
  definição; cada ISO foi normalizada em memória de volta à forma em disco (as regiões em texto
  claro do disco ficam como estão) e foi esse fluxo que teve o hash calculado. Cinco comparações,
  56.916.115.456 bytes no total, todas batendo. Bater com a Redump estabelece a integridade dos
  dados contra uma referência independente — não boot, instalação ou jogabilidade, que a última
  coluna trata separadamente.
- **Hakuna Matata** é o motivo de integridade e inicialização serem mantidas separadas. As duas
  imagens batem com a Redump, e mesmo assim a imagem um não iniciou, porque a instalação de
  primeira execução dos dados do próprio jogo falhou. A imagem dois só iniciou depois que esses
  dados de jogo foram providenciados separadamente: primeiro com uma preparação assistida por PC,
  depois nativamente no PS3 por um protótipo específico do título que **não está incluído neste
  repositório** (veja **Sem assistente de instalação automático**, abaixo). O boot de nenhuma das
  duas imagens é algo que este repositório faz sozinho.
- A *primeira* tentativa de **MotorStorm**, uma cópia lógica de um build anterior, verificou cada
  byte copiado, mas era estruturalmente não jogável e deliberadamente não foi publicada; essa
  execução é o motivo de o motor atual checar a estrutura e encaminhar esses discos para uma ISO
  com chave. O resultado na tabela é o da segunda execução.

**Ainda não validado em hardware:** o fallback automático para RAW diante de um setor
persistentemente ilegível em um disco sem chave compatível (ainda não implementado — uma
capacidade planejada, não atual); recuperação através de setores permanentemente ilegíveis em um
disco físico; aquisição de disco de camada dupla (BD-50) especificamente (a aquisição não trata a
contagem de camadas como caso especial, mas nenhum disco BD-50 foi testado em hardware ainda).
*Midway Arcade Origins* não foi comparado com uma referência independente.

O Lazarus 1.0 é voltado só para o PS3, com a evidência de hardware de um único console até agora,
como listado acima. Nenhuma taxa geral de sucesso decorre desses resultados, e nenhum deles
estabelece a causa física do erro 80010514, que continua sem prova. Veja
[Limitações conhecidas](#limitações-conhecidas) para tudo que ainda está pendente.

## Firmware e hardware suportados

- Um PS3 capaz de instalar e rodar um `.pkg` homebrew. O Lazarus não faz nenhuma modificação
  própria de firmware ou kernel, não aplica patches e não instala nenhum payload — ele só usa
  syscalls de armazenamento do PS3 já expostas a aplicativos homebrew
  (`sys_storage_open`/`close`/`read`/`get_device_info`, syscalls 600/601/602/609, mais a 616 para
  o eject opcional).
- Testado até agora em um único console, o do próprio dono, com firmware customizado. **O Lazarus
  não foi testado no PS3HEN**, nem em outros modelos de PS3, versões de firmware ou variantes de
  CFW.
- Um pendrive USB formatado em FAT32, ou o próprio HD do console, como destino e/ou
  armazenamento de chave.

## Limitações conhecidas

- **A verificação independente (ex.: contra a Redump) é uma tarefa do dono, feita fora do
  Lazarus.** O Lazarus verifica que o que gravou bate com o que leu do disco; ele não traz nem
  embute nenhum banco de referência de terceiros, e um resultado "verificado" do Lazarus nunca
  substitui essa comparação externa.
- **Boot e jogabilidade não são testados pelo Lazarus.** Veja a tabela de marcos acima.
- Ainda não existe um fallback automático de uma aquisição direta em ISO para o Preserve RAW
  quando um setor é persistentemente ilegível e não há chave disponível; hoje esse caso interrompe
  a execução com uma mensagem clara em vez disso.
- Discos de PS3 de camada dupla (BD-50) ainda não têm tratamento especial nem teste específico em
  hardware.
- O tratamento de chave de disco depende inteiramente de o dono já possuir uma chave legitimamente
  obtida para o seu próprio disco; o Lazarus não tem nenhum mecanismo, planejado ou não, para
  obter uma em nome do dono.
- A compatibilidade com o PS3HEN, e com qualquer firmware ou CFW além do único console em que isso
  já rodou, não foi testada.
- **Sem assistente de instalação automático.** Um mecanismo nativo para colocar uma imagem
  recuperada de forma que o console a trate como dado de jogo instalado foi prototipado como um
  conjunto de provas de conceito separadas, não incluídas neste repositório, e fica para uma
  frente de desenvolvimento futura e separada — não é um bloqueador da 1.0, nem faz parte dela.
  Onde um jogo precisa da sua própria instalação de primeira execução, o Lazarus não garante que
  essa instalação terá sucesso: ele entrega ao dono um backup verificado e, fora isso, não
  interfere no caminho de instalação do próprio console, que é um mecanismo separado que o
  Lazarus não controla.

## Para começar

Baixe o `ProjectLazarus-v1.0.pkg` da
[versão v1.0](https://github.com/Crisito87/project-lazarus/releases/tag/v1.0) e confira-o com o
`SHA256SUMS` da versão (`sha256sum -c SHA256SUMS`). Para compilar o mesmo pacote a partir do
código-fonte, veja [BUILD.md](BUILD.md).

### Instalando o Lazarus

- Copie o `.pkg` para um pendrive FAT32 (ou para o HD do console) e instale-o pelo instalador de
  pacotes do XMB: "Install Package Files" / Package Manager em firmware customizado. O PS3HEN
  oferece o próprio Package Manager no XMB, que pode instalá-lo do mesmo jeito — mas o Lazarus em
  si **não foi testado no HEN**.
- O Lazarus então aparece no XMB como *LAZARUS Disc Recovery* e abre como qualquer outro
  aplicativo. Ele é autocontido: não faz nenhuma mudança de firmware nem instala nenhum payload
  (veja [Limites de execução](CONTRIBUTING.md) para as regras exatas às quais ele está preso).

### Jogar um backup recuperado é um passo separado

Instalar o Lazarus e abrir o que ele recupera são coisas diferentes. O Lazarus grava um backup
verificado — uma ISO em `PS3ISO`, ou uma pasta JB em `GAMES` — e para aí. Montar e abrir esse
backup é feito com um gerenciador de backups que você já usa (por exemplo webMAN MOD, multiMAN ou
IRISMAN); o Lazarus não monta, não abre e não instala jogos. Um jogo que faz a própria instalação
de primeira execução a faz pelo caminho normal do console, que o Lazarus não controla (veja
[Limitações conhecidas](#limitações-conhecidas)).

### Escolhendo um destino

- O Lazarus grava tanto no próprio HD interno do console quanto em um pendrive USB conectado,
  o que você escolher no início de uma execução — não exige um específico.
- Um destino USB precisa estar formatado em FAT32 (exigência do próprio PS3 para armazenamento
  externo, não algo que o Lazarus acrescenta), que é também por isso que a saída em ISO é
  dividida em partes menores que 4 GiB.
- Qualquer um dos dois destinos precisa de espaço livre suficiente para o tamanho total do disco
  de antemão — tanto uma aquisição lógica/com chave em ISO quanto o Preserve RAW ocupam
  aproximadamente o tamanho do disco; não existe um modo de espaço parcial.
- Uma chave de disco, se o disco precisar de uma, é lida de uma pasta `LAZARUS/KEYS` em qualquer
  um dos destinos (HD ou USB) em que ela esteja — veja
  [Chaves de disco](#chaves-de-disco-são-fornecidas-pelo-dono).

### Os limites do que a verificação do próprio Lazarus garante

A releitura obrigatória do Lazarus (veja a tabela de marcos acima) diz que os bytes que ele gravou
batem com os bytes que ele leu do seu disco — nada além disso. Não substitui comparar o resultado
contra uma referência confiável e independente como a Redump, e não diz nada sobre se o backup vai
iniciar ou jogar corretamente; as duas coisas cabem ao dono confirmar separadamente, no próprio
console, como descrito naquela tabela.

## Documentação

- [BUILD.md](BUILD.md) — compilar a partir do código-fonte, reproduzir a suíte de regressão.
- [CHANGELOG.md](CHANGELOG.md) — o que mudou, de versão em versão.
- [CONTRIBUTING.md](CONTRIBUTING.md) — como propor uma mudança.
- [README.md](README.md) — este documento, em inglês.
- [NOTICE.md](NOTICE.md) — componentes de terceiros e suas licenças.

## Licença

GNU General Public License v3.0 ou posterior — veja [LICENSE](LICENSE). Veja [NOTICE.md](NOTICE.md)
para a revisão de dependências e licenciamento por trás dessa escolha. O pacote instalável traz o
mesmo texto de licença e os avisos de terceiros em `USRDIR/LICENSES/`.
