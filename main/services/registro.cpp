#include "registro.h"
#include "tab5_power.hpp"
#include "tab5_sensores.hpp"
#include "tab5_mesh.hpp"
#include <time.h>
#include "tab5_sd.hpp"
#include "tab5_hora.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "registro";

// Uma amostra por minuto: uma descarga completa (5 a 15 horas) rende de 300 a
// 900 pontos, resolucao de sobra para tracar a curva e calibrar a bateria.
// A cada 10 minutos vai para o cartao.
static const uint32_t AMOSTRA_MS = 60000;
static const int      LOTE       = 5;       // amostras por descarga (era 10; o grafico HOJE do app Energia le daqui)
static const int      CAPACIDADE = 32;      // folga: se o cartao falhar, segura mais

typedef struct {
  uint32_t t;        // segundos desde o boot
  uint32_t epoch;    // hora real UTC da amostra; 0 = relogio nao acertado
  float    volts;
  float    mA;
  float    mW;
  int16_t  pct;
  int16_t  mhz;
  uint8_t  repouso;
  float    temp;     // silicio do P4, -273 quando nao medido
  char     app[12];
} amostra_t;

static amostra_t s_buf[CAPACIDADE];
static int       s_n = 0;
static uint32_t  s_gravadas = 0;
static uint32_t  s_falhas = 0;
static char      s_app[12] = "home";

void registro_app_atual(const char* nome)
{
  // Copia por valor: o ponteiro do app pode morrer quando ele fecha.
  snprintf(s_app, sizeof(s_app), "%s", nome ? nome : "home");
}

void registro_estado(int* na_ram, uint32_t* gravadas, uint32_t* falhas)
{
  if (na_ram)   { *na_ram   = s_n; }
  if (gravadas) { *gravadas = s_gravadas; }
  if (falhas)   { *falhas   = s_falhas; }
}

// ---------------------------------------------------------------------------
// SAUDE DAS TAREFAS E DO HEAP - ver a explicacao completa em registro.h.
// ---------------------------------------------------------------------------
// Ate 32 tarefas simultaneas - o mesmo teto que o app Tarefas ja usa
// (tarefas/app_tarefas.cpp). Repetido aqui em vez de compartilhado de
// proposito: e uma CONSTANTE, nao um estado, e as duas leituras sao
// independentes uma da outra - o app pode nao estar nem aberto.
// (O instantaneo de tarefas em tarefas.csv, a cada descarga, saiu em
// o monitor do sistema (services/tab5_monitor) mede as tarefas a
// cada segundo, com picos e eventos, e grava no cartao o que importa.)

// UM ARQUIVO POR DIA, COM A HORA REAL. Ate aqui era um
// energia.csv unico, crescendo desde sempre, com o tempo em segundos desde o
// BOOT - impossivel recortar "o dia" dele. Agora:
//   Sistema/energia/energia-AAAA-MM-DD.csv   (data LOCAL - o dia de quem usa)
//   ENE3,<epoch UTC>,<HH:MM local>,<V>,<mA>,<mW>,<pct>,<MHz>,<repouso>,<temp>,<app>
// Sem relogio acertado (sem GPS/malha desde o boot) as amostras vao para
// energia-sem-data.csv, com epoch 0. O energia.csv antigo fica no cartao,
// intocado.
static void nome_do_dia(uint32_t epoch, char* out, size_t tam)
{
  tab5_hora_nome_do_dia(epoch, "energia-", ".csv", out, tam);
}

// Pelo gravador do sistema (hal/tab5_sd.hpp): cada amostra vira uma linha
// entregue na hora; montar, abrir e escrever e com a tarefa "cartao". O
// cabecalho vai junto e so e escrito se o arquivo do dia estiver vazio.
static void descarregar(void)
{
  if (s_n == 0) { return; }
  int ok = 0;
  for (int i = 0; i < s_n; ++i) {
    const amostra_t* a = &s_buf[i];
    char nome[32];
    nome_do_dia(a->epoch, nome, sizeof(nome));
    char hora[8] = "--:--";
    if (a->epoch) { struct tm lt; tab5_hora_local(a->epoch, &lt); snprintf(hora, sizeof(hora), "%02d:%02d", lt.tm_hour, lt.tm_min); }
    char linha[160];
    snprintf(linha, sizeof(linha), "ENE3,%lu,%s,%.3f,%.1f,%.1f,%d,%d,%d,%.1f,%s\n",
             (unsigned long)a->epoch, hora, a->volts, a->mA, a->mW,
             (int)a->pct, (int)a->mhz, (int)a->repouso, a->temp, a->app);
    if (tab5_sd_anexar(TAB5_SD_ENERGIA, nome, linha,
                       "tipo,epoch,hora,volts,mA,mW,pct,mhz,repouso,temp_c,app\n")) { ++ok; }
  }
  if (ok == 0) { s_falhas++; return; }
  s_gravadas += ok;
  s_n = 0;
}

