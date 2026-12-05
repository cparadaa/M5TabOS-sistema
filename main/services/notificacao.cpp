#include "notificacao.h"
#include "tab5_mutex.hpp"
#include "app.h"

#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_attr.h"       // EXT_RAM_BSS_ATTR
#include "esp_log.h"
#include "esp_timer.h"     // esp_timer_get_time (prazo dos avisos)

static const char *TAG = "notif";

typedef struct {
  char          nome[NOTIF_NOME];       // COPIA do nome (ver o .h: a vaga pode durar mais que quem registrou)
  const char*   app;                    // ver notif_associar_app()
  int           quantidade;
  notif_nivel_t nivel;
  char          resumo[NOTIF_RESUMO];
  bool          usada;                  // ja foi registrada alguma vez (vaga com dono ou reaproveitavel)
  bool          silenciada;             // ver notif_silenciar()
  uint8_t       geracao;                // muda a cada reaproveitamento: id velho deixa de valer
  int16_t       refs;                   // quantos registros ainda nao soltaram (ver notif_soltar)
  int           quantidade_no_ultimo_beep;  // ver notif_houve_novidade_sonora()
  uint32_t      mudou_em;               // s_versao da ultima mudanca (desempate do destaque)
  int64_t       expira_us;              // o aviso se apaga nesta hora (0 = sem prazo); ver notif_publicar_prazo
} fonte_t;

// Na PSRAM, como os avisos da central (shell_avisos): ninguem le isto de
// interrupcao, e a RAM interna e a mais apertada do aparelho.
EXT_RAM_BSS_ATTR static fonte_t s_fontes[NOTIF_MAX_FONTES];
static int              s_n = 0;     // vagas ja usadas alguma vez (a mais alta + 1)
static uint32_t         s_versao = 0;
static Trava s_trava;

static inline void travar(void)    { s_trava.travar(); }
static inline void destravar(void) { s_trava.destravar(); }

// O IDENTIFICADOR: a vaga nos 8 bits de baixo e a geracao dela acima. Assim,
// quem guardou um id e esqueceu de soltar nao escreve na pastilha da fonte que
// herdou a vaga - o id velho simplesmente nao acha mais nada.
static inline int fazer_id(int vaga) { return vaga | ((int)s_fontes[vaga].geracao << 8); }

// A fonte do id, ou nullptr se o id nao vale (fora da faixa, vaga nunca usada
// ou ja reaproveitada por outro nome). Chamar com a trava.
static fonte_t* fonte_do_id(int id)
{
  if (id < 0) { return nullptr; }
  const int vaga = id & 0xFF;
  if (vaga >= s_n) { return nullptr; }
  fonte_t* f = &s_fontes[vaga];
  if (!f->usada || f->geracao != (uint8_t)(id >> 8)) { return nullptr; }
  return f;
}

// Vaga para um nome NOVO (chamar com a trava): uma nunca usada, ou senao uma
// que ninguem segura (refs 0) e sem aviso pendente (quantidade 0). -1 = cheio.
static int vaga_para_nome_novo(void)
{
  if (s_n < NOTIF_MAX_FONTES) { return s_n++; }
  for (int i = 0; i < NOTIF_MAX_FONTES; ++i) {
    if (s_fontes[i].refs == 0 && s_fontes[i].quantidade == 0) { return i; }
  }
  return -1;
}

int notif_registrar(const char* nome)
{
  if (!nome) { nome = "?"; }
  travar();
  // Mesmo nome = mesma fonte: a vaga volta COM O ESTADO DELA (ver o .h).
  // Zerar aqui era o aviso do Mesh sumindo a cada vez que o servico subia de
  // novo por outra via. Vale tambem para vaga ja solta: quem volta a acha.
  for (int i = 0; i < s_n; ++i) {
    fonte_t* f = &s_fontes[i];
    if (f->usada && strncmp(f->nome, nome, NOTIF_NOME - 1) == 0) {
      ++f->refs;
      const int id = fazer_id(i);
      destravar();
      return id;
    }
  }
  const int vaga = vaga_para_nome_novo();
  int id = -1;
  if (vaga >= 0) {
    fonte_t* f = &s_fontes[vaga];
    // Reaproveitada: a geracao sobe (id antigo deixa de valer) e o resto zera.
    const uint8_t geracao = f->usada ? (uint8_t)(f->geracao + 1) : 0;
    memset(f, 0, sizeof(*f));
    snprintf(f->nome, sizeof(f->nome), "%s", nome);
    f->app     = f->nome;   // padrao: o app de mesmo nome (notif_associar_app)
    f->usada   = true;
    f->geracao = geracao;
    f->refs    = 1;
    id = fazer_id(vaga);
  }
  destravar();

  if (id < 0) { ESP_LOGE(TAG, "sem vaga para '%s' (limite %d)", nome, NOTIF_MAX_FONTES); }
  else        { ESP_LOGI(TAG, "'%s' pode mandar notificacoes (vaga %d)", nome, id & 0xFF); }
  return id;
}

void notif_soltar(int id)
{
  travar();
  fonte_t* f = fonte_do_id(id);
  const char* erro = nullptr;
  if (!f)              { erro = "id que nao vale mais"; }
  else if (f->refs <= 0) { erro = "fonte ja solta"; }   // soltou mais vezes do que registrou
  else                 { --f->refs; }
  destravar();
  if (erro) { ESP_LOGE(TAG, "notif_soltar(%d): %s", id, erro); }
}

void notif_publicar(int id, int quantidade, notif_nivel_t nivel, const char* resumo)
{
  notif_publicar_prazo(id, quantidade, nivel, resumo, 0);
}

