// A TELA SSH DO TERMINAL - a sessao SSH compartilhada (services/tab5_ssh) no
// aparelho. So interface: a sessao, a tela (o emulador) e a conexao sao do
// servico; aqui se desenha a grade, se pergunta o que a conexao pede e se
// manda o que se digita. A mesma sessao aparece no navegador do PC
// (services/tab5_terminal_web): o botao "No PC" abre a parte /terminal/.
//
// Quem abre a sessao e o comando 'ssh usuario@host' digitado no Terminal (no
// aparelho ou no navegador); o app mostra esta tela ENQUANTO ela esta de pe
// (conectando, servidor novo, senha, aberta) e volta aos comandos quando ela
// termina. O botao "Local" mostra os comandos SEM encerrar a sessao (terminal_ver_local);
// la, a faixa "Voltar ao SSH" traz a tela dela de volta.
#pragma once

#include "app.h"

void ssh_tela_abrir(void);     // a tela entrou (a sessao subiu, ou o app abriu nela)
void ssh_tela_fechar(void);    // saiu (a sessao terminou ou o app fechou): a sessao segue no servico
void ssh_tela_desenhar(lgfx::LovyanGFX& d, const area_t& a, bool tudo);   // 'a' = a area do app
void ssh_tela_tocar(int x, int y);   // relativo a area
void ssh_tela_tocar_nivel(int x, int y, bool pressionado);
void ssh_tela_teclar(const char* txt, uint8_t codigo, uint8_t mod);
void ssh_tela_aviso(void);     // AVISO_SSH / AVISO_WEB: a tela ou o estado mudaram

// A LETRA DO TERMINAL, a mesma nas duas abas (definidas em app_terminal.cpp).
// "Aa" troca pequena -> media -> grande; a escolha fica nos ajustes.
const lgfx::IFont* terminal_fonte(void);
// Poe a fonte no 'd' e mede a celula: largura, altura (com entrelinha) e a
// linha de base (a partir do alto da celula, texto centrado nela).
void terminal_medir(lgfx::LovyanGFX& d, int* cw, int* lh, int* base);
void terminal_fonte_trocar(void);
// Mostra o terminal local com a sessao SSH viva (app_terminal.cpp).
void terminal_ver_local(void);
static const int TERM_FOLGA = 12;   // respiro entre a ultima linha e a barra de baixo
static const int TERM_MX = 10;      // margem lateral do texto
