// Comandos do console - RADIO ONLINE: webradio (services/tab5_webradio).
// (Partido de console.cpp; a tabela COMANDOS e a ajuda continuam la.)

#include "tab5_webradio.hpp"
#include "console/console_interno.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cctype>
#include <cstdlib>
#include <cstring>

#define ESPERA_BUSCA_MS      12000
#define ESPERA_FAVORITAS_MS  6000

// A lista que o comando mostra ou de onde tira a estacao e temporaria (lista_tmp,
// console_interno.hpp): existe so durante o comando.

static const char* const FASES[] = {
  "parada", "conectando", "bufferizando", "tocando", "pausada", "reconectando", "erro",
};

// Todos os campos do estado, em linhas legiveis.
static void imprimir_estado(void)
{
  tab5_webradio_estado_t e;
  tab5_webradio_estado(&e);
  const char* fase = (unsigned)e.fase < sizeof(FASES) / sizeof(FASES[0]) ? FASES[e.fase] : "?";
  printf(tr("webradio: %s%s\n"), fase, e.ativo ? "" : tr(" (servico parado)"));
  printf(tr("  estacao   %s%s%s%s\n"), e.nome[0] ? e.nome : "-", e.uuid[0] ? " (" : "", e.uuid, e.uuid[0] ? ")" : "");
  printf(tr("  titulo    %s\n"), e.titulo[0] ? e.titulo : "-");
  printf(tr("  formato   %s, %lu Hz, %u canal(is), %u kbps\n"), e.formato[0] ? e.formato : "-",
         (unsigned long)e.hz, (unsigned)e.canais, (unsigned)e.kbps);
  printf(tr("  anel      %lu ms guardados (%u%% do anel)\n"), (unsigned long)e.anel_ms, (unsigned)e.anel_pct);
  printf(tr("  secas     %lu (o som secou e voltou a encher)\n"), (unsigned long)e.secas);
  printf(tr("  reconexoes %lu\n"), (unsigned long)e.reconexoes);
  printf(tr("  quadros ruins %lu\n"), (unsigned long)e.quadros_ruins);
  printf(tr("  pior bloco    %lu us para decodificar\n"), (unsigned long)e.dec_max_us);
  printf(tr("  RAM interna   %lu KB no minimo\n"), (unsigned long)(e.ram_interna_min / 1024));
  if (e.erro[0]) { printf(tr("  erro      %s\n"), e.erro); }
}

// Todos os caracteres sao digitos? ("3" e o resultado 3; o resto e uma URL)
static bool so_numero(const char* s)
{
  if (!*s) { return false; }
  for (; *s; ++s) { if (!isdigit((unsigned char)*s)) { return false; } }
  return true;
}

// Uma linha por estacao: n, nome, codec, kbps, pais.
static void imprimir_lista(const tab5_webradio_estacao_t* l, int n)
{
  for (int i = 0; i < n; ++i) {
    printf(tr("%3d  %s  [%s, %u kbps, %s]\n"), i + 1, l[i].nome[0] ? l[i].nome : l[i].url,
           l[i].codec[0] ? l[i].codec : "-", (unsigned)l[i].kbps, l[i].pais[0] ? l[i].pais : "-");
  }
}

// Mostra os ultimos resultados da busca.
static void mostrar_resultados(void)
{
  tab5_webradio_cat_fase_t fase;
  char erro[64];
  lista_tmp<tab5_webradio_estacao_t> l(WEBRADIO_RESULTADOS_MAX);
  if (!l.ok()) { console_sem_memoria(); return; }
  const int n = tab5_webradio_resultados(l.dados(), l.max(), &fase, erro, sizeof(erro));
  if (fase == WEBRADIO_CAT_VAZIO)    { printf("%s", tr("nenhuma busca feita ainda ('webradio buscar')\n")); return; }
  if (fase == WEBRADIO_CAT_BUSCANDO) { printf("%s", tr("ainda buscando: 'webradio lista' mostra quando chegar\n")); return; }
  if (fase == WEBRADIO_CAT_ERRO)     { printf(tr("a busca falhou: %s\n"), erro); return; }
  if (n == 0)                        { printf("%s", tr("nenhuma estacao encontrada\n")); return; }
  imprimir_lista(l.dados(), n);
}

// webradio buscar nome|tag|pais|top [termo...]: pede e espera ate 12 s.
static void buscar(int argc, char** argv)
{
  static const struct { const char* nome; tab5_webradio_busca_t tipo; } TIPOS[] = {
    { "nome", WEBRADIO_BUSCA_NOME }, { "tag", WEBRADIO_BUSCA_TAG },
    { "pais", WEBRADIO_BUSCA_PAIS }, { "top", WEBRADIO_BUSCA_TOP },
  };
  const int antes_versao = (int)tab5_webradio_catalogo_versao();
  for (const auto& t : TIPOS) {
    if (argc < 3 || !eh(argv[2], t.nome)) { continue; }
    char termo[64];
    juntar(termo, sizeof(termo), argc, argv, 3);
    if (!tab5_webradio_buscar(t.tipo, termo)) {
      printf("%s", tr("nao buscou (termo de 1 a 40 letras, pais com 2 letras, ou ja ha uma busca em curso)\n"));
      return;
    }
    for (int ms = 0; ms < ESPERA_BUSCA_MS && (int)tab5_webradio_catalogo_versao() == antes_versao; ms += 100) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    mostrar_resultados();
    return;
  }
  mostrar_uso("webradio");
}

