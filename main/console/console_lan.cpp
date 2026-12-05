// Comandos do console - ANALISE DA REDE: lan (services/tab5_lan).
// (Partido de console.cpp; a tabela COMANDOS e a ajuda continuam la.)

#include "tab5_lan.hpp"
#include "tab5_hora.hpp"
#include "console/console_interno.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdlib>
#include <cstring>

#define ESPERA_INICIO_MS 1500   // o pedido liga na interface; espera ele aparecer no estado

// Os textos das fases, na ordem de tab5_lan_fase_t.
static const char* nome_fase(tab5_lan_fase_t f)
{
  switch (f) {
    case LAN_ANALISANDO: return tr("analisando");
    case LAN_PRONTA:     return tr("pronta");
    case LAN_CANCELADA:  return tr("cancelada");
    case LAN_ERRO:       return tr("erro");
    default:             return tr("parada");
  }
}

// O texto do modo (a acao atual ou a ultima).
static const char* nome_modo(tab5_lan_modo_t m)
{
  switch (m) {
    case LAN_M_PORTAS:    return tr("portas");
    case LAN_M_QUALIDADE: return tr("qualidade");
    default:              return tr("analise");
  }
}

// "dd/mm hh:mm" no fuso local, ou "-" sem relogio.
static void quando_texto(uint32_t quando, char* out, size_t n)
{
  if (!quando) { snprintf(out, n, "-"); return; }
  struct tm t;
  tab5_hora_local(quando, &t);
  snprintf(out, n, "%02d/%02d %02d:%02d", t.tm_mday, t.tm_mon + 1, t.tm_hour, t.tm_min);
}

static void imprimir_estado(void)
{
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  char quando[16];
  quando_texto(e.quando, quando, sizeof(quando));
  printf(tr("lan: %s%s\n"), nome_fase(e.fase), e.ativo ? "" : tr(" (servico parado)"));
  printf(tr("  modo        %s\n"), nome_modo(e.modo));
  if (e.fase == LAN_ANALISANDO) { printf(tr("  etapa       %s (%u%%)\n"), e.etapa, (unsigned)e.pct); }
  printf(tr("  quando      %s\n"), quando);
  printf(tr("  aparelhos   %d\n"), e.n_aparelhos);
  printf(tr("  redes       %d em volta\n"), e.n_vizinhas);
  if (e.tem_anterior) {
    printf(tr("  historico   %d novos, %d sumidos, %d mudaram de IP\n"), e.n_novos, e.n_sumidos, e.n_mudou_ip);
  }
  if (e.parcial)    { printf("%s", tr("  rede maior que /24: so o /24 do aparelho foi varrido\n")); }
  if (e.isolamento) { printf("%s", tr("  so o gateway respondeu: a rede pode isolar os aparelhos\n")); }
  if (e.fase == LAN_PRONTA) { printf(tr("  relatorio   %s\n"), e.salvo ? tr("salvo no cartao") : tr("so na memoria")); }
  if (e.erro[0]) { printf(tr("  erro        %s\n"), e.erro); }
}

static void imprimir_resumo(void)
{
  tab5_lan_resumo_t r;
  if (!tab5_lan_resumo(&r)) { printf("%s", tr("nenhuma analise ainda ('lan analisar')\n")); return; }
  printf(tr("  rede        %s\n"), r.ssid[0] ? r.ssid : "-");
  printf(tr("  ponto       %02x:%02x:%02x:%02x:%02x:%02x  canal %u%s  %d dBm  %s  %s  %s\n"),
         r.bssid[0], r.bssid[1], r.bssid[2], r.bssid[3], r.bssid[4], r.bssid[5], (unsigned)r.canal,
         r.canal2 ? "+" : "", (int)r.rssi, r.autenticacao[0] ? r.autenticacao : "-",
         r.padrao[0] ? r.padrao : "-", r.pais[0] ? r.pais : "-");
  printf(tr("  IP          %s/%d  gateway %s\n"), r.ip, r.prefixo, r.gateway);
  printf(tr("  DNS         %s  %s\n"), r.dns[0][0] ? r.dns[0] : "-", r.dns[1]);
  printf(tr("  MAC         %02x:%02x:%02x:%02x:%02x:%02x\n"), r.mac[0], r.mac[1], r.mac[2], r.mac[3], r.mac[4], r.mac[5]);
  printf(tr("  IP publico  %s\n"), r.ip_publico[0] ? r.ip_publico : "-");
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  if (e.duracao_ms && e.fase != LAN_ANALISANDO) { printf(tr("  levou       %u s\n"), (unsigned)((e.duracao_ms + 500) / 1000)); }
}

