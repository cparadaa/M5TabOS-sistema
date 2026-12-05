// Cartao SD do Tab5, tratado como "disco do sistema".
//
// A ideia: cada aplicativo tem a sua pasta em /sdcard/apps/<Nome>/ e nao
// precisa saber nada sobre montagem, pinos ou FAT. Ele pede um arquivo dentro
// da propria pasta e escreve com fopen/fprintf/fwrite normais - o VFS do IDF
// faz o resto.
//
// FIACAO (do proprio M5Unified, tabela _pin_table_sd):
//   CLK=43  CMD=44  D0=39  D1=40  D2=41  D3=42
// Seis pinos = SDMMC de 4 bits, nao SPI. Bem mais rapido, e o P4 permite
// remapear porque tem GPIO matrix para o SDMMC.
//
// MONTAGEM POR CONTAGEM DE REFERENCIA: montar e desmontar leva ~100ms e desgasta
// nada, mas cartao montado consome. Entao quem precisa chama montar(), quem
// termina chama desmontar(), e a montagem real so acontece na primeira e a
// desmontagem na ultima. O sistema faz isso sozinho para apps que declararam
// usa_sd - o app nao precisa chamar nenhuma das duas.

#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "esp_err.h"

// O controlador SDMMC e dividido com o C6: quem cuida dele e hal/tab5_sdmmc (ADR-002).
// Este modulo so segura s_mutex/s_cru_mutex; a trava do gerente vem depois delas.

// ---------------------------------------------------------------------------
// MEDIDAS DO CARTAO (ADR-002, passo 0) - so diagnostico, nada muda
// ---------------------------------------------------------------------------
// As medidas sao de uma JANELA: do boot (ou do ultimo zerar) ate agora.
// 'cartao medidas' mostra, 'cartao medidas zerar' comeca uma janela nova.
// As do controlador por slot estao em hal/tab5_sdmmc.hpp.

// As do cartao (montagens, velocidade).
typedef struct {
  uint32_t janela_ms;               // tamanho da janela
  int      sd_khz;                  // a velocidade que a proxima montagem pede (s_sd_khz)
  int      real_khz;                // a real da montagem de pe (0 = desmontado agora)
  uint32_t montagens;               // montagens de verdade tentadas
  uint32_t montagens_falhas;
  uint32_t montagem_total_ms;       // soma (para a media)
  uint32_t montagem_maior_ms;
  uint32_t montagens_passageiras;   // falhas logo apos o controlador ser mexido (nao contam)
  int      falhas_40;               // falhas seguidas em 40 MHz (2 mudam para 20 MHz)
} tab5_sd_medidas_t;

void tab5_sd_medidas(tab5_sd_medidas_t* out);   // bloqueia como montar(): fora da interface
void tab5_sd_medidas_zerar(void);

// OCIOSIDADE DO CARTAO (ADR-002 fase 2): depois que o ultimo usuario solta, o
// cartao fica montado mais estes segundos antes de desmontar de verdade. Mais
// tempo = menos montagens (cada uma ~65 ms e cache frio) e o LDO ligado mais
// tempo. Quem guarda o valor e services/ajustes ("sd_ocioso"); o kernel aplica
// no boot. Vale a partir da proxima vez que o prazo for armado.
#define TAB5_SD_OCIOSO_MIN_S     5
#define TAB5_SD_OCIOSO_MAX_S     240
#define TAB5_SD_OCIOSO_PADRAO_S  30
void     tab5_sd_ocioso_definir(uint32_t segundos);   // fora da faixa: encosta no limite
uint32_t tab5_sd_ocioso_s(void);

// Onde o cartao aparece no sistema de arquivos.
#define TAB5_SD_RAIZ   "/sdcard"
#define TAB5_SD_APPS   TAB5_SD_RAIZ "/apps"

// Monta o cartao (ou apenas incrementa a contagem, se ja estiver montado).
// Devolve false se nao ha cartao ou se a montagem falhou - e nesse caso a
// contagem NAO e incrementada.
// Prepara o modulo. Chamar UMA vez, antes de qualquer tarefa existir.
void tab5_sd_iniciar(void);

bool tab5_sd_montar(void);

// Decrementa a contagem; desmonta de verdade quando ela chega a zero.
void tab5_sd_desmontar(void);

bool tab5_sd_montado(void);

// Diagnostico: uptime (us) da ultima montagem e desmontagem de verdade (0 = nunca).
void tab5_sd_ultimas_transicoes(int64_t* montou_us, int64_t* desmontou_us);