// Uma linha ENE3 do arquivo do dia vira o minuto dela em 'd'. Linha de outro
// formato, anterior a 't0' ou depois das 24 h e ignorada.
static void ler_arquivo_dia(registro_dia_t* d, const char* nome)
{
  FILE* f = tab5_sd_abrir(TAB5_SD_ENERGIA, nome, "r");
  if (!f) { return; }
  char linha[160];
  while (fgets(linha, sizeof(linha), f)) {
    unsigned long ep; char hora[8]; float v, ma, mw, temp; int pct, mhz, rep;
    if (sscanf(linha, "ENE3,%lu,%7[^,],%f,%f,%f,%d,%d,%d,%f", &ep, hora, &v, &ma, &mw, &pct, &mhz, &rep, &temp) < 9) { continue; }
    if (ep < d->t0) { continue; }
    const uint32_t m = ((uint32_t)ep - d->t0) / 60;
    if (m >= REGISTRO_MIN_DIA) { continue; }
    d->tem[m] = rep ? 2 : 1;
    d->v[m] = v; d->ma[m] = ma; d->temp[m] = temp;
    d->pct[m] = (int8_t)((pct >= 0 && pct <= 100) ? pct : -1);
  }
  fclose(f);
}

bool registro_ler_dia(registro_dia_t* d, uint32_t t0)
{
  memset(d, 0, sizeof(*d));
  d->t0 = t0;
  if (!t0 || !tab5_sd_montar()) { return false; }
  // A janela de 24 h pode atravessar a meia-noite: o dia de t0 e o de hoje
  // (o mesmo arquivo, se nao atravessou, e lido uma vez so).
  char nome_t0[40], nome_hoje[40];
  nome_do_dia(t0, nome_t0, sizeof(nome_t0));
  nome_do_dia((uint32_t)time(nullptr), nome_hoje, sizeof(nome_hoje));
  ler_arquivo_dia(d, nome_t0);
  if (strcmp(nome_t0, nome_hoje) != 0) { ler_arquivo_dia(d, nome_hoje); }
  tab5_sd_desmontar();
  return true;
}

// SEM TAREFA PROPRIA: uma amostra por minuto nao paga 4 KB de pilha parada.
// Pega carona na tarefa "cartao" (tab5_sd_carona), que ja acorda a cada 1 s e
// e quem grava no cartao de qualquer jeito; aqui so se conta o minuto.
static void registro_na_carona(void)
{
  static int64_t proxima_us = esp_timer_get_time() + (int64_t)AMOSTRA_MS * 1000;
  const int64_t agora_us = esp_timer_get_time();
  if (agora_us < proxima_us) { return; }
  proxima_us += (int64_t)AMOSTRA_MS * 1000;
  if (proxima_us <= agora_us) { proxima_us = agora_us + (int64_t)AMOSTRA_MS * 1000; }   // atrasou demais: recomeca
  {
    // Le do CACHE, nunca do I2C: o barramento e da tarefa de interface, que
    // atualiza este valor a cada segundo. Ir ao I2C daqui reproduziria a
    // corrida que ja nos custou uma tarde (tensao alternando 4.37/8.37V).
    tab5_medida_t m = tab5_power_ultima();

    if (s_n >= CAPACIDADE) {
      // Buffer cheio (cartao ausente ha muito tempo): descarta a mais antiga.
      // Perder o passado distante e melhor que perder o presente.
      memmove(&s_buf[0], &s_buf[1], sizeof(amostra_t) * (CAPACIDADE - 1));
      s_n = CAPACIDADE - 1;
    }

    amostra_t* a = &s_buf[s_n++];
    a->t       = pdTICKS_TO_MS(xTaskGetTickCount()) / 1000;
    a->epoch = tab5_hora_epoch();
    a->volts   = m.volts;
    a->mA      = m.mA;
    a->mW      = m.mW;
    a->pct     = (int16_t)m.pct;
    a->mhz     = (int16_t)tab5_power_cpu_mhz();
    a->repouso = tab5_power_em_repouso() ? 1 : 0;
    { float c; a->temp = tab5_sensores_temp(&c) ? c : -273.0f; }
    snprintf(a->app, sizeof(a->app), "%s", s_app);

    // Descarrega SO no lote. Nao ha gravacao antecipada de propriedade: durante
    // o desenvolvimento a placa reinicia a cada upload, e uma gravacao logo no
    // primeiro minuto encheria o arquivo de amostras soltas de sessoes que
    // duraram segundos. Para saber se o registro esta vivo sem esperar dez
    // minutos, olhe o app Energia - ele mostra quantas amostras estao na RAM.
    //
    // COM A BATERIA NO FIM, O LOTE VIRA UM - e nem toda amostra vale igual.
    //
    // A dez minutos por descarga, um desligamento por bateria leva embora ate
    // dez amostras. E logo AQUELAS dez: o fim da descarga e onde a tensao
    // despenca, o joelho da curva, a unica parte que diz quanto tempo ainda
    // resta quando a resposta importa. O resto do arquivo tem centenas de
    // amostras de bateria cheia, que se parecem todas.
    //
    // Abaixo de 15% o aparelho pode desligar a qualquer minuto, e ai o custo de
    // gravar toda vez (uma montagem de cartao por minuto) fica barato perto de
    // perder o unico trecho que nao da para reproduzir sem descarregar a
    // bateria inteira de novo.
    const bool no_fim = (m.pct >= 0 && m.pct < 15);
    if (s_n >= (no_fim ? 1 : LOTE)) { descarregar(); }
  }
}

