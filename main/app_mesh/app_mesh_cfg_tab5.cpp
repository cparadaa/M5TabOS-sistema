// APP Mesh - pagina "Configurar": o que e do TAB5 e nao do no (muda na hora, com
// ou sem o no do outro lado). A VIA (cabo, Bluetooth, internet, o no e o PIN) esta em
// app_mesh_cfg_conexao.cpp; aqui:
//   SERVIDORES MQTT     o editor UNICO dos servidores do modo internet, e o liga/desliga
//                       de "internet quando faltar o no" (services/tab5_mesh_mqtt)
//   SOM DE AVISO        o beep de mensagem nova (services/tab5_mesh)
//   NO NAVEGADOR DO PC  o painel do servidor web do sistema (kernel/painel_web)
//   MANUTENCAO          acertar a hora do no, reiniciar (confirma em 4 s), o que o
//                       firmware informa e o diario de reinicios
// A regra dos servidores (lista, salvar, apagar, reconectar) e do servico: aqui so se
// desenha e se toca.

#include "idioma.h"
#include "tab5_hash.hpp"
#include "tab5_mesh_diario.hpp"
#include "tab5_hora.hpp"
#include "tab5_ui.hpp"
#include "ajustes.h"
#include "tab5_web.hpp"
#include "tab5_mesh_web.hpp"
#include "painel_web.hpp"
#include <ctime>
#include <stdio.h>
#include <string.h>
#include "app_mesh_cfg.hpp"

#define APP_MESH_NOME "Mesh"   // o dono do servidor web (o mesmo de tab5_mesh_web_ligar)

// ---------------------------------------------------------------------------
// ESTADO DESTE ARQUIVO
// ---------------------------------------------------------------------------
// O editor de um servidor MQTT: s_net_p e a copia sendo editada; s_net_i = 1..n e o
// servidor, 0 = novo.
static bool                 s_net_ed = false;
static int                  s_net_i = 0;
static int                  s_net_modelo = 0;     // o modelo aplicado (so num novo)
static uint32_t             s_net_apagar_ms = 0;  // 1o toque em APAGAR: confirma em 4 s
static mesh_mqtt_servidor_t s_net_p;
// Manutencao: o diario de reinicios e as confirmacoes de 4 s.
static bool                 s_diario = false;
static mesh_reinicio_t      s_rei[MESH_DIARIO_MAX];
static uint32_t             s_limpar_ms = 0;      // 1o toque em LIMPAR: confirma em 4 s
static uint32_t             s_reiniciar_ms = 0;   // 1o toque em REINICIAR: confirma em 4 s
// O painel do PC: o tamanho em que foi desenhado (o toque precisa dele).
static int                  s_pc_l = 0, s_pc_a = 0;

// Confirmacao de 4 s ainda valendo?
static bool confirmando(uint32_t desde_ms) { return desde_ms && (tab5_agora_ms() - desde_ms) < 4000; }

void cfg_tab5_zerar(void)
{
  memset(&s_net_p, 0, sizeof(s_net_p));   // a senha digitada nao fica na RAM
  s_net_ed = false;
  s_net_apagar_ms = 0;
  s_diario = false;
  s_limpar_ms = 0;
  s_reiniciar_ms = 0;
}

