// O que os arquivos da pagina "Configurar" do app Mesh compartilham: as secoes,
// o estado das mudancas pendentes, a edicao de texto e as funcoes que cruzam
// arquivos. So para eles (e para app_mesh.cpp, que usa o que esta em
// app_mesh_interno.hpp).
//
// A PAGINA FOI PARTIDA POR ASSUNTO:
//   app_mesh_cfg.cpp         a moldura: tabela das secoes, coluna da esquerda, vai-e-volta
//                            em pe, rolagem da pagina, barra de pendencias, edicao de texto
//   app_mesh_cfg_icones.cpp  os icones das secoes
//   app_mesh_cfg_radio.cpp   as secoes do Radio e dos Modulos (o que o no confirma e o pendente)
//   app_mesh_cfg_rede.cpp    o Wi-Fi do no
//   app_mesh_cfg_conexao.cpp a via (cabo, Bluetooth ou internet), a escolha do no Bluetooth e o PIN
//   app_mesh_cfg_tab5.cpp    o que e do Tab5: servidores MQTT, som, navegador do PC,
//                            manutencao e o diario de reinicios
#pragma once

#include "app_mesh_interno.hpp"
#include "tab5_mesh_admin.hpp"
#include "kit.hpp"

// ---------------------------------------------------------------------------
// As secoes, na ordem em que aparecem na lista (o grupo de cada uma esta na
// tabela de app_mesh_cfg.cpp)
// ---------------------------------------------------------------------------
typedef enum {
  SEC_VIA = 0,                                                    // Conexao do Tab5
  SEC_USUARIO, SEC_CANAIS, SEC_DISPOSITIVO, SEC_POSICAO, SEC_LORA,   // Radio (gravado no no)
  SEC_BLUETOOTH, SEC_REDE, SEC_TELA,
  SEC_MQTT_NO, SEC_TELEMETRIA, SEC_VIZINHOS,                      // Modulos
  SEC_SERVIDORES, SEC_SOM, SEC_PC,                                // Tab5
  SEC_MANUTENCAO,                                                 // Manutencao
  SEC_N
} secao_t;

// Cada arquivo atende um punhado de secoes e recebe o numero da secao para saber
// qual delas e. A moldura chama so estes quatro (tabela SECOES em app_mesh_cfg.cpp):
//   resumo      o valor curto da linha na lista; *pend = tem mudanca pendente
//   desenhar    a pagina, com o kit; 'pa' e a area da pagina JA rolada (y = 0 e o topo)
//   tocar       o toque, em coordenadas da pagina (as mesmas dos alvos do kit)
//   assinatura  muda quando algo que a pagina mostra muda (a moldura so redesenha entao)
void     cfg_radio_resumo(int sec, char* out, size_t tam, bool* pend);
void     cfg_radio_desenhar(int sec, lgfx::LovyanGFX& d, const area_t& pa);
void     cfg_radio_tocar(int sec, int tx, int ty);
uint32_t cfg_radio_assinatura(int sec);

void     cfg_rede_resumo(int sec, char* out, size_t tam, bool* pend);
void     cfg_rede_desenhar(int sec, lgfx::LovyanGFX& d, const area_t& pa);
void     cfg_rede_tocar(int sec, int tx, int ty);
uint32_t cfg_rede_assinatura(int sec);
// Antes e depois de GRAVAR NO NO (cfg_gravar): confere o Wi-Fi pendente e devolve a
// rede nova (nome 33 bytes, senha 65); false = faltou algo, ja avisou. Depois,
// guarda a rede para escolher da proxima vez.
bool     cfg_rede_preparar_gravacao(char* nova_rede, char* nova_senha);
void     cfg_rede_guardar(const char* nova_rede, const char* nova_senha);

void     cfg_via_resumo(int sec, char* out, size_t tam, bool* pend);
void     cfg_via_desenhar(int sec, lgfx::LovyanGFX& d, const area_t& pa);
void     cfg_via_tocar(int sec, int tx, int ty);
uint32_t cfg_via_assinatura(int sec);
// O no pediu o PIN do pareamento: abre o campo do PIN (quem chama ja foi para a secao Via).
void     cfg_via_pedir_pin_do_no(void);
// O PIN foi digitado (ou desistido). Devolve true se abriu outra edicao (nunca).
bool     cfg_via_edicao_fim(bool confirmar, const char* texto);