// As favoritas carregam do cartao na primeira chamada, pelo worker: espera a
// versao sair do zero (ate 6 s; sem cartao a lista fica vazia).
static void aguardar_favoritas(void)
{
  for (int ms = 0; ms < ESPERA_FAVORITAS_MS && tab5_webradio_favoritas_versao() == 0; ms += 100) {
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// A estacao 'arg' (1..n) dos resultados da busca (fonte_busca) ou das favoritas.
static bool pegar(const char* arg, bool fonte_busca, tab5_webradio_estacao_t* out)
{
  lista_tmp<tab5_webradio_estacao_t> l(fonte_busca ? WEBRADIO_RESULTADOS_MAX : WEBRADIO_FAVORITAS_MAX);
  if (!l.ok()) { console_sem_memoria(); return false; }
  int n;
  if (fonte_busca) {
    n = tab5_webradio_resultados(l.dados(), l.max(), nullptr, nullptr, 0);
  } else {
    aguardar_favoritas();
    n = tab5_webradio_favoritas(l.dados(), l.max());
  }
  const int i = atoi(arg);
  if (i < 1 || i > n) { printf(tr("nao ha o numero %d (a lista tem %d)\n"), i, n); return false; }
  *out = l[i - 1];
  return true;
}

static void pedir_toque(const tab5_webradio_estacao_t* e)
{
  printf("%s", tab5_webradio_tocar(e, nullptr)
                 ? tr("pedido aceito: 'webradio' mostra o estado\n")
                 : tr("nao tocou (URL invalida ou fila de pedidos cheia)\n"));
}

// WEBRADIO - o radio online do sistema (services/tab5_webradio), pela serial.
void c_webradio(int argc, char** argv)
{
  tab5_webradio_estacao_t e;
  if (argc >= 2 && eh(argv[1], "buscar")) { buscar(argc, argv); return; }
  if (argc >= 2 && eh(argv[1], "lista"))  { mostrar_resultados(); return; }
  if (argc >= 2 && eh(argv[1], "favoritas")) {
    aguardar_favoritas();
    lista_tmp<tab5_webradio_estacao_t> l(WEBRADIO_FAVORITAS_MAX);
    if (!l.ok()) { console_sem_memoria(); return; }
    const int n = tab5_webradio_favoritas(l.dados(), l.max());
    if (n == 0) { printf("%s", tr("nenhuma favorita ('webradio favoritar')\n")); }
    imprimir_lista(l.dados(), n);
    return;
  }
  if (argc >= 3 && eh(argv[1], "fav"))   { if (pegar(argv[2], false, &e)) { pedir_toque(&e); } return; }
  if (argc >= 2 && eh(argv[1], "ultima")) {
    aguardar_favoritas();
    if (tab5_webradio_ultima(&e)) { pedir_toque(&e); } else { printf("%s", tr("nao ha ultima estacao\n")); }
    return;
  }
  if (argc >= 2 && eh(argv[1], "favoritar")) {
    // sem numero: a que esta tocando; com numero: o resultado da busca
    aguardar_favoritas();
    const bool tem = argc >= 3 ? pegar(argv[2], true, &e) : tab5_webradio_atual(&e);
    if (!tem) { if (argc < 3) { printf("%s", tr("nao ha estacao tocando\n")); } return; }
    printf("%s", tab5_webradio_favoritar(&e, true)
                   ? tr("favoritada\n")
                   : tr("nao favoritou (lista cheia, cartao ainda nao lido ou URL invalida)\n"));
    return;
  }
  if (argc >= 3 && eh(argv[1], "desfavoritar")) {
    if (pegar(argv[2], false, &e)) {
      printf("%s", tab5_webradio_favoritar(&e, false) ? tr("removida das favoritas\n") : tr("nao removeu\n"));
    }
    return;
  }
  if (argc >= 3 && eh(argv[1], "tocar") && so_numero(argv[2])) {
    if (pegar(argv[2], true, &e)) { pedir_toque(&e); }   // webradio tocar <n>: o n-esimo resultado
    return;
  }
  if (argc >= 3 && eh(argv[1], "tocar")) {
    // webradio tocar <url> [nome...]
    char nome[WEBRADIO_NOME];
    juntar(nome, sizeof(nome), argc, argv, 3);
    printf(tab5_webradio_tocar_url(argv[2], nome[0] ? nome : nullptr, nullptr)
             ? tr("pedido aceito: 'webradio' mostra o estado\n")
             : tr("nao tocou (a URL precisa ser http:// ou https://, ou a fila de pedidos esta cheia)\n"));
    return;
  }
  if (argc >= 2 && eh(argv[1], "parar"))  { tab5_webradio_parar(); return; }
  if (argc >= 2 && eh(argv[1], "pausar")) { tab5_webradio_tocar_pausar(); return; }
  if (argc == 1 || eh(argv[1], "estado")) { imprimir_estado(); return; }
  mostrar_uso("webradio");
}