// As listas que os comandos imprimem sao temporarias (lista_tmp,
// console_interno.hpp): existem so durante o comando.
static void imprimir_redes(void)
{
  lista_tmp<tab5_wifi_vizinha_t> viz(TAB5_WIFI_MAX_VIZINHAS);
  if (!viz.ok()) { console_sem_memoria(); return; }
  const int n = tab5_lan_vizinhas(viz.dados(), viz.max());
  if (n == 0) { printf("%s", tr("nenhuma rede em volta (rode 'lan analisar')\n")); return; }
  for (int i = 0; i < n; ++i) {
    const tab5_wifi_vizinha_t& v = viz[i];
    printf("%02x:%02x:%02x:%02x:%02x:%02x  can %2u%s  %4d dBm  %-10s %-9s %s\n", v.bssid[0], v.bssid[1], v.bssid[2],
           v.bssid[3], v.bssid[4], v.bssid[5], (unsigned)v.canal, v.canal2 ? "+" : " ", (int)v.rssi,
           v.autenticacao, v.padrao, v.ssid);
  }
}

// As portas abertas em texto compacto ("22,80,443"); "-" = nenhuma aberta; "?" =
// nao verificadas (so a acao PORTAS sabe).
static void portas_texto(const tab5_lan_aparelho_t& a, char* out, size_t n)
{
  if (!(a.flags & LAN_F_PORTAS)) { snprintf(out, n, "?"); return; }
  size_t pos = 0;
  out[0] = '\0';
  for (int i = 0; i < TAB5_LAN_N_PORTAS; ++i) {
    if (!(a.portas & (1u << i))) { continue; }
    const int w = snprintf(out + pos, n - pos, "%s%u", pos ? "," : "", (unsigned)TAB5_LAN_PORTAS[i]);
    if (w < 0 || (size_t)w >= n - pos) { break; }   // acabou o espaco: corta aqui
    pos += (size_t)w;
  }
  if (pos == 0) { snprintf(out, n, "-"); }
}

static void imprimir_aparelhos(void)
{
  lista_tmp<tab5_lan_aparelho_t> aps(TAB5_LAN_APARELHOS_MAX);
  if (!aps.ok()) { console_sem_memoria(); return; }
  const int n = tab5_lan_aparelhos(aps.dados(), aps.max());
  if (n == 0) { printf("%s", tr("nenhum aparelho (rode 'lan analisar')\n")); return; }
  for (int i = 0; i < n; ++i) {
    const tab5_lan_aparelho_t& a = aps[i];
    const char* fab = (a.flags & LAN_F_MAC_PRIVADO) ? tr("MAC privado") : (a.fabricante[0] ? a.fabricante : "-");
    char portas[48];
    portas_texto(a, portas, sizeof(portas));
    printf("%-15s %02x:%02x:%02x:%02x:%02x:%02x  %-16s %-14s %-24s %s", a.ip, a.mac[0], a.mac[1], a.mac[2], a.mac[3],
           a.mac[4], a.mac[5], fab, tab5_lan_tipo_nome(a.tipo), portas, a.nome[0] ? a.nome : "-");
    if (a.detalhe[0]) { printf("  (%s)", a.detalhe); }
    if (a.flags & LAN_F_NOVO) { printf("  %s", tr("[NOVO]")); }
    if (a.flags & LAN_F_MUDOU_IP) { printf(tr("  [IP antes: %s]"), a.ip_antes); }
    printf("\n");
    ceder(i);
  }
}

static void imprimir_relatorios(void)
{
  tab5_lan_arquivo_t lista[TAB5_LAN_ARQUIVOS_MAX];
  const int n = tab5_lan_arquivos(lista, TAB5_LAN_ARQUIVOS_MAX);
  if (n == 0) { printf("%s", tr("nenhum relatorio no cartao\n")); return; }
  for (int i = 0; i < n; ++i) {
    char quando[16];
    quando_texto(lista[i].quando, quando, sizeof(quando));
    printf(tr("%s  %s  %d aparelhos  %s\n"), lista[i].id, quando, lista[i].n, lista[i].ssid);
  }
}

