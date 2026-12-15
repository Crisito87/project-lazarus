# Project Lazarus

**Your discs deserve a second life.**

Project Lazarus é um aplicativo nativo de PS3 para recuperar e preservar discos originais de
PlayStation 3 que o console está deixando de ler ou iniciar — na maioria das vezes com o erro
genérico **80010514** — transformando-os em um backup verificado e jogável, sem alterar o
firmware do console nem contornar a autenticação.

Este é o Project Lazarus 1.0, no commit `0c34e02`. O repositório continua privado até o dono
autorizar explicitamente a publicação; nada abaixo muda isso. Veja [Status](#status-deste-recorte)
para exatamente o que já foi, e o que ainda não foi, validado em hardware.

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

1. **Identifica o disco** — lê seus cabeçalhos no próprio disco (sem precisar de chave) para
   distinguir um disco de PS3 lógico — sem nenhum conteúdo criptografado na própria mídia — de um
   com conteúdo criptografado, e para confirmar que é mesmo um disco de jogo de PS3.
2. **Escolhe automaticamente o caminho mais simples que funcione:**
   - Um disco **lógico** (sem conteúdo criptografado) é lido e colocado diretamente — nenhuma
     chave é procurada ou exigida.
   - Um disco com conteúdo criptografado é primeiro verificado contra uma das chaves do próprio
     dono (veja [Chaves de disco](#chaves-de-disco-são-fornecidas-pelo-dono) abaixo). Se uma chave
     compatível for encontrada, o Lazarus descriptografa durante a aquisição com sua própria
     implementação de AES-128 e produz uma ISO jogável diretamente — o console nunca é chamado
     para descriptografar nada em nome do Lazarus.
   - Se nenhuma chave compatível for encontrada, o Lazarus recorre a uma cópia **lógica** do
     sistema de arquivos do próprio disco, lida através da montagem normal de disco do console.
     Qualquer conteúdo que esteja criptografado no disco continua como bytes criptografados nessa
     cópia — o console não o descriptografa para essa leitura, e o Lazarus não pede isso a ele. Se
     essa cópia não for jogável (porque o conteúdo protegido continua criptografado), **o Lazarus
     avisa antes de fazer qualquer coisa** e pede para o dono confirmar antes de continuar — ele
     nunca devolve silenciosamente algo que parece pronto mas não vai iniciar.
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
  setor dela tenha realmente sido lido (ou o dono aceite explicitamente uma lacuna documentada).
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

## Status deste recorte

**Implementado e exercitado na suíte de regressão do simulador em PC (69/69 passando neste
commit):** identificação de disco; roteamento automático lógico/criptografado; saída em ISO e em
pasta JB nomeada `<título do jogo> [<TITLE_ID>]`; busca de chave fornecida pelo dono (HD e USB,
sem duplicação); o aviso de confirmação antes de uma cópia não jogável; Preserve RAW (retentativa
adaptativa, mapa persistente de setores ruins, retomável, releitura obrigatória); Create ISO from
RAW; uma opção de ejetar o disco após a recuperação (ligada por padrão); tratamento de
queda/cancelamento/retomada em todos os caminhos acima; seleção de destino.

**Validado em hardware (2026-12-14 a 2026-12-15), no próprio console e discos do dono:**
- *Hakuna Matata* (BCAS20062) — disco criptografado, chave fornecida pelo dono, aquisição de ISO
  com chave **COMPLETA** e com releitura verificada de forma independente pelo próprio motor de
  produção do Lazarus. Iniciar o jogo exigiu um passo além do Lazarus em si: um protótipo
  separado, não incluído neste repositório (veja **Sem assistente de instalação automático**,
  abaixo), publicou essa mesma imagem como dado de jogo do console, e foi essa cópia publicada
  que iniciou no console — a aquisição do Lazarus e o passo de boot são dois mecanismos
  diferentes, e só o primeiro faz parte deste repositório.
- *Prince of Persia* (BLUS30214) — disco criptografado, chave fornecida pelo dono, aquisição de
  ISO com chave **COMPLETA**. A comparação independente contra a Redump da imagem resultante é
  uma tarefa pendente do dono (veja [Limitações conhecidas](#limitações-conhecidas)). Boot/
  jogabilidade: ainda não confirmados.
- *Ridge Racer 7* (BCES00009) — disco criptografado, chave fornecida pelo dono: Preserve RAW
  **COMPLETO** (todos os setores lidos, releitura verificada), depois Create ISO from RAW
  **COMPLETO** a partir dessa preservação, sem reler o disco, chave compatível encontrada,
  releitura verificada. Boot/jogabilidade: ainda não confirmados.

**Ainda não validado em hardware:** o fallback automático para RAW diante de um setor
persistentemente ilegível em um disco sem chave compatível (ainda não implementado — uma
capacidade planejada, não atual); aquisição de disco de camada dupla (BD-50) especificamente (a
aquisição não trata a contagem de camadas como caso especial, mas nenhum disco BD-50 foi testado
em hardware ainda); boot/jogabilidade de qualquer título acima exceto Hakuna Matata, cujo boot
usou o protótipo separado descrito acima, não este motor sozinho.

O Lazarus 1.0 é voltado só para o PS3 e, até agora, para a evidência de hardware de um único
console, como listado acima. Veja [Limitações conhecidas](#limitações-conhecidas) para tudo que
ainda está pendente.

## Firmware e hardware suportados

- Um PS3 capaz de instalar e rodar um `.pkg` não assinado/homebrew (firmware customizado ou HEN).
  O Lazarus não faz nenhuma modificação própria de firmware ou kernel, não aplica patches e não
  instala nenhum payload — ele só usa as syscalls de armazenamento do PS3 já expostas a qualquer
  aplicativo assinado ou homebrew (`sys_storage_open`/`close`/`read`/`get_device_info`, syscalls
  600/601/602/609).
- Validado até agora em um console e uma configuração de CFW/HEN específicos (o do próprio dono).
  O comportamento em outros modelos de PS3, versões de firmware ou variantes de CFW/HEN **ainda
  não está confirmado de forma independente**.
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
- A compatibilidade com firmware/CFW/HEN além do único console em que isso já rodou não está
  verificada.
- **Sem assistente de instalação automático.** Um mecanismo nativo para colocar uma imagem
  recuperada de forma que o console a trate como dado de jogo instalado foi prototipado como um
  conjunto de provas de conceito separadas, não incluídas neste repositório, e fica para uma
  frente de desenvolvimento futura e separada — não é um bloqueador da 1.0, nem faz parte dela.
  Onde um jogo precisa da sua própria instalação de primeira execução, o Lazarus não garante que
  essa instalação terá sucesso: ele entrega ao dono um backup verificado e, fora isso, não
  interfere no caminho de instalação do próprio console, que é um mecanismo separado que o
  Lazarus não controla.

## Para começar

Ainda não há instalador ou binário pré-compilado publicado neste repositório — veja
[BUILD.md](BUILD.md) para compilar o `.pkg` a partir do código-fonte, e as seções acima para o
que cada item de menu faz.

### Instalando o pacote compilado

- Em firmware customizado, "Install Package Files" pelo XMB instala o `lazarus_unified.pkg`
  diretamente, e ele passa a aparecer e abrir como qualquer outro item do XMB.
- Em HEN com firmware original, o próprio XMB não instala nem mostra um pacote não assinado; é
  preciso ter **um gerenciador de backups/jogos já instalado no console** (ex.: webMAN MOD,
  multiMAN) para instalar e abrir o pacote. Isso é uma característica geral de rodar homebrew não
  assinado em HEN, não algo específico do Lazarus — se você já usa outro homebrew assim, o mesmo
  caminho se aplica aqui.
- De qualquer forma, o Lazarus é um aplicativo de PS3 autocontido: não faz nenhuma mudança de
  firmware nem instala nenhum payload próprio (veja [Limites de execução](CONTRIBUTING.md) para
  as regras exatas às quais ele está preso).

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
para a revisão de dependências e licenciamento por trás dessa escolha. Este repositório é privado;
estar licenciado como GPL-3.0 não o torna público por si só — isso continua sendo uma decisão
separada (veja [Status](#status-deste-recorte)).