// ---------------------------------------------------------------------------
// O RESUMO (o valor curto na lista) e a ASSINATURA
// ---------------------------------------------------------------------------
void cfg_tab5_resumo(int sec, char* out, size_t tam, bool* pend)
{
  *pend = false;   // nada daqui espera "gravar no no"
  switch (sec) {
    case SEC_SERVIDORES:
      // O servidor e se a internet entra quando falta o no (o resumo de antes).
      snprintf(out, tam, "%s  ·  %s", mesh_mqtt_servidor_nome(ajustes_mqtt_servidor()),
               ajustes_mesh_internet() ? tr("quando faltar o nó") : tr("desligada"));
      break;
    case SEC_SOM:
      snprintf(out, tam, "%s", tab5_mesh_beep_ligado() ? tr("ligado") : tr("mudo"));
      break;
    case SEC_PC: {
      // Ligado mostra o endereco para digitar no navegador (o resumo de antes).
      char url[64];
      if (tab5_web_aberto(APP_MESH_NOME) && tab5_web_endereco(APP_MESH_NOME, url, sizeof(url))) {
        snprintf(out, tam, tr("ligado: %s"), url);
      } else {
        snprintf(out, tam, "%s", tr("desligado"));
      }
      break;
    }
    case SEC_MANUTENCAO:
      snprintf(out, tam, "%s", s_cfg.firmware[0] ? s_cfg.firmware : "-");
      break;
    default: out[0] = 0; break;
  }
}

// Muda quando algo que a pagina mostra muda (so a pagina da secao aberta pergunta).
uint32_t cfg_tab5_assinatura(int sec)
{
  char t[400];
  switch (sec) {
    case SEC_SERVIDORES:
      if (s_net_apagar_ms && !confirmando(s_net_apagar_ms)) { s_net_apagar_ms = 0; }   // desistiu
      snprintf(t, sizeof(t), "s|%s|%d|%d|%d|%d|%d|%d|%d|%s|%s|%s|%s|%s", tab5_mesh_internet_estado(), ajustes_mqtt_servidor(),
               ajustes_mesh_internet(), s_net_ed, s_net_i, s_net_modelo, s_net_apagar_ms != 0, mesh_mqtt_n_servidores(),
               s_net_p.nome, s_net_p.srv, s_net_p.usr, s_net_p.pwd, s_net_p.raiz);
      break;
    case SEC_SOM:
      snprintf(t, sizeof(t), "m|%d", tab5_mesh_beep_ligado());
      break;
    case SEC_PC:
      return painel_web_assinatura();
    case SEC_MANUTENCAO:
      snprintf(t, sizeof(t), "u|%d|%lu|%d|%d|%d|%s|%lu|%ld|%d|%s", s_diario, (unsigned long)mesh_diario_versao(),
               confirmando(s_limpar_ms), confirmando(s_reiniciar_ms), s_cfg.estado, s_cfg.firmware,
               (unsigned long)s_cfg.reinicios, (long)s_cfg.nos_no_radio, tab5_mesh_num_nos(), s_cfg.aviso);
      break;
    default: return 0;
  }
  return tab5_fnv1a_txt(t);
}

// ---------------------------------------------------------------------------
// SERVIDORES MQTT
// ---------------------------------------------------------------------------
// O que o Tab5 usa para falar com a malha SEM o no: o liga/desliga de "internet
// quando faltar o no" e o servidor MQTT. Nada aqui passa pelo no. Trocar o servidor
// reinicia o servico do Mesh (o cliente MQTT reconecta no novo).
//
// Os alvos de toque: os do editor, um por campo (a partir de NET_CAMPO_0), e na
// lista um por servidor para usar (NET_USAR_0) e um para editar (NET_EDITAR_0).
enum { NET_INTERNET, NET_ADICIONAR, NET_MODELO, NET_SALVAR, NET_APAGAR, NET_VOLTAR,
       NET_CAMPO_0 = 10, NET_USAR_0 = 20, NET_EDITAR_0 = 40 };
static const char* const NET_ROTULO[5] = {
  N_("Nome (como aparece na lista)"), N_("Endereço (host ou host:porta)"), N_("Usuário"), N_("Senha"),
  N_("Raiz dos tópicos (ex.: msh/EU_868)"),
};

static void net_avisar_reconexao(uint8_t escolha)
{
  char m[64];
  snprintf(m, sizeof(m), tr("servidor: %s - reconectando"), mesh_mqtt_servidor_nome(escolha));
  cfg_aviso(m);
}