// lan analisar: so pede (nao bloqueia) e mostra o estado; 'lan' acompanha.
static void analisar(void)
{
  printf("%s", tr("analise so redes suas ou com permissao.\n"));
  if (!tab5_lan_analisar()) {
    tab5_lan_estado_t e;
    tab5_lan_estado(&e);
    printf(tr("nao analisou: %s\n"), e.recusa[0] ? e.recusa : tr("sem vaga"));
    return;
  }
  // O pedido liga na tarefa da interface: espera o estado mudar para mostrar algo util.
  tab5_lan_estado_t e;
  for (int ms = 0; ms < ESPERA_INICIO_MS; ms += 50) {
    tab5_lan_estado(&e);
    if (e.ativo) { break; }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  imprimir_estado();
  printf("%s", tr("acompanhe com 'lan'; 'lan parar' cancela\n"));
}

// lan portas [sim]: abre conexoes em 24 portas de cada aparelho. Sem "sim" so mostra
// o aviso; com "sim" pede (nao bloqueia, ~1 min).
static void portas(int argc, char** argv)
{
  if (argc < 3 || !eh(argv[2], "sim")) {
    printf("%s", tr("Verificar portas abre conexoes em 24 portas de cada aparelho (cerca de 1 min). "
                    "Em rede de empresa isso pode disparar alarme de seguranca. "
                    "So faca em rede sua ou com permissao.\n"));
    printf("%s", tr("use: lan portas sim\n"));
    return;
  }
  if (!tab5_lan_verificar_portas()) {
    tab5_lan_estado_t e;
    tab5_lan_estado(&e);
    printf(tr("nao verificou: %s\n"), e.recusa[0] ? e.recusa : tr("sem vaga"));
    return;
  }
  printf("%s", tr("verificando portas; acompanhe com 'lan'; 'lan parar' cancela\n"));
}

// Um resultado de ping em uma linha: "min/med/max ms  jitter  perda".
static void imprimir_ping(const char* rotulo, const tab5_rede_ping_t& p)
{
  const int perda = p.enviados > 0 ? (p.enviados - p.recebidos) * 100 / p.enviados : 0;
  printf(tr("  %-12s %.1f/%.1f/%.1f ms  jitter %.1f ms  perda %d%% (%d de %d)\n"), rotulo, (double)p.min,
         (double)p.med, (double)p.max, (double)p.jitter, perda, p.recebidos, p.enviados);
}

// lan qualidade ver: o resultado do ultimo teste.
static void imprimir_qualidade(void)
{
  tab5_lan_qualidade_t q;
  if (!tab5_lan_qualidade(&q)) { printf("%s", tr("nenhum teste de qualidade ainda ('lan qualidade')\n")); return; }
  char quando[16];
  quando_texto(q.quando, quando, sizeof(quando));
  printf(tr("  quando      %s\n"), quando);
  imprimir_ping(tr("gateway"), q.ping_gw);
  char alvo[32];
  snprintf(alvo, sizeof(alvo), "%s", q.inet_alvo[0] ? q.inet_alvo : tr("internet"));
  imprimir_ping(alvo, q.ping_inet);
  if (q.dns_ms >= 0) {
    printf(tr("  DNS         %d ms (maior %d ms)\n"), q.dns_ms, q.dns_max_ms);
  } else {
    printf("%s", tr("  DNS         falhou\n"));
  }
  printf(tr("  caminho     %d saltos%s\n"), q.n_saltos, q.chegou ? "" : tr(" (nao chegou ao destino)"));
  for (int i = 0; i < q.n_saltos && i < TAB5_LAN_SALTOS_MAX; ++i) {
    if (q.saltos[i].ms >= 0) {
      printf("  %2d  %-15s %d ms\n", i + 1, q.saltos[i].ip, q.saltos[i].ms);
    } else {
      printf("  %2d  *\n", i + 1);
    }
  }
  if (q.down_kbps) {
    printf(tr("  download    %u kbit/s (%u bytes em %u ms)\n"), (unsigned)q.down_kbps,
           (unsigned)q.down_bytes, (unsigned)q.down_ms);
  } else {
    printf(tr("  download    falhou: %s\n"), q.erro_vel[0] ? q.erro_vel : "-");
  }
  printf("%s", tr("  (o maximo que o Tab5 recebe pelo Wi-Fi 2,4 GHz; nao e a velocidade do seu plano)\n"));
}

// lan qualidade: pede o teste (nao bloqueia, ~30 s). 'lan qualidade ver' mostra o resultado.
static void qualidade(int argc, char** argv)
{
  if (argc >= 3 && eh(argv[2], "ver")) { imprimir_qualidade(); return; }
  if (!tab5_lan_testar_qualidade()) {
    tab5_lan_estado_t e;
    tab5_lan_estado(&e);
    printf(tr("nao testou: %s\n"), e.recusa[0] ? e.recusa : tr("sem vaga"));
    return;
  }
  printf("%s", tr("testando a qualidade; acompanhe com 'lan'; depois 'lan qualidade ver'\n"));
}

// lan historico: o que mudou desde a analise anterior desta rede.
static void imprimir_historico(void)
{
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  if (!e.tem_anterior) { printf("%s", tr("sem analise anterior desta rede para comparar\n")); return; }
  lista_tmp<tab5_lan_aparelho_t> aps(TAB5_LAN_APARELHOS_MAX);
  lista_tmp<tab5_lan_sumido_t>   sumidos(TAB5_LAN_SUMIDOS_MAX);
  if (!aps.ok() || !sumidos.ok()) { console_sem_memoria(); return; }
  const int n = tab5_lan_aparelhos(aps.dados(), aps.max());
  printf(tr("novos (%d):\n"), e.n_novos);
  for (int i = 0; i < n; ++i) {
    const tab5_lan_aparelho_t& a = aps[i];
    if (a.flags & LAN_F_NOVO) { printf("  %-15s %-14s %s\n", a.ip, tab5_lan_tipo_nome(a.tipo), a.nome[0] ? a.nome : "-"); }
  }
  const int ns = tab5_lan_sumidos(sumidos.dados(), sumidos.max());
  printf(tr("sumidos (%d):\n"), e.n_sumidos);
  for (int i = 0; i < ns; ++i) {
    const tab5_lan_sumido_t& s = sumidos[i];
    printf("  %-15s %02x:%02x:%02x:%02x:%02x:%02x  %-14s %s\n", s.ip, s.mac[0], s.mac[1], s.mac[2], s.mac[3], s.mac[4],
           s.mac[5], tab5_lan_tipo_nome(s.tipo), s.nome[0] ? s.nome : "-");
  }
  printf(tr("mudaram de IP (%d):\n"), e.n_mudou_ip);
  for (int i = 0; i < n; ++i) {
    const tab5_lan_aparelho_t& a = aps[i];
    if (a.flags & LAN_F_MUDOU_IP) { printf("  %s -> %s  %s\n", a.ip_antes, a.ip, a.nome[0] ? a.nome : "-"); }
  }
}

// LAN - a analise da rede do sistema (services/tab5_lan), pela serial.
void c_lan(int argc, char** argv)
{
  if (argc == 1 || eh(argv[1], "estado")) { imprimir_estado(); return; }
  if (eh(argv[1], "analisar")) { analisar(); return; }
  if (eh(argv[1], "parar"))    { tab5_lan_parar(); return; }
  if (eh(argv[1], "resumo"))   { imprimir_resumo(); return; }
  if (eh(argv[1], "redes"))    { imprimir_redes(); return; }
  if (eh(argv[1], "aparelhos")) { imprimir_aparelhos(); return; }
  if (eh(argv[1], "portas"))    { portas(argc, argv); return; }
  if (eh(argv[1], "qualidade")) { qualidade(argc, argv); return; }
  if (eh(argv[1], "historico")) { imprimir_historico(); return; }
  if (eh(argv[1], "relatorios")) { imprimir_relatorios(); return; }
  if (argc >= 3 && eh(argv[1], "apagar")) {
    const bool tudo = eh(argv[2], "tudo");
    printf("%s", tab5_lan_apagar(tudo ? nullptr : argv[2])
                   ? tr("apagado\n")
                   : tr("nao apagou (id inexistente, ou o cartao esta emprestado ao computador)\n"));
    return;
  }
  mostrar_uso("lan");
}
