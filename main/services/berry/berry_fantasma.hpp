// O APP FANTASMA - um app Berry que roda no Tab5 POR TRAS, sem abrir nem
// aparecer na tela do aparelho (o Tab5 segue mostrando o que estava). So a
// "Tela ao vivo" do navegador (berry_espelho.hpp) o mostra e o comanda.
//
// COMO FUNCIONA
//   - Nao e um app_t do sistema: tem um berry_app_t e um contexto proprios
//     (contexto_t.fantasma = true) e desenha num sprite na PSRAM (so com o
//     fantasma ativo: largura x altura da area x 2 bytes).
//   - Nao tem tarefa de desenho. Roda no GANCHO DA VOLTA da interface
//     (sistema_volta_registrar): entrega os eventos do navegador e o desenhar()
//     na tarefa de interface, pelo motor Berry (berry_evento), como o app da
//     janela. Assim o texto que ele desenha fica serializado com o da interface
//     (as fontes e o cache de glifos nao tem trava).
//   - Dedo, tecla, pedido de redesenho e o periodo do app so enfileiram e
//     acordam a interface (qualquer tarefa); quem chama o script e o gancho.
//   - Um app Berry por vez: com um app Berry aberto no Tab5 o fantasma nao abre;
//     abrir um app Berry no Tab5 fecha o fantasma; a Tela ao vivo fechando fecha
//     o fantasma.
//
// LIMITES (sem equivalente no navegador): teclado virtual, camera, bip, tela
// acesa e fundo() nao fazem nada; os avisos do cabecalho (# avisos:) e a IMU nao
// chegam. Com a tela do Tab5 apagada (repouso) o fantasma fica parado: a volta
// acordada e quem o chama.
#pragma once

#include <stddef.h>
#include <stdbool.h>
#include "tab5_teclado.hpp"

// Abre o script 'arquivo' (nome do .be em apps/Berry, ex.: "Ola.be"). Se ja ha
// um fantasma, fecha o antigo. Bloqueia (cartao e script): da tarefa do servidor
// web, nunca da interface. false = nao abriu, e 'erro' diz por que.
bool berry_fantasma_abrir(const char* arquivo, char* erro, size_t n);

// Fecha (EV_FECHAR, libera o sprite e o cartao). Sem fantasma, nao faz nada.
// De qualquer tarefa menos a do Berry; pode esperar o script em curso (ate ~2 s).
void berry_fantasma_fechar(void);

// Ha um fantasma ativo? Leitura solta, de qualquer tarefa.
bool berry_fantasma_ativo(void);

// As entradas do navegador (coordenadas relativas a area, sem somar nada):
// so enfileiram e acordam a interface. De qualquer tarefa.
void berry_fantasma_dedo(int x, int y, bool pressionado);
void berry_fantasma_tecla(const tab5_tecla_t* ev);

// A pagina do navegador foi escondida (pausa = true) ou voltou (false). Pausado:
// o periodo do app para de rodar, nenhum quadro sai e a tela do Tab5 pode apagar
// (solta SISTEMA_ACORDADO_NAVEGADOR). Ao voltar, o chamador pede o redesenho
// completo (berry_fantasma_redesenhar). Sem fantasma, nao faz nada. Pode esperar o
// quadro em curso (usa a trava do fantasma): da tarefa do servidor web, nunca da interface.
void berry_fantasma_pausar(bool pausa);

// Pede um quadro do desenhar() (completo = tudo=true, limpando o sprite). Sem
// fantasma, nao faz nada. De qualquer tarefa.
void berry_fantasma_redesenhar(bool completo);

// Segundos entre este quadro e o anterior (sistema.dt do fantasma).
float berry_fantasma_dt(void);