static void net_abrir_editor(int i)
{
  s_net_i = i;
  s_net_modelo = 0;
  if (!mesh_mqtt_para_editar(i, &s_net_p)) { return; }
  s_net_ed = true;
  s_net_apagar_ms = 0;
  cfg_pagina_ao_topo();
}

static void net_fechar_editor(void)
{
  memset(&s_net_p, 0, sizeof(s_net_p));   // a senha digitada nao fica na RAM
  s_net_ed = false;
  s_net_apagar_ms = 0;
  cfg_pagina_ao_topo();
}

static void desenhar_editor(lgfx::LovyanGFX& d, const area_t& pa, int y)
{
  if (s_net_i == 0) {   // servidor novo: o modelo preenche os campos
    y = kit_grupo(d, pa, y, tr("MODELO"));
    kit_cartao_abrir(y);
    y = kit_ir(d, pa, y, tr("Modelo (toque para trocar)"), mesh_mqtt_modelo(s_net_modelo)->nome, TEMA_TEXTO_2, NET_MODELO);
    y = kit_cartao_fechar(d, pa, y);
  }
  y = kit_grupo(d, pa, y, s_net_i == 0 ? tr("NOVO SERVIDOR") : tr("EDITAR SERVIDOR"));
  kit_cartao_abrir(y);
  for (int k = 0; k < 5; ++k) {
    size_t tam;
    const char* v = mesh_mqtt_campo(&s_net_p, k, &tam);
    char mostra[72];
    if (k == 3 && v[0]) { snprintf(mostra, sizeof(mostra), "%.*s", (int)strlen(v), "********************************"); }   // a senha nao aparece
    else                { snprintf(mostra, sizeof(mostra), "%s", v[0] ? v : tr("(vazio)")); }
    y = kit_ir(d, pa, y, tr(NET_ROTULO[k]), mostra, v[0] ? TEMA_TEXTO : TEMA_TEXTO_2, NET_CAMPO_0 + k);
  }
  y = kit_cartao_fechar(d, pa, y);
  y = kit_nota(d, pa, y, tr("Toque num campo para editar."));

  y = kit_grupo(d, pa, y, tr("AÇÕES"));
  kit_cartao_abrir(y);
  y = kit_acao(d, pa, y, tr("Salvar e usar"), s_net_p.srv[0] ? TEMA_DESTAQUE : TEMA_TEXTO_3, s_net_p.srv[0] ? NET_SALVAR : -1);
  if (s_net_i > 0) {
    y = kit_acao(d, pa, y, s_net_apagar_ms ? tr("Toque de novo para apagar") : tr("Apagar este servidor"), TEMA_PERIGO, NET_APAGAR);
  }
  y = kit_acao(d, pa, y, tr("Voltar à lista"), TEMA_TEXTO_2, NET_VOLTAR);
  kit_cartao_fechar(d, pa, y);
}