void notif_publicar_prazo(int id, int quantidade, notif_nivel_t nivel, const char* resumo, uint32_t prazo_ms)
{
  if (quantidade < 0) { quantidade = 0; }

  bool mudou = false;
  travar();
  fonte_t* f = fonte_do_id(id);
  if (f) {
    // O prazo vale para o estado que esta chegando, mudou ele ou nao:
    // republicar com prazo recomeca a contagem; sem prazo, tira.
    f->expira_us = (prazo_ms && quantidade > 0) ? esp_timer_get_time() + (int64_t)prazo_ms * 1000 : 0;
    // Versao so muda quando algo REALMENTE mudou. Sem esta comparacao, um
    // servico que republica o mesmo estado a cada segundo faria a barra de
    // status repintar a cada segundo - o piscar de volta, por um caminho novo.
    mudou = (f->quantidade != quantidade)
         || (f->nivel != nivel)
         || (strncmp(f->resumo, resumo ? resumo : "", NOTIF_RESUMO) != 0);
    if (mudou) {
      f->quantidade = quantidade;
      f->nivel      = nivel;
      snprintf(f->resumo, sizeof(f->resumo), "%s", resumo ? resumo : "");
      ++s_versao;
      f->mudou_em = s_versao;
    }
  }
  destravar();

  // PRIMEIRO PRODUTOR ATIVO DA QUEUE DE EVENTOS - Etapa 2 do docs/ARQUITETURA.md
  // . "mudou" e conferido FORA da secao travada de proposito:
  // sistema_acordar_interface() so poe um evento numa queue diferente e nunca
  // bloqueia, mas nao ha motivo para segurar o mutex deste modulo emprestado
  // por outro (evitar qualquer ordem de trava entre os dois, mesmo que hoje
  // nenhum dos dois pudesse causar problema). Mesh e Trilha (os unicos dois
  // servicos que chamam notif_publicar() hoje) ganham isto de graca, sem
  // precisar saber que esta queue existe.
  if (mudou) { sistema_acordar_interface(); }
}

void notif_silenciar(int id, bool silenciar)
{
  travar();
  fonte_t* f = fonte_do_id(id);
  if (f) { f->silenciada = silenciar; }
  destravar();
}

void notif_associar_app(int id, const char* app_nome)
{
  travar();
  fonte_t* f = fonte_do_id(id);
  if (f && f->app != app_nome) { f->app = app_nome; ++s_versao; }
  destravar();
}

// Apaga os avisos cujo prazo passou (chamar com a trava). Muda a versao, como
// qualquer publicacao: a barra repinta sem o aviso.
static void vencer_prazos(void)
{
  const int64_t agora = esp_timer_get_time();
  for (int i = 0; i < s_n; ++i) {
    fonte_t* f = &s_fontes[i];
    if (!f->usada || !f->expira_us || agora < f->expira_us) { continue; }
    f->expira_us  = 0;
    f->quantidade = 0;
    f->resumo[0]  = '\0';
    ++s_versao;
    f->mudou_em = s_versao;
  }
}

uint32_t notif_versao(void)
{
  travar();
  vencer_prazos();
  const uint32_t v = s_versao;
  destravar();
  return v;
}

bool notif_houve_novidade_sonora(void)
{
  travar();
  bool tocar = false;
  for (int i = 0; i < s_n; ++i) {
    fonte_t* f = &s_fontes[i];
    if (!f->usada) { continue; }
    // Compara SEMPRE contra o ultimo valor visto por ESTA funcao - nao o
    // total agregado (isso viveu em kernel/core.cpp, e nao
    // dava para saber qual fonte tinha mudado). Atualiza o "ultimo visto"
    // de toda fonte usada, silenciada ou nao: assim, se o usuario religar o
    // som de uma fonte que subiu enquanto estava muda, isso NAO conta como
    // novidade retroativa - so o que subir DAQUI PARA FRENTE toca.
    if (f->quantidade > f->quantidade_no_ultimo_beep && !f->silenciada) {
      tocar = true;
    }
    f->quantidade_no_ultimo_beep = f->quantidade;
  }
  destravar();
  return tocar;
}

// 'a' vem antes de 'b' na barra? Mais grave primeiro; no empate, a mais recente.
static bool antes(const fonte_t* a, const fonte_t* b)
{
  if (a->nivel != b->nivel) { return a->nivel > b->nivel; }
  return a->mudou_em > b->mudou_em;
}

static void copiar(notif_item_t* saida, const fonte_t* f)
{
  saida->nome       = f->nome;
  saida->app        = f->app;
  saida->quantidade = f->quantidade;
  saida->nivel      = f->nivel;
  snprintf(saida->resumo, sizeof(saida->resumo), "%s", f->resumo);
}

int notif_listar(notif_item_t* saida, int max)
{
  if (!saida || max <= 0) { return 0; }
  int ordem[NOTIF_MAX_FONTES];
  int n = 0;
  travar();
  vencer_prazos();
  for (int k = 0; k < s_n; ++k) {
    const fonte_t* f = &s_fontes[k];
    if (!f->usada || f->quantidade <= 0) { continue; }
    // Insercao ordenada: NOTIF_MAX_FONTES no maximo, nao vale um qsort.
    int j = n++;
    while (j > 0 && antes(f, &s_fontes[ordem[j - 1]])) { ordem[j] = ordem[j - 1]; --j; }
    ordem[j] = k;
  }
  if (n > max) { n = max; }
  for (int i = 0; i < n; ++i) { copiar(&saida[i], &s_fontes[ordem[i]]); }
  destravar();
  return n;
}
