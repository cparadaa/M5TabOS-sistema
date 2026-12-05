// O PHY do USB-C e o console USB-Serial-JTAG (hardware do ESP32-P4).
//
// O USB-C do Tab5 e ligado ao PHY 0 do chip. No boot o PHY 0 e do console
// (USB-Serial-JTAG: log e gravacao); o OTG (o pendrive) fica no PHY 1. Para o
// pendrive aparecer no computador o PHY 0 passa para o OTG e o console vai
// para o PHY 1 (os pinos do alto-falante, sem computador). O JTAG NAO e
// desligado nem reiniciado nessa ida: o driver do console continua instalado e
// so deixa de ver o computador (para ele e um cabo puxado). Na volta o
// controlador do console e reiniciado, como no boot.
//
// Quem chama:
//   - a sessao do pendrive (services/tab5_pendrive): para_o_otg ao ligar o USB,
//     para_o_console ao desligar (e nos erros), pad_conferir a cada 200 ms,
//     registro para o log do cartao;
//   - a vigia da bateria (services/tab5_bateria): console_cabo a cada leitura.
//
// SENTINELA DO PAD: o ESP-IDF supoe que o PHY dos GPIO 26/27 e sempre do OTG
// (hal/esp32p4/.../gpio_ll.h): configurar qualquer um desses pinos - o I2S do
// alto-falante usa os dois - escreve usb_pad_enable = 0 e tira o pull-up do D+
// no registrador do OTG, que com o pendrive ligado esta no USB-C. Para o
// computador o cabo saiu. A sentinela (pad_conferir) pega e religa.
#pragma once

#include <stdint.h>
#include <stdbool.h>

// O OTG vai para o PHY 0 (USB-C), o console para o PHY 1. Chamar antes de
// usb_new_phy().
void tab5_usb_phy_para_o_otg(void);

// Desliga o pad do OTG. Chamar ANTES do usb_del_phy: ele corta o clock do
// USB_WRAP, e registrador de periferico sem clock nao se escreve.
void tab5_usb_phy_otg_pad_desligar(void);

// De volta ao estado do boot: console no PHY 0, controlador reiniciado. O pad
// do OTG ja tem que estar desligado (tab5_usb_phy_otg_pad_desligar, antes do
// usb_del_phy).
void tab5_usb_phy_para_o_console(void);

// O PHY 0 esta com o OTG? (true da entrada de para_o_otg ate o fim de
// para_o_console.)
bool tab5_usb_phy_no_otg(void);

// Registra no log o estado dos registradores que decidem se o computador ve o
// console. "quando" e so o rotulo do log.
void tab5_usb_phy_registro(const char* quando);

// Sentinela do pad do OTG: se alguem o desligou por fora (pinos 26/27), religa
// e devolve true.
bool tab5_usb_phy_pad_conferir(void);

// Quantas vezes pad_conferir religou o pad (zera a cada tab5_usb_phy_para_o_otg).
uint32_t tab5_usb_phy_pad_religados(void);

// O CONSOLE SE REANUNCIA: solta o pull-up do D+ por um instante e religa - para
// o computador e tirar e por o cabo. Para quando o cabo chegou com o chip em
// sono leve: o USB nao respondeu a enumeracao e o Mac desistiu da porta. Nao
// faz nada com o PHY no OTG (pendrive ligado) ou com o computador ja vendo o
// console. Bloqueia ~150 ms. Da tarefa de interface.
void tab5_usb_console_reanunciar(void);

// Chamar a cada leitura da bateria, com "cabo" = ha cabo ligado. Se o cabo
// CHEGOU enquanto o chip dormia, depois de 1 s acordado reanuncia o console.
void tab5_usb_console_cabo(bool cabo);