static void desenhar_servidores(lgfx::LovyanGFX& d, const area_t& pa)
{
  int y = TEMA_ESPACO_3;
  if (s_net_ed) { desenhar_editor(d, pa, y); return; }

  // Internet quando faltar o no, e como esta.
  kit_cartao_abrir(y);
  y = kit_chave(d, pa, y, tr("Internet quando faltar o nó"), tr("MQTT pelo Wi-Fi"), ajustes_mesh_internet(), NET_INTERNET);
  y = kit_cartao_fechar(d, pa, y);
  y = kit_nota(d, pa, y, tr(tab5_mesh_internet_estado()));

  // A LISTA: o servidor em uso (uma escolha) e, separado, onde editar os da pessoa.
  const int n = mesh_mqtt_n_servidores();
  const uint8_t esc = ajustes_mqtt_servidor();
  y = kit_grupo(d, pa, y, tr("SERVIDOR EM USO"));
  kit_cartao_abrir(y);
  for (int i = 0; i < n; ++i) {
    mesh_mqtt_servidor_t s;
    if (!mesh_mqtt_servidor(i, &s)) { continue; }
    y = kit_escolha(d, pa, y, s.nome, i ? "" : tr("O que o nó ensinou, ou o brasileiro"), esc == i, NET_USAR_0 + i);
    memset(&s, 0, sizeof(s));
  }
  y = kit_cartao_fechar(d, pa, y);
  y = kit_nota(d, pa, y, tr("Sem um nó Meshtastic, o Tab5 conversa com a malha pela internet, por um servidor MQTT. "
                            "Toque num servidor para usar; em Meus servidores você muda ou apaga."));
  if (n > 1 || mesh_mqtt_pode_adicionar()) {
    y = kit_grupo(d, pa, y, tr("MEUS SERVIDORES"));
    kit_cartao_abrir(y);
    for (int i = 1; i < n; ++i) {
      mesh_mqtt_servidor_t s;
      if (!mesh_mqtt_servidor(i, &s)) { continue; }
      y = kit_ir(d, pa, y, s.nome, tr("Editar ou apagar"), TEMA_TEXTO_2, NET_EDITAR_0 + i);
      memset(&s, 0, sizeof(s));
    }
    if (mesh_mqtt_pode_adicionar()) { y = kit_acao(d, pa, y, tr("Adicionar servidor"), TEMA_DESTAQUE, NET_ADICIONAR); }
    kit_cartao_fechar(d, pa, y);
  }
}

static void tocar_servidores(int tx, int ty)
{
  const int id = kit_tocado(tx, ty, nullptr);
  if (s_net_ed) {
    if (id >= NET_CAMPO_0 && id < NET_CAMPO_0 + 5) {
      const int k = id - NET_CAMPO_0;
      size_t tam;
      const char* atual = mesh_mqtt_campo(&s_net_p, k, &tam);
      // nome: texto livre; senha: senha; servidor, usuario e raiz: ASCII.
      cfg_editar(ED_MQ_NOME + k, tr(NET_ROTULO[k]), atual, tam, k == 0 ? TECVIRT_TEXTO : k == 3 ? TECVIRT_SENHA : TECVIRT_ASCII);
      return;
    }
    switch (id) {
      case NET_MODELO:   // so num novo: troca para o proximo e preenche os campos
        s_net_modelo = mesh_mqtt_proximo_modelo(s_net_modelo, &s_net_p);
        sistema_pedir_redesenho();
        break;
      case NET_SALVAR: {
        // Grava, passa a usar e reconecta (o servico). 0 = sem endereco (ou lista cheia).
        const int i = mesh_mqtt_salvar_e_usar(s_net_i, &s_net_p);
        if (!i) { return; }
        net_fechar_editor();
        net_avisar_reconexao((uint8_t)i);
        break;
      }
      case NET_APAGAR:   // com confirmacao
        if (confirmando(s_net_apagar_ms)) {
          const bool reconectou = mesh_mqtt_apagar_e_reconectar(s_net_i);   // era o usado: volta ao automatico
          net_fechar_editor();
          if (reconectou) { net_avisar_reconexao(AJUSTES_MQTT_AUTOMATICO); }
        } else {
          s_net_apagar_ms = tab5_agora_ms();
          sistema_pedir_redesenho();
        }
        break;
      case NET_VOLTAR:
        net_fechar_editor();
        break;
      default: break;
    }
    return;
  }
  const int n = mesh_mqtt_n_servidores();
  if (id == NET_INTERNET) {
    ajustes_definir_mesh_internet(!ajustes_mesh_internet());
    sistema_pedir_redesenho();
  } else if (id >= NET_USAR_0 && id - NET_USAR_0 < n) {
    const int i = id - NET_USAR_0;
    if (i != ajustes_mqtt_servidor()) {
      mesh_mqtt_usar_servidor((uint8_t)i);
      net_avisar_reconexao((uint8_t)i);
    }
  } else if (id >= NET_EDITAR_0 && id - NET_EDITAR_0 < n) {
    net_abrir_editor(id - NET_EDITAR_0);
  } else if (id == NET_ADICIONAR && mesh_mqtt_pode_adicionar()) {
    net_abrir_editor(0);
  }
}