// Caminho da pasta do app, CRIADA se nao existir.
//   tab5_sd_pasta("Azimutal", buf, sizeof buf) -> "/sdcard/apps/Azimutal"
// Caracteres problematicos no nome (espaco, barra, acento) viram '_'.
bool tab5_sd_pasta(const char* app, char* out, size_t out_tam);

// O MESMO caminho de tab5_sd_pasta, sem criar nada (para saber onde estao os
// dados de um app sem fazer a pasta nascer).
bool tab5_sd_pasta_caminho(const char* app, char* out, size_t out_tam);

// Abre um arquivo DENTRO da pasta do app, criando a pasta se preciso.
// modo e o do fopen ("w", "a", "r"...). Devolve NULL em qualquer falha.
//   FILE* f = tab5_sd_abrir("Azimutal", "satelites.csv", "a");
FILE* tab5_sd_abrir(const char* app, const char* arquivo, const char* modo);

// "app" aceita subpasta: "Sistema/logs" -> /sdcard/apps/Sistema/logs (cada
// nivel e criado se faltar). As subpastas do sistema:
#define TAB5_SD_LOGS    "Sistema/logs"      // log_AAAA-MM-DD.txt
#define TAB5_SD_ENERGIA "Sistema/energia"   // energia-AAAA-MM-DD.csv

// ---------------------------------------------------------------------------
// AS PORTAS DE GRAVACAO - todo dado que o sistema grava passa por uma delas
// ---------------------------------------------------------------------------
// Tres jeitos de gravar, e so tres:
//
//   tab5_sd_anexar      acrescentar linha, SEM esperar (vai em lote)
//   tab5_sd_acrescentar acrescentar um bloco AGORA (quem ja junta em lote: o log)
//   tab5_sd_substituir  trocar o arquivo inteiro, sem nunca deixar meio arquivo
//
// Por que so por elas: o cartao pode estar EMPRESTADO ao computador (modo
// pendrive, ver mais abaixo). Ai o que for gravado por uma porta vai para o
// diario na flash interna (hal/tab5_reserva) e chega ao cartao na volta, na
// ordem em que aconteceu. Quem grava com fopen() direto perde o dado nessa
// hora - e, se escrevesse no cartao com o computador usando, o corromperia.
//
// tab5_sd_abrir() fica para LER, e para arquivo novo GRANDE (foto, firmware
// recebido pelo console): esses exigem o cartao de verdade, e o sistema nao
// deixa abrir quem os produz com o cartao emprestado (app_t.exige_sd).
//
// A ORDEM e garantida: as tres portas, o emprestimo e a aplicacao do diario
// passam pela mesma trava. Substituir grava antes o que estava para
// acrescentar. Um mesmo arquivo nao deve receber pelas DUAS portas de
// acrescentar (o lote do anexar pode sair depois).
//
// LEITURA SEMPRE VE A ULTIMA ESCRITA: tab5_sd_abrir() grava o pendente e
// aplica o diario de um pendrive ANTES de abrir. Quem le com fopen() direto
// (o Arquivos) chama tab5_sd_gravar_pendentes() antes.
//
// ---- anexar (o gravador) -----------------------------------------------------
// Antes, SETE modulos gravavam no cartao cada um do seu jeito. Agora quem quer
// acrescentar uma linha ENTREGA e segue: tab5_sd_anexar copia para um buffer
// na PSRAM e volta na hora, sem tocar no cartao. Uma tarefa so ("cartao")
// grava em lote: monta UMA vez, abre cada arquivo UMA vez, escreve tudo o que
// ele tem pendente, na ordem em que chegou. Grava:
//   - a cada 5 s, se houver algo pendente (com a tela apagada, ate ~10 s:
//     a tarefa da uma volta a cada 5 s no repouso);
//   - na hora, para o que foi pedido com 'urgente' (mensagem de conversa);
//   - quando o buffer passa da metade.
//
// 'cabecalho' (opcional): escrito uma vez, se o arquivo estiver vazio ao abrir
// - a linha de titulo de um CSV.
//
// Falhou (sem cartao, buffer cheio): a linha se perde e conta em 'perdidas' -
// mesmo trato de antes, quando cada modulo simplesmente nao gravava.
bool tab5_sd_anexar(const char* app, const char* arquivo, const char* texto,
                    const char* cabecalho = nullptr, bool urgente = false);

// Grava AGORA tudo o que estiver pendente (e o diario de um pendrive, se o
// cartao ja voltou) e espera terminar. Para quem vai ler por fora do
// tab5_sd_abrir.
void tab5_sd_gravar_pendentes(void);

// ---- acrescentar e substituir -----------------------------------------------
// Bloqueiam (cartao ou flash): nunca da tarefa de interface - use o worker
// (sistema_trabalho) ou a carona da tarefa "cartao". false = nao gravou (sem
// cartao e sem emprestimo, ou o diario cheio).
bool tab5_sd_acrescentar(const char* app, const char* arquivo, const void* dados, size_t n);