void registro_iniciar(void)
{
  // Uma vez por minuto le o cache de energia e, de lote em lote, entrega as
  // linhas ao gravador - tudo dentro da tarefa "cartao".
  tab5_sd_carona(registro_na_carona);
  ESP_LOGI(TAG, "no ar: amostra a cada %lus, descarga a cada %d amostras",
           (unsigned long)(AMOSTRA_MS / 1000), LOTE);
}

// ---------------------------------------------------------------------------
// RESUMOS DO DIA (o app Energia so desenha)
// ---------------------------------------------------------------------------
void registro_resumo_24h(const registro_dia_t* dia, const tab5_ponto_t* ram, int n_ram,
                         uint32_t agora, registro_pontos_t* p)
{
  p->n = 0;
  if (!dia || !dia->t0) { return; }
  int ultimo = -1000;
  for (int m = 0; m < REGISTRO_MIN_DIA; ++m) {
    if (!dia->tem[m]) { continue; }
    const int k = p->n++;
    p->x[k] = (float)m / REGISTRO_MIN_DIA;
    p->v[k] = dia->v[m]; p->ma[k] = dia->ma[m]; p->temp[k] = dia->temp[m]; p->pct[k] = dia->pct[m];
    p->rep[k] = dia->tem[m];
    p->quebra[k] = (m - ultimo) > 3;   // buraco de mais de 3 min: aparelho desligado
    p->t[k] = m;
    ultimo = m;
  }
  // O QUE O CARTAO AINDA NAO TEM: o registro grava em lotes de 5 min, entao
  // completa com o anel da RAM, do minuto seguinte ao ultimo gravado ate
  // agora. O anel nao guarda o repouso; esses poucos minutos contam como
  // tela acesa (o app esta aberto, afinal).
  if (!agora) { return; }
  for (int i = 0; i < n_ram; ++i) {
    const uint32_t ep = agora - (uint32_t)((n_ram - 1 - i) * TAB5_HIST_SEG);
    if (ep < dia->t0) { continue; }
    const int m = (int)((ep - dia->t0) / 60);
    if (m <= ultimo || m >= REGISTRO_MIN_DIA || p->n >= REGISTRO_MIN_DIA) { continue; }
    const int k = p->n++;
    p->x[k] = (float)m / REGISTRO_MIN_DIA;
    p->v[k] = ram[i].volts; p->ma[k] = ram[i].mA; p->temp[k] = ram[i].temp; p->pct[k] = (int8_t)ram[i].pct;
    p->rep[k] = 0;
    p->quebra[k] = (m - ultimo) > 3;
    p->t[k] = m;
    ultimo = m;
  }
}

// Cada ponto das 24 h vale um minuto: mAh = mA / 60.
void registro_resumo_horas(const registro_pontos_t* p, registro_horas_t* r)
{
  memset(r, 0, sizeof(*r));
  for (int i = 0; i < p->n; ++i) {
    registro_hora_t* h = &r->horas[p->t[i] / 60];
    h->tem = true;
    const bool tela = (p->rep[i] != 2);
    if (tela) { ++h->min_tela; ++r->tot_min_tela; }
    if (p->ma[i] < 0) {
      const float mah = -p->ma[i] / 60.0f;
      if (tela) { h->tela += mah; } else { h->repouso += mah; }
      r->tot_gasto += mah;
      r->tot_wh += p->v[i] * mah / 1000.0f;
    } else {
      h->carga += p->ma[i] / 60.0f;
      r->tot_carga += p->ma[i] / 60.0f;
    }
  }
}