// Um campo do servidor digitado: vazio vale (usuario e senha podem nao existir).
bool cfg_tab5_edicao_fim(int modo, bool confirmar, const char* texto)
{
  if (confirmar) {
    size_t tam;
    char* c = mesh_mqtt_campo(&s_net_p, modo - ED_MQ_NOME, &tam);
    snprintf(c, tam, "%s", texto);
  }
  return false;
}

// ---------------------------------------------------------------------------
// SOM DE AVISO
// ---------------------------------------------------------------------------
enum { SOM_BEEP = 0 };

static void desenhar_som(lgfx::LovyanGFX& d, const area_t& pa)
{
  int y = TEMA_ESPACO_3;
  kit_cartao_abrir(y);
  y = kit_chave(d, pa, y, tr("Som das notificações"), tr("toca quando chega mensagem"), tab5_mesh_beep_ligado(), SOM_BEEP);
  y = kit_cartao_fechar(d, pa, y);
  kit_nota(d, pa, y, tr("É do Tab5: vale com ou sem o nó."));
}

// ---------------------------------------------------------------------------
// NO NAVEGADOR DO PC
// ---------------------------------------------------------------------------
static void desenhar_pc(lgfx::LovyanGFX& d, const area_t& pa)
{
  s_pc_l = pa.largura;
  s_pc_a = pa.altura;
  painel_web_desenhar(d, pa.x, pa.y, pa.largura, pa.altura, APP_MESH_NOME);
}

static void tocar_pc(int tx, int ty)
{
  // A pagina muda pelo AVISO_WEB (ligou, desligou).
  painel_web_tocar(0, 0, s_pc_l, s_pc_a, tx, ty, APP_MESH_NOME, tab5_mesh_web_ligar);
}

// ---------------------------------------------------------------------------
// MANUTENCAO
// ---------------------------------------------------------------------------
enum { MA_HORA = 0, MA_REINICIAR, MA_DIARIO, MA_VOLTAR, MA_LIMPAR };
static const int REI_LIN = 126;     // um reinicio no diario: tres linhas e o respiro
static const int REI_LETRA = 24;    // altura da letra dessas tres linhas