// SIGILOSO: o conteudo antigo e zerado antes de apagado (senhas) - no FAT,
// apagar so marca os setores como livres.
#define TAB5_SD_SIGILOSO  0x01
bool tab5_sd_substituir(const char* app, const char* arquivo, const void* dados, size_t n,
                        uint8_t flags = 0);

// APAGAR um arquivo da pasta do app, pela mesma trava das portas acima (o que
// estava para acrescentar vai antes). Bloqueia como elas. Com o cartao
// emprestado ao computador (ou o diario ainda por aplicar) RECUSA: apagar nao
// vai para o diario. false = nao apagou.
bool tab5_sd_apagar(const char* app, const char* arquivo);

// TAMANHO em bytes de um arquivo da pasta do app, sem abri-lo. -1 = nao existe
// (ou nao deu para medir: sem cartao, ou emprestado ao computador / diario por
// aplicar - ai nao ha como saber). Bloqueia como as portas acima.
long tab5_sd_tamanho_de(const char* app, const char* arquivo);

// LISTA os arquivos (nao as pastas escondidas) da pasta do app: chama fn(nome,
// ctx) para cada entrada, com o cartao montado e a trava presa. O callback NAO
// pode chamar outras portas do tab5_sd (travaria): junte os nomes e use-os
// depois. Devolve quantas entradas listou, ou -1 se nao deu (sem cartao,
// emprestado, pasta inexistente). Bloqueia como as portas acima.
int tab5_sd_listar(const char* app, void (*fn)(const char* nome, void* ctx), void* ctx);

// Para arquivos FORA de apps/ (a Musica: playlists e capas na pasta de musica).
// 'caminho' e ABSOLUTO e tem que comecar com TAB5_SD_RAIZ "/" (recusa "..",
// e recusa o que estiver dentro de TAB5_SD_APPS - esses usam as portas por app).
// As pastas que faltarem no caminho sao criadas. Troca atomica como tab5_sd_substituir.
// Com o cartao EMPRESTADO ao computador (ou o diario ainda por aplicar) RECUSA (false):
// nao vai para o diario - quem grava na raiz (a Musica) precisa do cartao para funcionar.
// Bloqueia: worker, nunca a tarefa de interface.
bool tab5_sd_substituir_caminho(const char* caminho, const void* dados, size_t n, uint8_t flags = 0);
bool tab5_sd_apagar_caminho(const char* caminho);
// LER um arquivo fora de apps/ gravado por tab5_sd_substituir_caminho: completa
// antes uma troca interrompida por queda de energia (o ".tmp" sem o arquivo).
// Cartao ja montado por quem chama. NULL = nao abriu. Mesmas regras de caminho.
FILE* tab5_sd_abrir_caminho(const char* caminho, const char* modo);

// Drive do FatFs do cartao montado, ou -1 (para hal/tab5_fat).
int tab5_sd_drive(void);

// Diagnostico: bytes esperando, linhas gravadas e perdidas desde o boot.
void tab5_sd_anexos_estado(uint32_t* pendentes, uint32_t* gravadas, uint32_t* perdidas);

// CARONA NA TAREFA "cartao". Um servico que so precisa, de tempos em tempos,
// esvaziar algo seu no cartao (o log) nao ganha tarefa propria: registra uma
// funcao, e a tarefa "cartao" a chama a cada volta - no maximo 1 s entre
// voltas com a tela acesa e 5 s em repouso, as vezes menos (quando um anexo
// urgente a acorda). Quem pega carona
// mede o proprio tempo (esp_timer), sem contar voltas.
// A funcao roda na pilha do "cartao" (6 KB): pode montar e abrir arquivo, nao
// pode esperar muito (as gravacoes de todos esperam junto). Ate 8 (CARONAS_MAX).
typedef void (*tab5_sd_carona_t)(void);
bool tab5_sd_carona(tab5_sd_carona_t fn);

// Espaco do cartao, em bytes. Qualquer ponteiro pode ser NULL.
bool tab5_sd_espaco(uint64_t* total, uint64_t* livre);

// Tamanho de um arquivo ja aberto, em bytes; o ponteiro volta ao comeco.
// -1 = erro. (Troca o trio fseek END / ftell / fseek SET repetido por a.)
long tab5_sd_tamanho(FILE* f);

// Descricao curta do cartao para mostrar na tela ("SDHC 29.7GB"), ou
// "sem cartao". Nunca devolve NULL.
const char* tab5_sd_descricao(void);

