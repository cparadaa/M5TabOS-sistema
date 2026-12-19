// APP: Ajustes - as demais paginas: Data e hora (fuso), Acesso pelo PC, Idioma,
// Tela, Teclado, Grove, Sobre e USB (pendrive), cada uma com o desenho e o toque.
// Partido de app_config.cpp (o app); o que as partes compartilham esta em
// app_config_interno.hpp.

#include "tab5_hora.hpp"
#include "app.h"
#include "tab5_power.hpp"
#include "ajustes.h"
#include "idioma.h"
#include "tab5_wifi.hpp"
#include "tab5_teclado.hpp"
#include "tab5_ui.hpp"
#include "pintura.hpp"
#include "tab5_pendrive.hpp"
#include "tab5_web.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_idf_version.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
#include "app_config_interno.hpp"

static const int PASSO_TELA_S = 5;

// O carimbo do build inteiro (main/carimbo.cmake), e nao o __DATE__ deste
// arquivo - que so mudava quando ESTE arquivo recompilava.
extern "C" const char* const m5tabos_compilado;

// ---- Data e hora (fuso) -------------------------------------------------------
// Os alvos de toque desta pagina (kit_tocado devolve um destes).
enum { HORA_FUSO };

void pag_hora(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char agora[48], fuso[16], assin[80];
  snprintf(agora, sizeof(agora), "%s", tr("relógio sem acerto"));
  fuso_texto(ajustes_fuso_min(), fuso, sizeof(fuso));
  const uint32_t e = tab5_hora_epoch();
  if (e) {
    struct tm t;
    tab5_hora_local(e, &t);
    snprintf(agora, sizeof(agora), "%02d/%02d/%04d  %02d:%02d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min);
  }
  snprintf(assin, sizeof(assin), "hora|%s|%s|%s", agora, fuso, tab5_hora_fonte());
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  int y = CONTEUDO_Y;
  y = kit_grupo(d, a, y, tr("HORA"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Agora (hora local)"), agora);
  y = kit_info(d, a, y, tr("Acertado por"), tab5_hora_fonte());
  y = kit_cartao_fechar(d, a, y);

  y = kit_grupo(d, a, y, tr("FUSO HORÁRIO"));
  kit_cartao_abrir(y);
  y = kit_passo(d, a, y, tr("Fuso horário"), tr("Passos de 30 min"), fuso, HORA_FUSO);
  y = kit_cartao_fechar(d, a, y);
  kit_nota(d, a, y, tr("O fuso só muda a hora mostrada. Sem horário de verão: onde há verão, ajuste "
                       "aqui na troca. O relógio interno, os registros e a malha continuam em UTC."));
}

void toque_hora(int tx, int ty)
{
  int s = 0;
  switch (kit_tocado(tx, ty, &s)) {
    case HORA_FUSO:
      if (s) {
        ajustes_definir_fuso_min((int16_t)(ajustes_fuso_min() + s * 30));
        sistema_pedir_redesenho();
      }
      break;
    default: break;
  }
}

// ---- Acesso pelo PC --------------------------------------------------------
// O SERVIDOR WEB DO SISTEMA num lugar so (services/tab5_web): o endereco e a
// senha, cada app que tem pagina no PC (o catalogo, app_t.no_pc) com a chave
// de abrir ou fechar a parte dele, e Desligar tudo - sem passar app por app.
// Os paineis "No PC" de cada app continuam: este e o mesmo servidor visto de cima.
// Os alvos de toque: Desligar tudo e, a partir de PC_APP, um por app do catalogo.
enum { PC_DESLIGAR, PC_APP };

void pag_pc(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  const char* cat[SISTEMA_APPS_MAX];
  const int nc = tab5_web_catalogo(cat, SISTEMA_APPS_MAX);
  const bool ligado = tab5_web_ligado(), wifi = tab5_wifi_estado() == TAB5_WIFI_CONECTADO;
  char url[64] = "", senha[8] = "", quem[48] = "", assin[160];
  tab5_web_endereco(nullptr, url, sizeof(url));
  tab5_web_senha(senha, sizeof(senha));
  tab5_web_ultimo(quem, sizeof(quem), nullptr);
  int k = snprintf(assin, sizeof(assin), "pc|%d|%d|%s|%s|%s", ligado, wifi, url, senha, quem);
  for (int i = 0; i < nc && k < (int)sizeof(assin) - 2; ++i) { k += snprintf(assin + k, sizeof(assin) - k, "|%d", tab5_web_aberto(cat[i])); }
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  int y = CONTEUDO_Y;
  if (ligado) {
    y = kit_grupo(d, a, y, tr("NO NAVEGADOR DO PC"));
    kit_cartao_abrir(y);
    y = kit_info(d, a, y, tr("Endereço (mesma rede Wi-Fi)"), url, TEMA_DESTAQUE);
    y = kit_info(d, a, y, tr("Senha (qualquer usuário)"), senha, TEMA_SUCESSO);
    y = kit_cartao_fechar(d, a, y);
  }
  y = kit_grupo(d, a, y, wifi ? tr("APPS NO PC") : tr("CONECTE O WI-FI PARA USAR PELO PC"));
  kit_cartao_abrir(y);
  for (int i = 0; i < nc; ++i) {
    const bool aberto = tab5_web_aberto(cat[i]);
    y = kit_chave(d, a, y, tr(cat[i]), aberto ? tr("Aberto no PC") : tr("Fechado"), aberto, PC_APP + i);
  }
  y = kit_cartao_fechar(d, a, y);
  if (ligado) {
    kit_cartao_abrir(y);
    y = kit_acao(d, a, y, tr("Desligar tudo"), TEMA_ALERTA, PC_DESLIGAR);
    y = kit_cartao_fechar(d, a, y);
  }
  char nota[160];
  if (ligado && quem[0]) { snprintf(nota, sizeof(nota), tr("Último acesso de %s. Cada app fecha sozinho após 10 min sem uso."), quem); }
  else { snprintf(nota, sizeof(nota), "%s", tr("Só liga quando você pede, só na rede local e com senha. Cada app fecha sozinho após 10 min sem uso.")); }
  kit_nota(d, a, y, nota);
}

void toque_pc(int tx, int ty)
{
  const char* cat[SISTEMA_APPS_MAX];
  const int nc = tab5_web_catalogo(cat, SISTEMA_APPS_MAX);
  const int id = kit_tocado(tx, ty, nullptr);
  if (id == PC_DESLIGAR) {
    tab5_web_desligar();
    sistema_recado(tr("Acesso pelo PC desligado"));
    sistema_pedir_redesenho();
  } else if (id >= PC_APP && id - PC_APP < nc) {
    const char* app = cat[id - PC_APP];
    if (tab5_web_aberto(app)) { tab5_web_fechar(app); }
    else if (tab5_wifi_estado() != TAB5_WIFI_CONECTADO) { sistema_recado(tr("Conecte o Wi-Fi primeiro")); }
    else if (!tab5_web_abrir_app(app)) { sistema_recado(tr("O servidor não ligou")); }
    sistema_pedir_redesenho();
  }
}

// ---- Idioma ----------------------------------------------------------------
// Uma linha por idioma, cada um com o nome NELE MESMO. Vale na hora: a pagina
// (e a barra de status) repintam inteiras no idioma novo.
// Os alvos de toque: um por idioma, a partir de IDIOMA_0.
enum { IDIOMA_0 };

void pag_idioma(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char assin[16];
  snprintf(assin, sizeof(assin), "idioma|%d", (int)idioma_atual());
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  int y = CONTEUDO_Y;
  y = kit_grupo(d, a, y, tr("IDIOMA"));
  kit_cartao_abrir(y);
  for (int i = 0; i < idioma_n(); ++i) {
    y = kit_escolha(d, a, y, idioma_nome(i), "", idioma_atual() == i, IDIOMA_0 + i);
  }
  y = kit_cartao_fechar(d, a, y);
  kit_nota(d, a, y, tr("A tradução chega aos apps aos poucos: o que ainda não foi traduzido "
                       "continua em português."));
}

void toque_idioma(int tx, int ty)
{
  const int id = kit_tocado(tx, ty, nullptr);
  if (id >= IDIOMA_0 && id - IDIOMA_0 < idioma_n()) {
    idioma_definir(id - IDIOMA_0);
    sistema_pedir_redesenho_completo();   // o titulo e o VOLTAR tambem mudam
  }
}

// ---- Tela ------------------------------------------------------------------
// Os alvos de toque desta pagina (kit_tocado devolve um destes).
enum { TELA_TEMPO, TELA_BLOQUEIO, TELA_PAREDE, TELA_BQ_ESTILO, TELA_RELOGIO };

void pag_tela(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char assin[64], v1[16], v2[16];
  snprintf(v1, sizeof(v1), "%u s", (unsigned)ajustes_tela_s());
  // O relogio EM USO, e nao o gravado: na tela TDDI ele fica no de fabrica
  // (tab5_painel em hal/tab5_power.hpp) e o gravado nao vale.
  snprintf(v2, sizeof(v2), "%d MHz", tab5_power_relogio_dpi());
  snprintf(assin, sizeof(assin), "%s|%s|%d|%d|%d", v1, v2, (int)ajustes_bloqueio(), (int)ajustes_parede(),
           (int)ajustes_bloqueio_estilo());
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  char ajuda[64];
  snprintf(ajuda, sizeof(ajuda), tr("De %d a %d segundos"), AJUSTES_TELA_MIN_S, AJUSTES_TELA_MAX_S);
  // Papel de parede do inicio: tocar a linha passa pelas opcoes em roda.
  static const char* const PAREDE[] = { N_("Sorteio"), N_("Fios"), N_("Ondas"), N_("Teia"), N_("Raios"), N_("Círculos"), N_("Nenhum") };
  const uint8_t pp = ajustes_parede();

  int y = CONTEUDO_Y;
  y = kit_grupo(d, a, y, tr("TELA LIGADA"));
  kit_cartao_abrir(y);
  y = kit_passo(d, a, y, tr("Apagar sem toque"), ajuda, v1, TELA_TEMPO);
  y = kit_chave(d, a, y, tr("Tela de bloqueio"), tr("Ao ligar e ao acordar"), ajustes_bloqueio(), TELA_BLOQUEIO);
  y = kit_cartao_fechar(d, a, y);

  y = kit_grupo(d, a, y, tr("APARÊNCIA"));
  kit_cartao_abrir(y);
  y = kit_ir(d, a, y, tr("Papel de parede do início"), tr(PAREDE[pp]),
             pp == AJUSTES_PAREDE_NENHUM ? TEMA_TEXTO_2 : TEMA_SUCESSO, TELA_PAREDE);
  // Estilo da tela de bloqueio: tocar alterna entre os dois.
  static const char* const BQ_ESTILO[] = { N_("Cartões"), N_("Minimalista") };
  y = kit_ir(d, a, y, tr("Estilo do bloqueio"), tr(BQ_ESTILO[ajustes_bloqueio_estilo() ? 1 : 0]),
             TEMA_SUCESSO, TELA_BQ_ESTILO);
  y = kit_cartao_fechar(d, a, y);

  y = kit_grupo(d, a, y, tr("AVANÇADO"));
  kit_cartao_abrir(y);
  y = kit_passo(d, a, y, tr("Relógio do painel"), tr("80 MHz é o padrão"), v2, TELA_RELOGIO);
  y = kit_cartao_fechar(d, a, y);
  kit_nota(d, a, y, tr("Menor economiza bateria (menos leitura da memória pelo painel), mas reduz "
                       "os quadros por segundo."));
}

void toque_tela(int tx, int ty)
{
  int s = 0;
  switch (kit_tocado(tx, ty, &s)) {
    case TELA_TEMPO:
      if (s) { ajustes_definir_tela_s((uint8_t)(ajustes_tela_s() + s * PASSO_TELA_S)); sistema_pedir_redesenho(); }
      break;
    case TELA_BLOQUEIO:
      ajustes_definir_bloqueio(!ajustes_bloqueio());
      sistema_pedir_redesenho();
      break;
    case TELA_PAREDE:
      ajustes_definir_parede((uint8_t)((ajustes_parede() + 1) % (AJUSTES_PAREDE_NENHUM + 1)));
      sistema_pedir_redesenho();
      break;
    case TELA_BQ_ESTILO:
      ajustes_definir_bloqueio_estilo(ajustes_bloqueio_estilo() ? AJUSTES_BQ_CARTOES : AJUSTES_BQ_MINIMALISTA);
      sistema_pedir_redesenho();
      break;
    case TELA_RELOGIO:
      if (s) {
        // Anda pela tabela de relogios reais do painel (80, 60, 48, 40, 30, 24).
        const int v = tab5_power_relogio_vizinho(tab5_power_relogio_dpi(), s);
        // Aplica primeiro, grava so se deu certo: um valor que o painel recusou
        // nao pode virar o do proximo boot.
        if (tab5_power_relogio_dpi(v)) {
          ajustes_definir_relogio_painel((uint8_t)v);
          sistema_pedir_redesenho_completo();
        }
      }
      break;
    default: break;
  }
}

// ---- Teclado ---------------------------------------------------------------
void pag_teclado(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char sub[48], assin[64];
  est_teclado(sub, sizeof(sub));
  if (tab5_teclado_presente()) {
    snprintf(sub, sizeof(sub), tr("Encaixado (firmware %u)"), (unsigned)tab5_teclado_versao());
  }
  snprintf(assin, sizeof(assin), "%s", sub);
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  int y = kit_grupo(d, a, CONTEUDO_Y, tr("ESTADO"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Estado"), sub, tab5_teclado_presente() ? TEMA_SUCESSO : TEMA_TEXTO);
  y = kit_cartao_fechar(d, a, y);
  kit_nota(d, a, y, tr("O teclado encaixa no ExtPort1 e é reconhecido sozinho: encaixado, "
                       "ele vale nas conversas; sem ele, o teclado da tela."));
}

// ---- Grove -----------------------------------------------------------------
// Os alvos de toque desta pagina.
enum { GROVE_5V };

void pag_grove(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char sub[48], assin[64];
  est_grove(sub, sizeof(sub));
  snprintf(assin, sizeof(assin), "%s|%d", sub, (int)ajustes_grove());
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  int y = kit_grupo(d, a, CONTEUDO_Y, tr("ESTADO"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Estado"), sub);
  y = kit_cartao_fechar(d, a, y);

  y = kit_grupo(d, a, y, tr("OPÇÕES"));
  kit_cartao_abrir(y);
  y = kit_chave(d, a, y, tr("Alimentar o Grove (5V)"),
                ajustes_grove() ? tr("Sempre alimentado") : tr("Desligado: economiza bateria"),
                ajustes_grove(), GROVE_5V);
  y = kit_cartao_fechar(d, a, y);
  kit_nota(d, a, y, tr("Ligado, o módulo do cabo (C6L, GPS) fica sempre alimentado e não reinicia "
                       "a cada uso. Desligado economiza bateria sem nada plugado."));
}

void toque_grove(int tx, int ty)
{
  switch (kit_tocado(tx, ty, nullptr)) {
    case GROVE_5V:
      sistema_grove(!ajustes_grove());
      sistema_pedir_redesenho();
      break;
    default: break;
  }
}

// ---- Sobre -----------------------------------------------------------------
void pag_sobre(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char assin[128], mem[48], ps[48], ativo[32];
  const size_t li = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t lp = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  snprintf(mem, sizeof(mem), tr("%u KB livres"), (unsigned)(li / 1024));
  snprintf(ps, sizeof(ps), tr("%u KB livres"), (unsigned)(lp / 1024));
  const uint32_t s = (uint32_t)(esp_timer_get_time() / 1000000);
  tab5_duracao(s, ativo, sizeof(ativo));
  // O C6 (versao lida quando o Wi-Fi sobe): entra na assinatura para a pagina repintar.
  uint8_t c6[3] = {0, 0, 0}, hv[3];
  const bool c6_sabe = tab5_wifi_c6_versao(&c6[0], &c6[1], &c6[2]);
  const bool c6_nosso = tab5_wifi_c6_nosso();
  tab5_wifi_host_versao(&hv[0], &hv[1], &hv[2]);
  snprintf(assin, sizeof(assin), "%s|%s|%s|%d.%u.%u.%u|%d", mem, ps, ativo,
           c6_sabe, c6[0], c6[1], c6[2], c6_nosso);
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  char sistema[48];
  snprintf(sistema, sizeof(sistema), "M5tabOS %s", esp_app_get_description()->version);
  int y = kit_grupo(d, a, CONTEUDO_Y, tr("SISTEMA"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Sistema"), sistema);
  y = kit_info(d, a, y, tr("Compilado em"), m5tabos_compilado);
  y = kit_info(d, a, y, "ESP-IDF", esp_get_idf_version());
  y = kit_info(d, a, y, tr("Ligado há"), ativo);
  y = kit_cartao_fechar(d, a, y);

  y = kit_grupo(d, a, y, tr("MEMÓRIA"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Memória interna"), mem);
  y = kit_info(d, a, y, "PSRAM", ps);
  y = kit_cartao_fechar(d, a, y);

  // COPROCESSADOR: so informa. O sistema nao atualiza o C6 sozinho nem oferece gravar.
  char fw[48], host[32];
  if (!c6_sabe)      { snprintf(fw, sizeof(fw), "%s", tr("ainda não lido (Wi-Fi desligado)")); }
  else if (c6_nosso) { snprintf(fw, sizeof(fw), tr("%u.%u.%u (M5tabOS)"), c6[0], c6[1], c6[2]); }
  else               { snprintf(fw, sizeof(fw), tr("%u.%u.%u (de fábrica)"), c6[0], c6[1], c6[2]); }
  snprintf(host, sizeof(host), tr("esp_hosted %u.%u.%u"), hv[0], hv[1], hv[2]);
  const char* extras = !c6_sabe ? tr("dependem do firmware do C6")
                     : c6_nosso ? tr("ESP-NOW, economia do C6, farejo e CSI")
                                : tr("desligadas - só o Wi-Fi comum");
  const char* aviso;
  if (!c6_sabe) {
    aviso = tr("Ligue o Wi-Fi para ver a versão do C6.");
  } else if (!c6_nosso) {
    aviso = tr("O firmware do C6 pode ser atualizado para liberar ESP-NOW e a economia de energia. "
               "A atualização é por conta e risco do dono do aparelho: uma gravação interrompida "
               "pode deixar o Wi-Fi sem funcionar até ser regravada pelo conector. "
               "O M5tabOS funciona com o firmware de fábrica.");
  } else if (c6[0] != hv[0] || c6[1] != hv[1]) {
    aviso = tr("Há diferença de versão entre o C6 e o sistema. "
               "Atualizar o C6 é por conta e risco do dono do aparelho.");
  } else {
    aviso = tr("C6 com o firmware do M5tabOS, na mesma versão do sistema.");
  }
  y = kit_grupo(d, a, y, tr("COPROCESSADOR (C6)"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Firmware do C6"), fw);
  y = kit_info(d, a, y, tr("Sistema (P4)"), host);
  y = kit_info(d, a, y, tr("Funções extras"), extras);
  y = kit_cartao_fechar(d, a, y);
  kit_nota(d, a, y, aviso);
}

// ---- USB (pendrive) --------------------------------------------------------
// A tela do pendrive inteira: estado, transferencia, o diario das gravacoes
// guardadas, o resultado da ultima volta e o ajuste de ligar sozinho. O
// trabalho mora no servico (services/tab5_pendrive) - esta pagina so pede e
// mostra, e a pessoa pode sair dela a vontade: o pendrive segue em segundo
// plano. A CONFIRMACAO de devolver sem o computador ter ejetado e daqui.
// Os alvos de toque desta pagina: a acao principal (usar, devolver ou voltar,
// conforme a fase), devolver mesmo assim, ligar sozinho e a lixeira.
enum { USB_PRINCIPAL, USB_FORCAR, USB_SOZINHO, USB_LIXEIRA };
static bool s_usb_confirmar = false;

void pag_usb(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  tab5_pendrive_estado_t e;
  tab5_pendrive_estado(&e);
  tab5_sd_resumo_t r;
  tab5_sd_resumo(&r);
  if (e.fase != PENDRIVE_ATIVO) { s_usb_confirmar = false; }
  // Aberta com um resultado esperando: a pessoa viu - o aviso da barra sai.
  if (e.fase == PENDRIVE_PARADO) { tab5_pendrive_resultado_visto(); }

  // O QUE MOSTRAR
  char estado[64], l2[96] = "", l3[80] = "", fim[96] = "";
  uint16_t cor = TEMA_TEXTO;
  switch (e.fase) {
    case PENDRIVE_PREPARANDO: snprintf(estado, sizeof(estado), tr("Preparando o cartão...")); break;
    case PENDRIVE_DEVOLVENDO: snprintf(estado, sizeof(estado), tr("Devolvendo o cartão...")); break;
    case PENDRIVE_ATIVO:
      if (!e.usb.montado)       { snprintf(estado, sizeof(estado), tr("Esperando o computador")); cor = TEMA_ALERTA; }
      else if (e.usb.suspenso)  { snprintf(estado, sizeof(estado), tr("Computador parado ou cabo solto")); cor = TEMA_ALERTA; }
      else if (e.usb.ativo)     { snprintf(estado, sizeof(estado), tr("Copiando...")); cor = TEMA_DESTAQUE; }
      else                      { snprintf(estado, sizeof(estado), tr("Cartão no computador")); cor = TEMA_SUCESSO; }
      break;
    default:
      snprintf(estado, sizeof(estado), "%s", e.oferta ? tr("Computador conectado") : tr("Desligado"));
      cor = e.oferta ? TEMA_ALERTA : TEMA_TEXTO;
      break;
  }
  if (e.fase == PENDRIVE_ATIVO) {
    char li[24], gr[24];
    tab5_bytes_txt(li, sizeof(li), e.usb.lidos);
    tab5_bytes_txt(gr, sizeof(gr), e.usb.gravados);
    snprintf(l2, sizeof(l2), tr("Lidos %s  ·  gravados %s%s"), li, gr, e.usb.erros ? tr("  ·  ERROS") : "");
  }
  if (e.fase != PENDRIVE_PARADO || r.no_diario) {
    snprintf(l3, sizeof(l3), tr("%u gravação(ões) guardadas (%u de %u KB)"),
             (unsigned)r.no_diario, (unsigned)(r.diario_usado / 1024), (unsigned)(r.diario_total / 1024));
  }
  // DIAGNOSTICO: ate onde o computador chegou, na ordem em que ele faz. E o
  // que diz, num disco que nao aparece, se o problema e no USB (nem
  // reconheceu), no pedido do disco ou na leitura (o sistema dele desistiu).
  char diag[96] = "";
  if (e.fase == PENDRIVE_ATIVO) {
    const tab5_pendrive_usb_t& u = e.usb;
    if (!u.n_config)            { snprintf(diag, sizeof(diag), tr("USB: o computador não reconheceu o aparelho")); }
    else if (!u.n_inquiry)      { snprintf(diag, sizeof(diag), tr("USB: reconheceu, mas não pediu o disco")); }
    else if (!u.n_respostas)    { snprintf(diag, sizeof(diag), tr("USB: pediu o disco %ux, a resposta não chegou"),
                                           (unsigned)u.n_inquiry); }
    else if (!u.n_capacidade)   { snprintf(diag, sizeof(diag), tr("USB: pediu o disco, não o tamanho (resp. %u, últ. 0x%02X)"),
                                           (unsigned)u.n_respostas, (unsigned)u.op_respondido); }
    else if (!u.n_leituras)     { snprintf(diag, sizeof(diag), tr("USB: viu o disco, ainda não leu")); }
    else                        { snprintf(diag, sizeof(diag), tr("USB: %u leitura(s), %u entregue(s), a mais lenta %u ms"),
                                           (unsigned)u.n_cmd_leitura, (unsigned)u.n_leituras_ok,
                                           (unsigned)u.leitura_max_ms); }
    // Parou ha mais de 3 s: diz ONDE - e o que separa um travamento do USB
    // (ou do cartao) do computador que simplesmente parou de pedir.
    if (u.n_config && u.parado_ms >= 3000) {
      switch (u.onde) {
        case PENDRIVE_ESPERA_CARTAO:
          snprintf(diag, sizeof(diag), tr("USB: PARADO no cartão (setor %u)"), (unsigned)u.ultimo_setor); break;
        case PENDRIVE_ESPERA_USB:
          snprintf(diag, sizeof(diag), tr("USB: PARADO no USB, entregando o setor %u (%u/%u)"),
                   (unsigned)u.ultimo_setor, (unsigned)u.n_leituras_ok, (unsigned)u.n_cmd_leitura); break;
        default:
          if (u.n_cmd_leitura) {
            snprintf(diag, sizeof(diag), tr("USB: o computador parou de pedir (%u/%u leituras)"),
                     (unsigned)u.n_leituras_ok, (unsigned)u.n_cmd_leitura);
          }
          break;
      }
    }
    if (u.op_recusado) {
      const size_t k = strlen(diag);
      snprintf(diag + k, sizeof(diag) - k, tr(" · recusou 0x%02X"), (unsigned)u.op_recusado);
    }
  }
  char perdas[64] = "";
  if (r.perdidas) {
    snprintf(perdas, sizeof(perdas), tr("%u gravação(ões) perdidas: memória cheia"), (unsigned)r.perdidas);
  }
  if (e.fase == PENDRIVE_PARADO) {
    switch (e.motivo) {
      case PENDRIVE_RECUSA_APP:        snprintf(fim, sizeof(fim), tr("Feche o app aberto: ele está usando o cartão.")); break;
      case PENDRIVE_RECUSA_EM_USO:     snprintf(fim, sizeof(fim), tr("O cartão estava em uso. Tente de novo.")); break;
      case PENDRIVE_RECUSA_SEM_CARTAO: snprintf(fim, sizeof(fim), tr("Sem cartão SD, ou ele não respondeu.")); break;
      case PENDRIVE_RECUSA_SEM_DIARIO: snprintf(fim, sizeof(fim), tr("Falta a memória interna do pendrive: grave o firmware de novo.")); break;
      case PENDRIVE_RECUSA_USB:        snprintf(fim, sizeof(fim), tr("O USB não iniciou. O cartão continua no Tab5.")); break;
      default:
        if (e.sem_ejetar) {
          // Ver tab5_pendrive.cpp (s_saiu_sem_ejetar): o disco nao aparecer
          // logo da proxima vez e o computador verificando o cartao.
          snprintf(fim, sizeof(fim), tr("Saiu sem ejetar: o computador verifica o cartão antes de abrir."));
        } else if (r.completo) {
          snprintf(fim, sizeof(fim), tr("Última vez: %u gravação(ões) aplicada(s)%s%s"),
                   (unsigned)r.aplicadas, r.conflitos ? tr(", conflito em ") : "",
                   r.conflitos ? tr("arquivo(s) .tab5") : "");
        }
        break;
    }
  }


  char assin[sizeof(s_assin)];
  snprintf(assin, sizeof(assin), "%d|%d|%d|%s|%s|%s|%s|%d|%u|%u|%s|%u|%s", (int)e.fase, (int)e.motivo, (int)s_usb_confirmar,
           estado, l2, l3, fim, (int)ajustes_pendrive(), (unsigned)r.conflitos, (unsigned)r.perdidas, diag,
           (unsigned)ajustes_lixeira_dias(), perdas);
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);

  // ESTADO: o que o cartao esta fazendo e o que ja passou por ele.
  int y = kit_grupo(d, a, CONTEUDO_Y, tr("ESTADO"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Cartão SD como pendrive (USB-C)"), estado, cor);
  if (l2[0])     { y = kit_info(d, a, y, tr("Transferência"), l2); }
  if (l3[0])     { y = kit_info(d, a, y, tr("Diário"), l3, TEMA_TEXTO_2); }
  if (perdas[0]) { y = kit_info(d, a, y, tr("Perdas"), perdas, TEMA_PERIGO); }
  y = kit_cartao_fechar(d, a, y);
  // Frases longas (diagnostico e resultado): em nota, que quebra em linhas.
  if (diag[0]) { y = kit_nota(d, a, y, diag); }
  if (fim[0])  { y = kit_nota(d, a, y, fim); }

  // PENDRIVE: a acao que a fase pede.
  y = kit_grupo(d, a, y, tr("PENDRIVE"));
  if (e.fase == PENDRIVE_ATIVO && s_usb_confirmar) {
    y = kit_nota(d, a, y, tr("O computador não avisou que ejetou. Se ele tiver algo em cache, arquivos "
                                 "podem ficar incompletos. Ejete no computador e o cartão volta sozinho. Já "
                                 "usou \"Remover com segurança\" no Windows? Pode devolver."));
  }
  kit_cartao_abrir(y);
  switch (e.fase) {
    case PENDRIVE_PARADO:
      y = kit_acao(d, a, y, tr("Usar como pendrive"), TEMA_DESTAQUE, USB_PRINCIPAL);
      break;
    case PENDRIVE_ATIVO:
      if (s_usb_confirmar) {
        y = kit_acao(d, a, y, tr("Voltar"), TEMA_DESTAQUE, USB_PRINCIPAL);
        y = kit_acao(d, a, y, tr("Devolver mesmo assim"), TEMA_PERIGO, USB_FORCAR);
      } else {
        y = kit_acao(d, a, y, tr("Devolver o cartão ao Tab5"), TEMA_ALERTA, USB_PRINCIPAL);
      }
      break;
    default:
      y = kit_acao(d, a, y, tr("Aguarde..."), TEMA_TEXTO_3, -1);   // nao responde
      break;
  }
  y = kit_cartao_fechar(d, a, y);
  y = kit_nota(d, a, y, tr("O Tab5 segue usável enquanto isso. O que ele gravar fica na memória interna e "
                           "vai para o cartão na volta. Arquivos e Câmera esperam o cartão. Para terminar, "
                           "ejete o disco no computador."));

  y = kit_grupo(d, a, y, tr("OPÇÕES"));
  kit_cartao_abrir(y);
  y = kit_chave(d, a, y, tr("Ligar sozinho no computador"), tr("Oferece o cartão ao conectar o cabo"),
                ajustes_pendrive(), USB_SOZINHO);
  // LIXEIRA dos discos (app Arquivos): apagar sozinho o que passou de 30 dias.
  y = kit_chave(d, a, y, tr("Esvaziar a lixeira sozinho"), tr("Apaga itens com mais de 30 dias"),
                ajustes_lixeira_dias() != 0, USB_LIXEIRA);
  kit_cartao_fechar(d, a, y);
}

void toque_usb(int tx, int ty)
{
  tab5_pendrive_estado_t e;
  tab5_pendrive_estado(&e);
  switch (kit_tocado(tx, ty, nullptr)) {
    case USB_SOZINHO:
      ajustes_definir_pendrive(!ajustes_pendrive());
      sistema_pedir_redesenho();
      break;
    case USB_LIXEIRA:
      ajustes_definir_lixeira_dias(ajustes_lixeira_dias() ? 0 : 30);   // Desligado <-> 30 dias
      sistema_pedir_redesenho();
      break;
    case USB_PRINCIPAL:
      if (e.fase == PENDRIVE_PARADO) {
        tab5_pendrive_iniciar();
      } else if (e.fase == PENDRIVE_ATIVO) {
        const bool montado = e.usb.montado && !e.usb.ejetado;
        if (!s_usb_confirmar) {
          if (montado) { s_usb_confirmar = true; } else { tab5_pendrive_devolver(); }
        } else {
          s_usb_confirmar = false;   // Voltar
        }
      }
      sistema_pedir_redesenho();
      break;
    case USB_FORCAR:
      if (e.fase == PENDRIVE_ATIVO && s_usb_confirmar) {
        ESP_LOGW("ajustes", "cartao devolvido sem ejecao do computador");
        s_usb_confirmar = false;
        tab5_pendrive_devolver();
        sistema_pedir_redesenho();
      }
      break;
    default: break;
  }
}