// O diario: do mais novo ao mais velho, tres linhas por reinicio.
static void desenhar_diario(lgfx::LovyanGFX& d, const area_t& pa, int y)
{
  kit_cartao_abrir(y);
  y = kit_acao(d, pa, y, tr("Voltar à manutenção"), TEMA_TEXTO_2, MA_VOLTAR);
  y = kit_acao(d, pa, y, confirmando(s_limpar_ms) ? tr("Toque de novo para limpar") : tr("Limpar o diário"), TEMA_PERIGO, MA_LIMPAR);
  y = kit_cartao_fechar(d, pa, y);

  const int n = mesh_diario_ler(s_rei, MESH_DIARIO_MAX);
  if (n == 0) { y = kit_nota(d, pa, y, tr("Nenhum reinício anotado ainda.")); }
  const int x = pa.x + TEMA_ESPACO_3, l = pa.largura - 2 * TEMA_ESPACO_3;
  for (int i = 0; i < n; ++i) {
    const mesh_reinicio_t& r = s_rei[i];
    const int yi = pa.y + y;
    char hora[40], dur[24], l1[120], l2[120], l3[140];
    if (r.epoch) {
      const time_t t = (time_t)r.epoch;
      struct tm tmv; localtime_r(&t, &tmv);
      strftime(hora, sizeof(hora), "%d/%m %H:%M", &tmv);
    } else {
      tab5_duracao(r.up_tab5_s, dur, sizeof(dur));
      snprintf(hora, sizeof(hora), tr("Tab5 ligado há %s"), dur);
    }
    static const char* const ORI[] = { N_("primeira leitura"), N_("sozinho"), N_("pedido pelo Tab5"), N_("com o Tab5 desconectado") };
    snprintf(l1, sizeof(l1), "%s  ·  contador %lu  ·  %s", hora, (unsigned long)r.contador, tr(ORI[r.origem < 4 ? r.origem : 1]));
    l2[0] = 0;
    if (r.origem != MESH_REI_BASE) {
      if (r.up_no_s) { tab5_duracao(r.up_no_s, dur, sizeof(dur)); snprintf(l2, sizeof(l2), tr("estava ligado ~%s"), dur); }
      if (r.centivolts) {
        const size_t k = strlen(l2);
        snprintf(l2 + k, sizeof(l2) - k, tr("%sbateria %.2f V %ld mA"), k ? "  ·  " : "", r.centivolts / 100.0, (long)r.ma);
      }
    }
    snprintf(l3, sizeof(l3), "%s", tr(mesh_diario_veredito(&r)));
    const uint16_t c1 = r.origem == MESH_REI_SOZINHO ? TEMA_ALERTA : r.origem == MESH_REI_BASE ? TEMA_TEXTO_3
                      : r.origem == MESH_REI_AUSENTE ? TEMA_ALERTA : TEMA_TEXTO_2;
    const bool sem_indicio = strncmp(mesh_diario_veredito(&r), "sem indício", 11) == 0;   // o texto original, nao o traduzido
    const uint16_t c3 = (r.origem == MESH_REI_SOZINHO && !sem_indicio) ? TEMA_PERIGO : TEMA_INFO;
    d.fillRoundRect(x, yi, l, REI_LIN - 8, TEMA_RAIO_M, TEMA_SUPERFICIE);
    const int max_l = l - 2 * TEMA_ESPACO_4;
    tab5_escrever(d, l1, x + TEMA_ESPACO_4, yi + 10, REI_LETRA, false, c1, TEMA_SUPERFICIE, top_left, max_l);
    tab5_escrever(d, l2, x + TEMA_ESPACO_4, yi + 44, REI_LETRA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, top_left, max_l);
    tab5_escrever(d, l3, x + TEMA_ESPACO_4, yi + 78, REI_LETRA, false, c3, TEMA_SUPERFICIE, top_left, max_l);
    y += REI_LIN;
  }
  cfg_fim(pa.y + y);
  if (n > 0) { kit_nota(d, pa, y, tr("O motivo exato só aparece no log USB do nó; aqui é dedução. Os mais antigos ficam no cartão (Meshtastic/reinicios.txt).")); }
}