// O nome do cartao (rotulo do volume, o mesmo que o computador mostra), ou ""
// se ele nao tem nome ou ainda nao montou neste boot. Nunca NULL.
const char* tab5_sd_nome(void);

// ---------------------------------------------------------------------------
// EMPRESTIMO AO COMPUTADOR - o modo pendrive (services/tab5_pendrive)
// ---------------------------------------------------------------------------
// O cartao nao pode ter DOIS donos do sistema de arquivos. O FAT do Tab5
// guarda tabela e diretorio em cache; o do computador tambem. Se os dois
// escrevem, cada um sobrescreve o que o outro acha que esta la - e isso e
// cartao corrompido, nao arquivo perdido. Por isso emprestar e exclusivo:
//
//   1. o que estava para gravar (tab5_sd_anexar) vai para o cartao antes;
//   2. montar() passa a recusar, na hora e calado - para o resto do sistema
//      e como se nao houvesse cartao (todos ja tratam isso);
//   3. espera quem ja estava com ele devolver, ate 'espera_ms'; passou disso,
//      desiste (SD_EMPRESTIMO_EM_USO) e tudo volta como estava;
//   4. desmonta de verdade (sem cache do FAT do Tab5) e inicializa o cartao
//      CRU, so setores - e isso que o computador recebe.
//
// Enquanto emprestado, as portas de gravacao (acima) vao para o DIARIO na
// flash interna. Na devolucao a tarefa "cartao" o aplica, em ordem: acrescentar
// vai para o fim do arquivo; substituir troca o arquivo SE o computador nao
// mexeu nele (comparado com a foto de tamanho e data tirada no emprestimo) -
// se mexeu, o do computador fica e o do Tab5 vai para "<nome>.tab5". Um
// reinicio no meio nao perde nada: o diario esta na flash e e aplicado quando
// o cartao aparecer.
//
// Bloqueia (ate espera_ms + a inicializacao do cartao): nunca da tarefa de
// interface.
typedef enum {
  SD_EMPRESTADO = 0,
  SD_EMPRESTIMO_EM_USO,      // alguem segurou o cartao alem do prazo
  SD_EMPRESTIMO_SEM_CARTAO,  // nao ha cartao, ou ele nao respondeu
  SD_EMPRESTIMO_SEM_DIARIO,  // a particao "reserva" nao existe (tabela antiga)
} tab5_sd_emprestimo_t;
tab5_sd_emprestimo_t tab5_sd_emprestar(uint32_t espera_ms);

// SETORES DO CARTAO EMPRESTADO. So o dono do emprestimo (o pendrive); ninguem
// fora do hal segura o cartao. Todas pela trava propria do cartao cru.
//
// RECUPERACAO: se a leitura/gravacao falhar, a porta reinicia o controlador
// SDMMC, espera o cartao sair de ocupado (ate 10 s), reinicia o cartao se ele
// nao responder e repete - no maximo 2 vezes por operacao. Pode demorar
// (dezenas de segundos no pior caso). NAO escreve no log (quem chama pode estar
// num retorno do USB): so conta, em tab5_sd_cru_estat.
bool      tab5_sd_cru_info(uint32_t* setores, uint32_t* tam_setor);   // false = nao emprestado
esp_err_t tab5_sd_cru_ler(uint32_t setor, void* buf, uint32_t n);
esp_err_t tab5_sd_cru_gravar(uint32_t setor, const void* buf, uint32_t n);
typedef struct {
  uint32_t recuperacoes;   // vezes que uma operacao precisou de recuperacao
  uint32_t falhas;         // operacoes que falharam mesmo depois delas
  uint32_t max_ms;         // a operacao mais lenta (com as recuperacoes)
} tab5_sd_cru_estat_t;
void      tab5_sd_cru_estat(tab5_sd_cru_estat_t* e);

// Devolve: solta o cartao cru, montar() volta a funcionar e o que ficou
// esperando e gravado. Chamar SO depois de o computador ter parado de usar o
// cartao (USB desligado).
void tab5_sd_devolver(void);

bool tab5_sd_emprestado(void);

// O que aconteceu com o diario deste emprestimo (para a tela).
typedef struct {
  uint32_t aplicadas;     // gravacoes que ja foram para o cartao
  uint32_t conflitos;     // arquivos que o computador mudou: o do Tab5 ficou em .tab5
  uint32_t descartadas;   // registros sem como aplicar (nome invalido)
  uint32_t perdidas;      // nao couberam no diario (desde o boot)
  uint32_t no_diario;     // ainda esperando o cartao
  uint32_t diario_usado, diario_total;   // bytes
  bool     completo;      // o diario inteiro ja foi aplicado
} tab5_sd_resumo_t;
void tab5_sd_resumo(tab5_sd_resumo_t* r);
