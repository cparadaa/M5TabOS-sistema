// OTA DO C6 PELO ENLACE (SDIO) - o motor. O console (c6 gravar) so chama e imprime.
//
// So existe com o firmware do C6 da tabela nova (bootloader com rollback, dois
// slots de 1,875 MB, GUARDA DE IMAGEM NOVA no c6/main/app_main.c). O caminho:
//
//   1. le apps/Sistema/tab5_c6.bin INTEIRO para a PSRAM e confere antes de
//      tocar no C6: e imagem do IDF, e para ESP32-C6, e e o projeto tab5_c6;
//   2. begin (apaga o slot LIVRE) -> write em pedacos -> end (o C6 valida a
//      imagem inteira) -> activate (troca o boot; reinicia em 2 s).
//      Erro antes do activate: nada mudou, o firmware atual segue rodando;
//   3. o P4 se reinicia 4 s depois (tab5_c6_ota_reiniciar). No boot ele reseta
//      o C6 (2o boot da imagem nova - a guarda conta e tolera) e manda o VIVO.
//
// Se o VIVO nao vier, o proprio C6 volta para a imagem anterior: 120 s, ou no
// 5o boot sem confirmacao.
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

// Onde fica a imagem no cartao: apps/Sistema/tab5_c6.bin.
#define TAB5_C6_OTA_APP     "Sistema"
#define TAB5_C6_OTA_ARQUIVO "tab5_c6.bin"
#define TAB5_C6_OTA_MAX     0x1E0000      // slot do c6/partitions.csv

typedef enum {
  TAB5_C6_OTA_OK = 0,
  TAB5_C6_OTA_SEM_ENLACE,    // enlace com o C6 fora do ar
  TAB5_C6_OTA_SEM_RPC,       // enlace de pe, mas o C6 nao responde a RPC
  TAB5_C6_OTA_SEM_CARTAO,    // cartao nao montou
  TAB5_C6_OTA_SEM_ARQUIVO,   // apps/Sistema/tab5_c6.bin nao existe
  TAB5_C6_OTA_TAMANHO,       // tamanho invalido, sem memoria ou leitura curta
  TAB5_C6_OTA_NAO_E_C6,      // o arquivo nao e firmware do C6 deste projeto
  TAB5_C6_OTA_BEGIN,         // nada mudou
  TAB5_C6_OTA_WRITE,         // ABORTADO, o firmware atual segue
  TAB5_C6_OTA_END,           // o C6 recusou a imagem, nada mudou
  TAB5_C6_OTA_ACTIVATE,      // imagem no slot, mas o boot nao mudou
} tab5_c6_ota_res_t;

// O que a gravacao descobriu. Os campos de versao/projeto/total ja valem quando
// o callback de progresso e chamado pela 1a vez (feito = 0).
typedef struct {
  char      versao[33];
  char      projeto[33];
  long      total;      // bytes da imagem (TAMANHO: o tamanho do arquivo)
  long      lidos;      // bytes lidos do cartao (TAMANHO)
  long      parou;      // onde o write falhou (WRITE)
  esp_err_t erro;       // erro da biblioteca (BEGIN, WRITE, END, ACTIVATE)
  unsigned  chip;       // do cabecalho (NAO_E_C6)
  uint8_t   magic;      // 1o byte do arquivo (NAO_E_C6)
} tab5_c6_ota_info_t;

// Progresso: 'feito' de 'total' bytes ja enviados ao C6 (0 = antes do 1o pedaco).
typedef void (*tab5_c6_ota_progresso_t)(long feito, long total, void* ctx);

// O enlace com o C6 esta de pe?
bool tab5_c6_ota_enlace(void);

// Grava apps/Sistema/tab5_c6.bin no slot livre do C6. Bloqueia ate o fim (cede
// a CPU de vez em quando). 'progresso' e 'info' podem ser nullptr.
tab5_c6_ota_res_t tab5_c6_ota_gravar(tab5_c6_ota_progresso_t progresso, void* ctx,
                                     tab5_c6_ota_info_t* info);

// Depois de OK: espera 4 s (o C6 reinicia em 2 s) e reinicia o P4. Nao volta.
void tab5_c6_ota_reiniciar(void);