static void desenhar_manutencao(lgfx::LovyanGFX& d, const area_t& pa)
{
  int y = TEMA_ESPACO_3;
  if (s_diario) { desenhar_diario(d, pa, y); return; }
  const bool pronto = s_cfg.estado == MESH_CFG_PRONTO;

  y = kit_grupo(d, pa, y, tr("AÇÕES NO NÓ"));
  kit_cartao_abrir(y);
  y = kit_acao(d, pa, y, tr("Acertar o relógio do nó com o Tab5"), pronto ? TEMA_DESTAQUE : TEMA_TEXTO_3, pronto ? MA_HORA : -1);
  y = kit_acao(d, pa, y, confirmando(s_reiniciar_ms) ? tr("Toque de novo para confirmar") : tr("Reiniciar o nó"),
               pronto ? TEMA_PERIGO : TEMA_TEXTO_3, pronto ? MA_REINICIAR : -1);
  y = kit_cartao_fechar(d, pa, y);

  y = kit_grupo(d, pa, y, tr("O QUE O NÓ INFORMA"));
  kit_cartao_abrir(y);
  char v[96];
  const char* hw = mesh_hw_nome(s_cfg.hw);
  snprintf(v, sizeof(v), "%s / %s", s_cfg.firmware[0] ? s_cfg.firmware : "-", hw ? hw : "-");
  y = kit_info(d, pa, y, tr("firmware / placa"), v);
  if (s_cfg.nos_no_radio >= 0) { snprintf(v, sizeof(v), tr("rádio %ld  ·  Tab5 %d"), (long)s_cfg.nos_no_radio, tab5_mesh_num_nos()); }
  else                         { snprintf(v, sizeof(v), tr("Tab5 %d  (o firmware do rádio não informa)"), tab5_mesh_num_nos()); }
  y = kit_info(d, pa, y, tr("nós guardados"), v);
  y = kit_info(d, pa, y, tr("último aviso do nó"), s_cfg.aviso[0] ? s_cfg.aviso : "-");
  snprintf(v, sizeof(v), tr("%lu  ·  ver o diário"), (unsigned long)s_cfg.reinicios);
  y = kit_ir(d, pa, y, tr("reinícios do nó"), v, TEMA_TEXTO_2, MA_DIARIO);
  kit_cartao_fechar(d, pa, y);
}

static void tocar_manutencao(int tx, int ty)
{
  const int id = kit_tocado(tx, ty, nullptr);
  if (s_diario) {
    if (id == MA_VOLTAR) {
      s_diario = false;
      s_limpar_ms = 0;
      cfg_pagina_ao_topo();
    } else if (id == MA_LIMPAR) {
      if (confirmando(s_limpar_ms)) { s_limpar_ms = 0; mesh_diario_limpar(); }
      else                          { s_limpar_ms = tab5_agora_ms() | 1u; }
      sistema_pedir_redesenho();
    }
    return;
  }
  switch (id) {
    case MA_DIARIO:
      s_diario = true;
      s_limpar_ms = 0;
      cfg_pagina_ao_topo();
      break;
    case MA_HORA:
      if (s_cfg.estado != MESH_CFG_PRONTO) { return; }
      cfg_aviso(mesh_cfg_acertar_hora() ? tr("hora do nó acertada") : tr("o Tab5 ainda não sabe a hora"));
      break;
    case MA_REINICIAR:
      if (s_cfg.estado != MESH_CFG_PRONTO) { return; }
      if (confirmando(s_reiniciar_ms)) {
        s_reiniciar_ms = 0;
        cfg_aviso(mesh_cfg_reiniciar() ? "" : tr("não deu para reiniciar"));
      } else {
        s_reiniciar_ms = tab5_agora_ms() | 1u;
        sistema_pedir_redesenho();
      }
      break;
    default: break;
  }
}

// ---------------------------------------------------------------------------
// DESPACHO (a moldura chama estes)
// ---------------------------------------------------------------------------
void cfg_tab5_desenhar(int sec, lgfx::LovyanGFX& d, const area_t& pa)
{
  switch (sec) {
    case SEC_SERVIDORES: desenhar_servidores(d, pa); break;
    case SEC_SOM:        desenhar_som(d, pa);        break;
    case SEC_PC:         desenhar_pc(d, pa);         break;
    case SEC_MANUTENCAO: desenhar_manutencao(d, pa); break;
    default: break;
  }
}

void cfg_tab5_tocar(int sec, int tx, int ty)
{
  switch (sec) {
    case SEC_SERVIDORES: tocar_servidores(tx, ty); break;
    case SEC_SOM:
      if (kit_tocado(tx, ty, nullptr) == SOM_BEEP) { tab5_mesh_definir_beep(!tab5_mesh_beep_ligado()); sistema_pedir_redesenho(); }
      break;
    case SEC_PC:         tocar_pc(tx, ty);           break;
    case SEC_MANUTENCAO: tocar_manutencao(tx, ty);   break;
    default: break;
  }
}