void     cfg_tab5_resumo(int sec, char* out, size_t tam, bool* pend);
void     cfg_tab5_desenhar(int sec, lgfx::LovyanGFX& d, const area_t& pa);
void     cfg_tab5_tocar(int sec, int tx, int ty);
uint32_t cfg_tab5_assinatura(int sec);

// ---------------------------------------------------------------------------
// O que o no confirmou (s_cfg) e o que esta pendente (s_mud) - definidos em
// app_mesh_cfg_radio.cpp. Tocar NAO grava: muda o valor pendente; GRAVAR NO NO
// manda tudo numa transacao so (o no grava e reinicia uma vez).
// ---------------------------------------------------------------------------
extern mesh_cfg_t         s_cfg;
extern mesh_cfg_mudanca_t s_mud;

int  cfg_pendentes(void);     // quantas alteracoes esperam (0 = nada: sem barra)
void cfg_descartar(void);     // joga fora o pendente
void cfg_gravar(void);        // GRAVAR NO NO (valida o Wi-Fi, manda e guarda a rede)

// ---------------------------------------------------------------------------
// Edicao de texto (nome do no, Wi-Fi do no, servidor MQTT, PIN do Bluetooth) - a moldura abre o
// teclado e a tela de edicao; quem pediu recebe o texto ao terminar.
// ---------------------------------------------------------------------------
enum {
  ED_NENHUM = 0,
  ED_NOME_LONGO, ED_NOME_CURTO,                                 // radio
  ED_WIFI_SSID, ED_WIFI_SENHA,                                  // rede
  ED_MQ_NOME, ED_MQ_SRV, ED_MQ_USR, ED_MQ_PWD, ED_MQ_RAIZ,     // tab5 (os cinco campos do servidor)
  ED_MESH_PIN                                                   // via (o PIN do pareamento Bluetooth)
};
// Abre a edicao: 'titulo' aparece em cima do campo, 'tam' e o tamanho do buffer
// do campo (com o zero), 'tipo' e o do teclado (TECVIRT_*). Com o teclado ja aberto
// (encadear a senha depois do nome da rede) so troca o tipo.
void cfg_editar(int modo, const char* titulo, const char* inicial, size_t tam, uint8_t tipo);
// A edicao terminou (o texto vai ao dono). Cada um devolve true se abriu outra
// edicao em seguida (a moldura entao nao fecha o teclado).
bool cfg_radio_edicao_fim(int modo, bool confirmar, const char* texto);
bool cfg_rede_edicao_fim(int modo, bool confirmar, const char* texto);
bool cfg_tab5_edicao_fim(int modo, bool confirmar, const char* texto);

// ---------------------------------------------------------------------------
// Pequenas pecas da moldura usadas pelas secoes
// ---------------------------------------------------------------------------
// A resposta curta da ultima acao (aparece no cabecalho da lista); "" apaga.
void cfg_aviso(const char* msg);
// O "ponto" amarelo (TEMA_ALERTA) no recuo da linha do kit que ocupa [y0, y1)
// da pagina: o marcador de "valor pendente" nas linhas que nao mostram texto.
void cfg_ponto_pendente(lgfx::LovyanGFX& d, const area_t& pa, int y0, int y1);
// A pagina volta ao topo e e desenhada de novo (abrir ou fechar um editor, o diario).
void cfg_pagina_ao_topo(void);
// Quem desenha sem o kit (o diario) diz ate onde foi, em coordenada de TELA,
// para a rolagem saber onde a pagina termina.
void cfg_fim(int y_tela);
// Fecha o que a pagina de cada arquivo deixou aberto (editor de servidor, diario,
// confirmacoes de 4 s). Chamado ao trocar de secao e ao sair da pagina.
void cfg_tab5_zerar(void);
// Abre a pagina de uma secao (como tocar nela na lista): uma secao leva a outra.
void cfg_abrir_secao(int sec);

// O icone de uma secao (ver app_mesh_cfg_icones.cpp). 'fundo' e a cor do furo.
typedef enum {
  IC_VIA = 0, IC_USUARIO, IC_CANAIS, IC_DISPOSITIVO, IC_POSICAO, IC_LORA, IC_BLUETOOTH, IC_REDE,
  IC_TELA, IC_MQTT, IC_TELEMETRIA, IC_VIZINHOS, IC_SERVIDORES, IC_SOM, IC_PC, IC_MANUTENCAO
} icone_cfg_t;
void cfg_icone(lgfx::LovyanGFX& d, int icone, int cx, int cy, uint16_t cor, uint16_t fundo);
